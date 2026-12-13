// DFG IR（对应 JSC 的 dfg/DFGGraph.h、DFGNode.h、DFGNodeType.h、DFGBasicBlock.h）。
//
// DFG 与 FTL 共用这一套图（JSC 也是如此：FTL 的前半段就是 DFG 的前端 + SSA 化后的更多阶段）：
//   - Graph 由若干 BasicBlock 组成，每个块是 Node 的序列，最后一个节点是终结节点（Jump/Branch/Return/Throw）；
//   - 节点通过 children 引用其他节点的值（节点下标），值本身在执行时存放在 values[节点下标] 中；
//   - DFG 阶段是 CPS 形式：局部变量通过 GetLocal/SetLocal 读写调用帧，帧在每条字节码边界上总是最新的，
//     因此 OSR exit 极其简单：直接回到 Baseline 的对应字节码继续执行；
//   - FTL 阶段转换成 SSA：GetLocal/SetLocal 消失，跨块的值用 Phi/Upsilon 连接，
//     OSR exit 需要按记录的 exitState 把 SSA 值写回帧（≈ JSC 的 OSRExitDescriptor + ValueRecovery）。
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "runtime/JSValue.h"

namespace JSC {

class CodeBlock;
class Structure;
class SlotVisitor;

namespace DFG {

//   name, 说明
#define FOR_EACH_DFG_OP(V)                                                         \
    V(JSConstant)        /* 常量 */                                                 \
    V(GetLocal)          /* 读调用帧寄存器 operand（CPS） */                          \
    V(SetLocal)          /* 写调用帧寄存器 operand（CPS） */                          \
    V(Phi)               /* SSA：块入口的合并值（值由前驱的 Upsilon 提供） */          \
    V(Upsilon)           /* SSA：在前驱块末尾把 child 送给 phi */                     \
    V(ArithAdd)                                                                    \
    V(ArithSub)                                                                    \
    V(ArithMul)                                                                    \
    V(ArithDiv)                                                                    \
    V(ArithMod)                                                                    \
    V(ArithNegate)                                                                 \
    V(ArithInc)                                                                    \
    V(ArithDec)                                                                    \
    V(BitOp)             /* imm = slow::BitOp */                                    \
    V(BitNot)                                                                      \
    V(LogicalNot)                                                                  \
    V(ToNumber)                                                                    \
    V(TypeOf)                                                                      \
    V(Compare)           /* imm = CompareOp */                                      \
    V(CompareEq)         /* imm = 1 表示取反（!=） */                                 \
    V(CompareStrictEq)   /* imm = 1 表示取反（!==） */                                \
    V(CheckStructure)    /* 推测：child 是对象且 structure == structure，否则 OSR exit */ \
    V(GetByOffset)       /* 直接按偏移读属性（imm = offset） */                       \
    V(PutByOffset)       /* 直接按偏移写属性（imm = offset） */                       \
    V(GetById)           /* 通用：带 IC 的属性读（imm = 标识符, metadata） */          \
    V(PutById)                                                                     \
    V(GetByVal)          /* mode=Int32 时推测 base 是数组、key 是 int32 */            \
    V(PutByVal)                                                                    \
    V(DeleteById)                                                                  \
    V(DeleteByVal)                                                                 \
    V(InstanceOf)                                                                  \
    V(In)                                                                          \
    V(NewObject)                                                                   \
    V(NewArray)                                                                    \
    V(NewFunction)       /* imm = 函数下标 */                                        \
    V(GetScope)                                                                    \
    V(CreateLexicalEnvironment) /* imm = 槽位数 */                                   \
    V(ResolveScope)      /* imm = 层数 */                                            \
    V(GetClosureVar)     /* imm = 槽位 */                                            \
    V(PutClosureVar)                                                               \
    V(GetGlobal)         /* imm = 标识符, imm2 = 不存在时是否抛错 */                   \
    V(PutGlobal)                                                                   \
    V(Call)              /* children = callee, this, args...; operand = 新帧偏移; imm2 = 是否 construct */ \
    V(LoopHint)          /* 循环头：计数（FTL 分层）*/                                 \
    V(Jump)                                                                        \
    V(Branch)                                                                      \
    V(Return)                                                                      \
    V(Throw)

enum class NodeOp : uint8_t {
#define V(name) name,
    FOR_EACH_DFG_OP(V)
#undef V
};
const char* nodeOpName(NodeOp op);

// 推测模式：Int32/Double 模式下节点只在输入符合推测时执行快速路径，否则 OSR exit
enum class SpecMode : uint8_t { Generic, Int32, Double };

struct Node {
    NodeOp op = NodeOp::JSConstant;
    SpecMode mode = SpecMode::Generic;
    int bytecodeOffset = 0;      // 节点的起源（code origin）：OSR exit 时从这条字节码重新执行
    std::vector<int> children;
    int32_t operand = 0;         // GetLocal/SetLocal 的寄存器；Call 的新帧偏移
    int32_t imm = 0;
    int32_t imm2 = 0;
    int metadata = -1;           // GetById/PutById 复用 CodeBlock 里的内联缓存
    JSValue constant;
    Structure* structure = nullptr;
    int phi = -1;                // Upsilon 的目标 Phi
    // FTL：OSR exit 时需要写回帧的 (寄存器, 节点) 列表
    std::vector<std::pair<int32_t, int>> exitState;
    bool dead = false;

    bool isTerminal() const {
        return op == NodeOp::Jump || op == NodeOp::Branch || op == NodeOp::Return || op == NodeOp::Throw;
    }
    bool canExit() const {
        return op == NodeOp::CheckStructure || (mode != SpecMode::Generic &&
               (op == NodeOp::ArithAdd || op == NodeOp::ArithSub || op == NodeOp::ArithMul ||
                op == NodeOp::ArithDiv || op == NodeOp::ArithMod || op == NodeOp::ArithNegate ||
                op == NodeOp::GetByVal));
    }
    // 纯计算：没有副作用、不读可变的堆状态，可以被 CSE/GVN 合并、被 LICM 外提、无用时被 DCE 删除
    bool isPure() const;
    // 没有副作用：结果无人使用时可被 DCE 删除（比 isPure 宽：可以读堆/帧、可以分配）
    bool isRemovable() const;
};

struct BasicBlock {
    int index = 0;
    int bytecodeBegin = 0;
    std::vector<int> nodes;
    std::vector<int> successors;    // Jump: [target]；Branch: [taken, notTaken]
    std::vector<int> predecessors;
    // SSA：块末尾每个局部变量的值（寄存器, 节点），LICM 外提可能 exit 的节点时用作 exitState
    std::vector<std::pair<int32_t, int>> tailState;
};

struct Graph {
    CodeBlock* codeBlock = nullptr;
    std::vector<Node> nodes;
    std::vector<BasicBlock> blocks;
    bool ssa = false;
    // 统计（教学/测试用）
    struct {
        int constantsFolded = 0, cseEliminated = 0, dceEliminated = 0;
        int gvnEliminated = 0, licmHoisted = 0, phisCreated = 0;
    } stats;

    int addNode(Node n) {
        nodes.push_back(std::move(n));
        return static_cast<int>(nodes.size()) - 1;
    }
    void computePredecessors();
    // 把每个块里 dead 的节点删掉
    void compact();
    // 按 replacement 表重写所有 children（CSE/GVN 用）；replacement[i] = -1 表示不替换
    void applyReplacements(const std::vector<int>& replacement);
    int blockForBytecode(int bytecodeOffset) const;
    int countLive(NodeOp op) const;
    std::string dump() const;
    void visitChildren(SlotVisitor& v) const;
};

}  // namespace DFG
}  // namespace JSC
