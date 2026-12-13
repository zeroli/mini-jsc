// BytecodeGenerator：AST → 寄存器式字节码（对应 JSC 的 bytecompiler/BytecodeGenerator.h）。
//
// 寄存器分配：
//   - 变量（var/参数之外的局部名字）占据 loc0..loc(numVars-1)
//   - 临时寄存器按栈的方式分配/释放（TempScope），帧大小取历史最大值
//   - 函数调用：在当前帧最底部连续分配“新帧头 + this + 参数”，
//     参数直接计算进被调用者帧里，调用时零拷贝（与 JSC 相同）
#pragma once
#include <climits>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bytecode/UnlinkedCodeBlock.h"

namespace JSC {

class BytecodeGenerator {
public:
    // 为一个函数（或程序）生成字节码。outerScopes：外层函数的闭包作用域链（由内向外）
    static std::shared_ptr<UnlinkedCodeBlock> generate(const FunctionNode& fn,
                                                       const std::vector<std::map<std::string, int>>& outerScopes = {});

private:
    BytecodeGenerator(const FunctionNode& fn, const std::vector<std::map<std::string, int>>& outerScopes);
    void generateBody();

    static constexpr int32_t kAnyReg = INT32_MIN;

    // ---------------- 变量解析 ----------------
    struct VarLocation {
        enum Kind { Local, Closure, Callee, Global } kind = Global;
        int32_t reg = 0;    // Local：寄存器
        int depth = 0;      // Closure：从当前作用域向外几层
        int index = 0;      // Closure：作用域中的槽位
    };
    VarLocation resolve(const std::string& name);
    void analyzeScopes();

    // ---------------- 寄存器 ----------------
    int32_t newTemporary();
    // 连续分配 n 个临时寄存器，返回地址最低（编号最小）的一个；其余为 base+1..base+n-1
    int32_t newContiguousTemporaries(int n);
    struct TempScope {
        BytecodeGenerator& g;
        int saved;
        explicit TempScope(BytecodeGenerator& gen) : g(gen), saved(gen.m_numTemps) {}
        ~TempScope() { g.m_numTemps = saved; }
    };
    int32_t constant(const ConstantValue& c);
    int32_t numberConstant(double d) { return constant({ConstantValue::Number, d, {}}); }
    int identifier(const std::string& s);
    int newMetadata() { return m_cb->numMetadata++; }

    // ---------------- 指令发射 ----------------
    int emit(OpcodeID op, std::initializer_list<int32_t> operands);
    struct Label {
        int position = -1;
        std::vector<std::pair<int, int>> refs;  // (指令起始, 操作数下标)
    };
    void emitJump(OpcodeID op, Label& l, int32_t cond = 0);
    void bind(Label& l);
    void patch(Label& l);

    // ---------------- 表达式 / 语句 ----------------
    int32_t emitExpr(const Node* n, int32_t dst = kAnyReg);
    int32_t finalDst(int32_t dst) { return dst == kAnyReg ? newTemporary() : dst; }
    int32_t move(int32_t dst, int32_t src);
    int32_t emitBinary(const BinaryNode* n, int32_t dst);
    int32_t emitLogical(const BinaryNode* n, int32_t dst);
    int32_t emitAssign(const AssignNode* n, int32_t dst);
    int32_t emitUpdate(const UpdateNode* n, int32_t dst);
    int32_t emitCall(const CallNode* n, int32_t dst);
    int32_t emitLoadVar(const std::string& name, int32_t dst, bool forTypeof = false);
    void emitStoreVar(const std::string& name, int32_t value);
    void emitBinaryOp(Tok op, int32_t dst, int32_t lhs, int32_t rhs);
    void emitCondJump(const Node* cond, Label& target, bool jumpIfTrue);
    void emitStmt(const Node* n);
    void emitLoop(const LoopNode* n);
    void emitTry(const TryNode* n);
    void emitFunctionDecls();
    int functionIndex(const std::shared_ptr<FunctionNode>& f);
    static bool mayHaveSideEffects(const Node* n);

    // ---------------- 控制流上下文 ----------------
    // 受保护区域：一个 catch 或 finally 处理器覆盖的字节码区间集合
    struct Region {
        std::vector<std::pair<int, int>> ranges;
        int openStart = -1;
        Label handler;
    };
    struct ControlContext {
        enum Kind { Loop, Finally } kind;
        Label* breakLabel = nullptr;
        Label* continueLabel = nullptr;
        const Node* finallyBlock = nullptr;
        size_t regionDepth = 0;  // 进入此上下文时 region 栈的深度
    };
    void pushRegion();
    void popRegion(std::vector<HandlerInfo>& out);
    // 跳出若干层上下文（break/continue/return）：内联执行经过的 finally 块
    void emitJumpThroughFinally(size_t targetContextDepth, size_t targetRegionDepth,
                                const std::function<void()>& emitFinalJump);

    const FunctionNode& m_fn;
    std::shared_ptr<UnlinkedCodeBlock> m_cb;
    std::map<std::string, int32_t> m_locals;     // 名字 → 局部寄存器（参数是正编号）
    std::map<std::string, int> m_closureSlots;   // 被捕获变量 → 作用域槽位（第 11 步）
    std::vector<std::map<std::string, int>> m_outerScopes;  // 外层函数的闭包槽位（第 11 步）
    int m_numTemps = 0;
    int32_t m_completion = 0;  // 程序的完成值寄存器
    int32_t m_scopeReg = kAnyReg;  // kAnyReg：本函数不需要作用域寄存器
    int32_t scopeOperand() { return m_scopeReg == kAnyReg ? constant({ConstantValue::Undefined}) : m_scopeReg; }
    std::vector<ControlContext> m_controlStack;
    std::vector<Region> m_regions;
    std::vector<HandlerInfo> m_pendingHandlers;
    int m_currentLine = 0;
    friend struct FunctionScopeInfo;
};

}  // namespace JSC
