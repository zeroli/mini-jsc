# 05 堆与垃圾回收：MarkedBlock / JSCell / 标记-清除

对应 JSC 的 `heap/Heap.cpp`、`heap/MarkedBlock.h`、`heap/PreciseAllocation.h`、
`heap/SlotVisitor.h`、`runtime/JSCell.h`。

## JSCell 与 ClassInfo

所有 GC 对象继承 [`JSCell`](../src/runtime/JSCell.h)。JSC **不使用 C++ 虚函数**，
而是每个类型一张静态 `ClassInfo` 方法表（`DECLARE_INFO`/`DEFINE_INFO`），GC 通过它调用：

- `visitChildren(cell, visitor)`：把 cell 引用的其他 cell 交给 visitor 标记；
- `destroy(cell)`：清扫时析构（释放 `std::string`、butterfly 等 C++ 资源）。

`ClassInfo::parent` 形成继承链，`inherits()` 用来做类型检查（JSC 的 `jsDynamicCast`）。

## 分配：尺寸级别 + MarkedBlock

- 16KB、按 16KB 对齐的 [`MarkedBlock`](../src/heap/MarkedBlock.h)，块里只放同一尺寸的 cell，
  块头里有 `marks` 和 `allocated` 两个位图（按 16 字节原子编号）。
- 指针 `& ~(16KB-1)` 即得块头 → O(1) 读写标记位。
- 尺寸级别：16..128 按 16 递增，再到 2048 大约 1.25 倍递增。每个级别一个 `SizeClassAllocator`，
  快路径是从空闲链表弹出一个 cell。
- 大于 2048 字节的走 [`PreciseAllocation`](../src/heap/MarkedBlock.h)（单独 malloc）。
  与 JSC 相同的技巧：它的 cell 地址 **≡ 8 (mod 16)**，而块内 cell 都 16 字节对齐，
  所以 `ptr & 8` 就能区分两种分配。

## 回收：标记-清除

`Heap::collect()`：

1. 完成上一轮还没做完的惰性清扫（保证 `allocated` 位准确）。
2. 清除所有标记位。
3. **标记根集合**：
   - **保守栈扫描**：`setjmp` 把寄存器溢出到栈，然后逐字扫描当前线程栈；
     任何看起来指向（或指入）一个已分配 cell 的字都当作根。JSC 正是这样处理 C++ 栈的，
     所以引擎的 C++ 代码可以随意把 `JSValue` 放在局部变量里，不需要 V8 式的 HandleScope。
   - **显式根**：`addRootMarker` 注册的回调（VM 的全局对象、解释器寄存器文件等）。
4. `SlotVisitor::drain()`：工作栈 + `visitChildren`，直到没有灰色对象。
5. 大对象立即清扫；普通块只打上 `needsSweep` 标记——**惰性清扫**：分配器缺空闲 cell 时
   才清扫下一个块，把析构成本分摊到分配中。每个块每个周期只清扫一次（新分配的 cell
   没有标记位，重复清扫会误回收）。

下一次 GC 阈值 = max(1MB, 存活字节 × 2)。`gcStressInterval` 可强制每 N 次分配做一次 GC，
用来暴露“根集合遗漏”的 bug。

## 编程约定（与 JSC 一致）

- `allocateCell<T>(vm, ...)` = 分配（可能 GC）+ placement new；内存预先清零。
- **构造函数里不能分配 GC 对象**：此时 cell 尚未构造完，GC 可能扫描到半初始化对象。
  需要分配的初始化放到 `create()` 里构造之后（JSC 的 `finishCreation`）。
- 放在 C++ 堆内存（如 `std::vector`）里的 `JSValue` 保守扫描看不到，
  要用 `MarkedArgumentBuffer` 注册为根。
- `DeferGC` RAII 在一段代码内禁止 GC。
