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

void CodeBlock::visitChildren(JSCell* cell, SlotVisitor& v) {
    auto* cb = static_cast<CodeBlock*>(cell);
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
