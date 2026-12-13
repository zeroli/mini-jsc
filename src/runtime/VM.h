// VM：一个 JS 虚拟机实例的全部状态（对应 JSC 的 runtime/VM.h）。
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <utility>
#include <vector>

#include "heap/Heap.h"
#include "runtime/Identifier.h"
#include "runtime/Options.h"

namespace JSC {

class Structure;
class JSObject;
class Interpreter;

class VM {
public:
    VM();
    ~VM();
    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    Heap heap;
    IdentifierTable identifierTable;
    Identifier ident(const std::string& s) { return identifierTable.get(s); }

    unsigned nextStructureID = 1;
    // 原型为 null 的空对象 Structure、数组 Structure（原型会在第 14 步设置为 Array.prototype）
    Structure* nullPrototypeObjectStructure = nullptr;
    Structure* arrayStructure = nullptr;
    // 函数对象的 Structure（原型会在第 14 步设置为 Function.prototype）
    Structure* functionStructure = nullptr;
    // Object.prototype（第 14 步创建；之前为 null，普通对象没有原型）
    JSValue objectPrototype = JSValue::null();
    // 其余内建原型（第 14 步）
    JSValue functionPrototype = JSValue::null();
    JSValue arrayPrototype = JSValue::null();
    JSValue stringPrototype = JSValue::null();
    JSValue numberPrototype = JSValue::null();
    JSValue booleanPrototype = JSValue::null();
    // print / console.log 的输出（测试可替换以捕获输出）
    std::function<void(const std::string&)> printHook;
    // Error.prototype 与各 NativeError.prototype（第 13 步，下标见 ErrorType）
    JSObject* errorPrototypes[7] = {};
    // 按原型缓存的“空对象”初始 Structure（对应 JSC 的 StructureCache）
    Structure* emptyStructureForPrototype(JSValue proto);

    // 全局对象：程序顶层的 var/函数声明都是它的属性（第 14 步换成带内建函数的 JSGlobalObject）
    JSObject* globalObject = nullptr;
    // 当前正在传播的 JS 异常值（GC 根）；没有异常时为 empty
    JSValue exception;
    std::unique_ptr<Interpreter> interpreter;
    // 内联缓存命中统计（第 10 步，教学用）
    struct { uint64_t hits = 0, misses = 0; } icStats;
    // 引擎参数与分层编译事件记录（第 15 步）
    Options options;
    std::vector<std::string> tierUpLog;
    void logTierUp(const std::string& msg) {
        if (options.logTierUp) tierUpLog.push_back(msg);
    }

    // 解析 → 生成字节码 → 链接 CodeBlock → 由 LLInt 执行，返回程序完成值。
    // 语法错误抛 SyntaxError；未捕获的 JS 异常抛 JSException（值在 exception 中）。
    JSValue evaluate(const std::string& source);
    // 从 C++ 调用一个 JS 值（函数）：非函数抛 TypeError
    JSValue call(JSValue callee, JSValue thisValue, const std::vector<JSValue>& args);

private:
    std::map<uint64_t, Structure*> m_structureCache;
    size_t m_rootMarkerId = 0;
};

// 在 GC 堆上创建 cell：分配（可能触发 GC）→ placement new。
// JSC 约定：构造函数里不能再分配 GC 对象（此时 cell 还未完全初始化），
// 需要分配的初始化工作放到 create()/finishCreation() 里。
template <class T, class... A>
T* allocateCell(VM& vm, A&&... args) {
    void* p = vm.heap.allocate(sizeof(T));
    return new (p) T(std::forward<A>(args)...);
}

}  // namespace JSC
