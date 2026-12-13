// 函数相关的 cell（对应 JSC 的 runtime/JSFunction.h、FunctionExecutable.h、JSLexicalEnvironment.h）。
//
//   JSFunction ──executable──▶ FunctionExecutable ──(惰性)──▶ CodeBlock
//        │                         │
//        └──scope──▶ JSLexicalEnvironment ──parent──▶ ... ──▶ undefined（全局）
//
// - FunctionExecutable：函数“源码级”的共享部分。同一个函数表达式每次求值都会创建新的 JSFunction，
//   但它们共享同一个 FunctionExecutable（以及首次调用时才生成的字节码 CodeBlock）。
// - JSLexicalEnvironment：被内层函数捕获的变量存放处（JSC 中叫 scope object）。
//   未被捕获的变量仍然放在寄存器里，这是 JSC 闭包性能的关键。
// - JSFunction：JS 函数对象 = executable + 定义时的作用域；或者是 C++ 实现的原生函数。
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "runtime/JSObject.h"

namespace JSC {

struct FunctionNode;
class CodeBlock;

class FunctionExecutable : public JSCell {
public:
    DECLARE_INFO;
    using ScopeChain = std::vector<std::map<std::string, int>>;
    static FunctionExecutable* create(VM& vm, std::shared_ptr<FunctionNode> node, ScopeChain outer);

    const FunctionNode& node() const { return *m_node; }
    const std::string& name() const;
    int numParameters() const;  // 不含 this
    // 首次调用时生成字节码并链接（对应 JSC 的 FunctionExecutable::prepareForExecution）
    CodeBlock* codeBlock(VM& vm);
    CodeBlock* codeBlockIfExists() const { return m_codeBlock; }

    static void visitChildren(JSCell*, SlotVisitor&);
    FunctionExecutable(std::shared_ptr<FunctionNode> n, ScopeChain outer)
        : JSCell(&s_info, JSType::Executable), m_node(std::move(n)), m_outerScopes(std::move(outer)) {}

private:
    std::shared_ptr<FunctionNode> m_node;
    ScopeChain m_outerScopes;
    CodeBlock* m_codeBlock = nullptr;
};

class JSLexicalEnvironment : public JSCell {
public:
    DECLARE_INFO;
    static JSLexicalEnvironment* create(VM& vm, JSValue parent, int numSlots);
    JSValue parent() const { return m_parent; }
    JSValue& slot(int i) { return m_slots[i]; }
    int size() const { return static_cast<int>(m_slots.size()); }

    static void visitChildren(JSCell*, SlotVisitor&);
    JSLexicalEnvironment(JSValue parent, int n)
        : JSCell(&s_info, JSType::LexicalEnvironment), m_parent(parent), m_slots(n, JSValue::undefined()) {}

private:
    JSValue m_parent;
    std::vector<JSValue> m_slots;
};

// 原生函数：thisValue、参数数组（argc 个，不含 this）
using NativeFunction = JSValue (*)(VM&, JSValue thisValue, const JSValue* args, int argc);

class JSFunction : public JSObject {
public:
    DECLARE_INFO;
    static JSFunction* create(VM& vm, FunctionExecutable* e, JSValue scope);
    static JSFunction* createNative(VM& vm, const std::string& name, NativeFunction f, int length = 0);

    bool isNative() const { return m_native != nullptr; }
    NativeFunction native() const { return m_native; }
    FunctionExecutable* executable() const { return m_executable; }
    JSValue scope() const { return m_scope; }
    std::string name() const;

    static void visitChildren(JSCell*, SlotVisitor&);
    explicit JSFunction(Structure* s) : JSObject(s, &s_info) {}

private:
    FunctionExecutable* m_executable = nullptr;
    JSValue m_scope = JSValue::undefined();
    NativeFunction m_native = nullptr;
    std::string m_nativeName;
};

inline bool isFunction(JSValue v) { return v.isCell() && v.asCell()->isFunction(); }
inline JSFunction* asFunction(JSValue v) { return static_cast<JSFunction*>(v.asCell()); }

}  // namespace JSC
