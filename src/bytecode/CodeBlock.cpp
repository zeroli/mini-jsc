#include "bytecode/CodeBlock.h"

#include "heap/Heap.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

DEFINE_INFO(CodeBlock, nullptr);

CodeBlock* CodeBlock::create(VM& vm, std::shared_ptr<UnlinkedCodeBlock> unlinked, std::shared_ptr<FunctionNode> owner) {
    // 先分配 cell（构造函数不分配），再做会分配 GC 对象的链接工作。
    // 链接期间 cb 位于 C++ 栈上，保守扫描会把它当作根，已链接的常量也因此存活。
    CodeBlock* cb = allocateCell<CodeBlock>(vm, std::move(unlinked));
    cb->m_owner = std::move(owner);
    vm.heap.addAlwaysRemembered(cb);
    const UnlinkedCodeBlock& u = *cb->m_unlinked;
    cb->m_constants.reserve(u.constants.size());
    for (auto& c : u.constants) {
        JSValue v;
        switch (c.kind) {
        case ConstantValue::Undefined: v = JSValue::undefined(); break;
        case ConstantValue::Null: v = JSValue::null(); break;
        case ConstantValue::True: v = JSValue::boolean(true); break;
        case ConstantValue::False: v = JSValue::boolean(false); break;
        case ConstantValue::Number: v = JSValue::number(c.number); break;
        case ConstantValue::String: v = jsString(vm, c.string); break;
        }
        cb->m_constants.push_back(v);
        vm.heap.writeBarrier(cb, v);
    }
    for (auto& s : u.identifiers) cb->m_identifiers.push_back(vm.ident(s));
    cb->m_metadata.resize(u.numMetadata);
    // 内层函数的外层作用域链 = 本函数体内可见的作用域链
    for (auto& f : u.functions) cb->m_functions.push_back(FunctionExecutable::create(vm, f, u.scopeChain));
    return cb;
}

int CodeBlock::handlerFor(int pc) const {
    for (auto& h : m_unlinked->handlers)
        if (pc >= h.start && pc < h.end) return h.target;
    return -1;
}

int CodeBlock::lineForPC(int pc) const {
    int line = 0;
    for (auto& e : m_unlinked->lineTable) {
        if (e.first > pc) break;
        line = e.second;
    }
    return line;
}

const char* jitTypeName(JITType t) {
    switch (t) {
    case JITType::InterpreterThunk: return "LLInt";
    case JITType::BaselineJIT: return "Baseline";
    case JITType::DFGJIT: return "DFG";
    case JITType::FTLJIT: return "FTL";
    }
    return "?";
}

std::string CodeBlock::dumpProfile() const {
    std::string out = name() + " [" + jitTypeName(m_jitType) + "] counter=" + std::to_string(m_executeCounter) + "\n";
    const auto& ins = m_unlinked->instructions;
    for (size_t pc = 0; pc < ins.size();) {
        const OpcodeInfo& info = opcodeInfo(static_cast<OpcodeID>(ins[pc]));
        const char* fmt = info.format;
        for (int i = 0; fmt[i]; ++i) {
            if (fmt[i] != 'm') continue;
            const Metadata& md = m_metadata[ins[pc + 1 + i]];
            out += "  [" + std::to_string(pc) + "] " + info.name;
            if (md.lhsType || md.rhsType)
                out += " lhs=" + speculationToString(md.lhsType) + " rhs=" + speculationToString(md.rhsType);
            out += " result=" + speculationToString(md.resultType);
            if (md.mode != Metadata::CacheMode::Unset) out += " ic=cached";
            out += "\n";
        }
        pc += info.length;
    }
    return out;
}

void CodeBlock::setBaselineCode(std::unique_ptr<JITCode> c) {
    m_baselineCode = std::move(c);
    if (!m_optimizedCode) m_jitType = JITType::BaselineJIT;
}

void CodeBlock::setOptimizedCode(std::unique_ptr<JITCode> c) {
    // 旧代码可能正在执行（例如 DFG 代码在入口处触发了 FTL 编译），先放进墓地
    if (m_optimizedCode) m_graveyard.push_back(std::move(m_optimizedCode));
    m_optimizedCode = std::move(c);
    m_jitType = m_optimizedCode ? m_optimizedCode->type() : (m_baselineCode ? JITType::BaselineJIT : JITType::InterpreterThunk);
}

void CodeBlock::jettisonOptimizedCode() {
    // 注意：调用者可能正在执行这份代码（OSR exit 时）；为简单起见把它挪进“墓地”，CodeBlock 销毁时才释放
    if (m_optimizedCode) m_graveyard.push_back(std::move(m_optimizedCode));
    setOptimizedCode(nullptr);
    ++jettisonCount;
    osrExitCount = 0;
    m_executeCounter = 0;
}

void CodeBlock::visitChildren(JSCell* cell, SlotVisitor& v) {
    auto* cb = static_cast<CodeBlock*>(cell);
    if (cb->m_baselineCode) cb->m_baselineCode->visitChildren(v);
    if (cb->m_optimizedCode) cb->m_optimizedCode->visitChildren(v);
    for (auto& g : cb->m_graveyard) g->visitChildren(v);
    for (JSValue c : cb->m_constants) v.append(c);
    for (auto* f : cb->m_functions) v.append(f);
    // JSC 中 IC 对 Structure 是弱引用（GC 后失效的缓存被清除）；这里简化为强引用
    for (auto& m : cb->m_metadata) {
        v.append(m.structure);
        v.append(m.newStructure);
        v.append(m.holder);
        v.append(m.holderStructure);
    }
}

}  // namespace JSC
