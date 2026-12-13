// VM：一个 JS 虚拟机实例的全部状态（对应 JSC 的 runtime/VM.h）。
// 本步骤只包含 Heap，后续步骤逐渐加入 Structure 缓存、全局对象、解释器等。
#pragma once
#include <new>
#include <utility>

#include "heap/Heap.h"

namespace JSC {

class VM {
public:
    VM();
    ~VM();
    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    Heap heap;
};

// 在 GC 堆上创建 cell：分配（可能触发 GC）→ placement new。
// JSC 约定：构造函数里不能再分配 GC 对象（此时 cell 还未完全初始化），
// 需要分配的初始化工作放到 finishCreation() 里。
template <class T, class... A>
T* allocateCell(VM& vm, A&&... args) {
    void* p = vm.heap.allocate(sizeof(T));
    return new (p) T(std::forward<A>(args)...);
}

}  // namespace JSC
