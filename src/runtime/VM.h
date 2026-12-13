// VM：一个 JS 虚拟机实例的全部状态（对应 JSC 的 runtime/VM.h）。
#pragma once
#include <map>
#include <new>
#include <utility>

#include "heap/Heap.h"
#include "runtime/Identifier.h"

namespace JSC {

class Structure;
class JSObject;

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
    // 按原型缓存的“空对象”初始 Structure（对应 JSC 的 StructureCache）
    Structure* emptyStructureForPrototype(JSValue proto);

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
