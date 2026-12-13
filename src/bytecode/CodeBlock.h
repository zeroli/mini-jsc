// CodeBlock：链接后的、可执行的字节码（对应 JSC 的 bytecode/CodeBlock.h）。
//
// UnlinkedCodeBlock 与 VM 无关，可以缓存/共享；CodeBlock 则把它“链接”到某个 VM：
//   - 常量描述 → 真正的 JSValue（字符串常量变成 JSString cell）
//   - 标识符字符串 → 驻留的 Identifier
//   - 为每个需要 Metadata 的指令分配一份可写的 Metadata（内联缓存、剖析数据）
// CodeBlock 本身是 GC cell：它被调用帧的 codeBlock 槽引用，并负责标记常量。
// 后续步骤还会把 Baseline/DFG/FTL 编译出的代码挂在 CodeBlock 上。
#pragma once
#include <memory>
#include <vector>

#include "bytecode/UnlinkedCodeBlock.h"
#include "bytecode/ValueProfile.h"
#include "jit/JITCode.h"
#include "runtime/Identifier.h"
#include "runtime/JSCell.h"
#include "runtime/JSValue.h"

namespace JSC {

class Structure;
class JSObject;
class FunctionExecutable;

// 指令附带的可写数据（JSC 中每种操作码有自己的 Metadata 结构，这里统一成一个）
struct Metadata {
    uint32_t executionCount = 0;

    // ---- 内联缓存（第 10 步，对应 JSC 的 GetByIdModeMetadata / PutByIdModeMetadata）----
    enum class CacheMode : uint8_t {
        Unset,
        Self,        // get/put：属性就在对象自身，structure 相同即可直接按 offset 读写
        Proto,       // get：属性在直接原型 holder 上，还需检查 holder 的 structure
        Transition,  // put：添加新属性，structure → newStructure，且无需扩容 butterfly
    };
    CacheMode mode = CacheMode::Unset;
    Structure* structure = nullptr;
    Structure* newStructure = nullptr;  // Transition
    JSObject* holder = nullptr;         // Proto
    Structure* holderStructure = nullptr;
    int offset = -1;

    // ---- 剖析信息（第 15 步）----
    // 算术指令：两个操作数见过的类型 + 结果类型（int32 相加得到 double 即“溢出”）（≈ ArithProfile）
    // get_by_val/put_by_val：lhs = base 类型，rhs = key 类型（≈ ArrayProfile）
    // 读取类指令（get_by_id/get_by_val/get_global/get_closure_var/call）：result = 结果类型（≈ ValueProfile）
    SpeculatedType lhsType = SpecNone;
    SpeculatedType rhsType = SpecNone;
    SpeculatedType resultType = SpecNone;
    bool didOverflow() const { return isSpeculated(lhsType, SpecInt32) && isSpeculated(rhsType, SpecInt32) && (resultType & SpecDouble); }
};

// 代码当前运行在哪一层（对应 JSC 的 JITType）
enum class JITType : uint8_t { InterpreterThunk, BaselineJIT, DFGJIT, FTLJIT };
const char* jitTypeName(JITType t);

class CodeBlock : public JSCell {
public:
    DECLARE_INFO;
    // owner：持有 AST 的根节点，保证 UnlinkedCodeBlock 引用的内层函数节点一直存活
    static CodeBlock* create(VM& vm, std::shared_ptr<UnlinkedCodeBlock> unlinked,
                             std::shared_ptr<FunctionNode> owner = nullptr);

    const UnlinkedCodeBlock& unlinked() const { return *m_unlinked; }
    const int32_t* instructions() const { return m_unlinked->instructions.data(); }
    int numParameters() const { return m_unlinked->numParameters; }
    int numVars() const { return m_unlinked->numVars; }
    int numCalleeLocals() const { return m_unlinked->numCalleeLocals; }
    JSValue constant(int32_t reg) const { return m_constants[reg - FirstConstantRegisterIndex]; }
    Identifier identifier(int i) const { return m_identifiers[i]; }
    Metadata& metadata(int i) { return m_metadata[i]; }
    FunctionExecutable* functionDecl(int i) const { return m_functions[i]; }
    // 找到覆盖 pc 的第一个异常处理器，返回其目标；没有则返回 -1
    int handlerFor(int pc) const;
    // 字节码偏移对应的源码行号（异常对象的 line 属性用）
    int lineForPC(int pc) const;

    int numMetadata() const { return static_cast<int>(m_metadata.size()); }
    std::string name() const { return m_unlinked->name.empty() ? std::string("<anonymous>") : m_unlinked->name; }

    // ---- 分层编译（第 15 步）----
    // 执行计数器（≈ JSC 的 BaselineExecutionCounter）：入口/回边时累加，达到阈值返回 true
    bool addToCounter(int weight, int threshold) {
        m_executeCounter += weight;
        return m_executeCounter >= threshold;
    }
    int executeCounter() const { return m_executeCounter; }
    void resetCounter() { m_executeCounter = 0; }
    JITType jitType() const { return m_jitType; }
    void setJITType(JITType t) { m_jitType = t; }
    // 各层编译产物（第 16 步起）：Baseline 一直保留；优化代码（DFG/FTL）可能被丢弃（jettison）
    JITCode* baselineCode() const { return m_baselineCode.get(); }
    JITCode* optimizedCode() const { return m_optimizedCode.get(); }
    JITCode* bestJITCode() const { return m_optimizedCode ? m_optimizedCode.get() : m_baselineCode.get(); }
    void setBaselineCode(std::unique_ptr<JITCode> c);
    void setOptimizedCode(std::unique_ptr<JITCode> c);
    // 优化代码推测失败太多次：丢弃它，回到 Baseline 继续收集剖析信息（≈ CodeBlock::jettison）
    void jettisonOptimizedCode();
    unsigned osrExitCount = 0;
    unsigned jettisonCount = 0;
    bool dfgCompileFailed = false;  // 编译失败（如含异常处理器）后不再尝试
    bool ftlCompileFailed = false;
    const JSValue* constantPtr(int32_t reg) const { return &m_constants[reg - FirstConstantRegisterIndex]; }
    // 本 CodeBlock 每次调用的次数（教学统计）
    uint64_t callCount = 0;
    // 剖析信息的文本转储（mjsc --dump-profile）
    std::string dumpProfile() const;

    static void visitChildren(JSCell*, SlotVisitor&);
    explicit CodeBlock(std::shared_ptr<UnlinkedCodeBlock> u)
        : JSCell(&s_info, JSType::Executable), m_unlinked(std::move(u)) {}

private:
    int m_executeCounter = 0;
    JITType m_jitType = JITType::InterpreterThunk;
    std::unique_ptr<JITCode> m_baselineCode;
    std::unique_ptr<JITCode> m_optimizedCode;
    std::vector<std::unique_ptr<JITCode>> m_graveyard;
    std::shared_ptr<UnlinkedCodeBlock> m_unlinked;
    std::shared_ptr<FunctionNode> m_owner;
    std::vector<JSValue> m_constants;
    std::vector<Identifier> m_identifiers;
    std::vector<Metadata> m_metadata;
    std::vector<FunctionExecutable*> m_functions;  // 内层函数（new_func 的 f 操作数下标）
};

}  // namespace JSC
