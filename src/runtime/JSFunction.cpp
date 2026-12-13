#include "runtime/JSFunction.h"

#include "bytecode/BytecodeGenerator.h"
#include "bytecode/CodeBlock.h"
#include "heap/Heap.h"
#include "parser/Nodes.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

DEFINE_INFO(FunctionExecutable, nullptr);
DEFINE_INFO(JSLexicalEnvironment, nullptr);
DEFINE_INFO(JSFunction, &JSObject::s_info);

// ------------------------------------------------------------------ FunctionExecutable

FunctionExecutable* FunctionExecutable::create(VM& vm, std::shared_ptr<FunctionNode> node, ScopeChain outer) {
    return allocateCell<FunctionExecutable>(vm, std::move(node), std::move(outer));
}

const std::string& FunctionExecutable::name() const { return m_node->name; }
int FunctionExecutable::numParameters() const { return static_cast<int>(m_node->params.size()); }

CodeBlock* FunctionExecutable::codeBlock(VM& vm) {
    if (!m_codeBlock) {
        auto unlinked = BytecodeGenerator::generate(*m_node, m_outerScopes);
        m_codeBlock = CodeBlock::create(vm, std::move(unlinked), m_node);
        vm.heap.writeBarrier(this, JSValue::cell(m_codeBlock));
    }
    return m_codeBlock;
}

void FunctionExecutable::visitChildren(JSCell* c, SlotVisitor& v) {
    v.append(static_cast<FunctionExecutable*>(c)->m_codeBlock);
}

// ------------------------------------------------------------------ JSLexicalEnvironment

JSLexicalEnvironment* JSLexicalEnvironment::create(VM& vm, JSValue parent, int numSlots) {
    return allocateCell<JSLexicalEnvironment>(vm, parent, numSlots);
}

void JSLexicalEnvironment::visitChildren(JSCell* c, SlotVisitor& v) {
    auto* e = static_cast<JSLexicalEnvironment*>(c);
    v.append(e->m_parent);
    for (JSValue s : e->m_slots) v.append(s);
}

// ------------------------------------------------------------------ JSFunction

JSFunction* JSFunction::create(VM& vm, FunctionExecutable* e, JSValue scope) {
    JSFunction* f = allocateCell<JSFunction>(vm, vm.functionStructure);
    f->m_executable = e;
    f->m_scope = scope;
    // 每个普通函数都可以作构造函数：F.prototype = { constructor: F }。
    // （JSC 会惰性创建 prototype 对象以节省内存，这里为简单起见立即创建）
    JSObject* proto = constructEmptyObject(vm);
    proto->put(vm, vm.ident("constructor"), JSValue::cell(f), DontEnum);
    f->put(vm, vm.ident("prototype"), JSValue::cell(proto), DontEnum);
    return f;
}

JSFunction* JSFunction::createNative(VM& vm, const std::string& name, NativeFunction fn, int length) {
    (void)length;
    JSFunction* f = allocateCell<JSFunction>(vm, vm.functionStructure);
    f->m_native = fn;
    f->m_nativeName = name;
    return f;
}

std::string JSFunction::name() const { return m_executable ? m_executable->name() : m_nativeName; }

void JSFunction::visitChildren(JSCell* c, SlotVisitor& v) {
    JSObject::visitChildren(c, v);
    auto* f = static_cast<JSFunction*>(c);
    v.append(f->m_executable);
    v.append(f->m_scope);
}

}  // namespace JSC
