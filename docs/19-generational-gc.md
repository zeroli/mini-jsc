# 第 19 步：分代垃圾回收（Generational GC）

## 目标

在第 4 步的标记-清除堆上实现 JSC 风格的**分代 GC**。核心观察是“大多数对象朝生夕死”（弱分代假说）：频繁做只处理新对象的 **Eden GC**，偶尔做一次 **Full GC**。

## JSC 的做法：粘性标记位（Sticky Mark Bits）

JSC 不移动对象，因此也没有“新生代区/老生代区”两块内存。它用标记位本身区分代际：

| 状态 | 含义 |
|------|------|
| 已标记 | 老对象（上一次 GC 存活） |
| 未标记且已分配 | 新对象（上次 GC 之后分配） |

- **Full GC**：先清除所有标记位，从根出发完整标记，然后清扫。
- **Eden GC**：**不清除**标记位。已标记的老对象被 `SlotVisitor::append` 视为“已访问”，不会被遍历，所以只会遍历新对象；清扫时只有未标记的新对象被回收。

存活下来的新对象被标记，于是自动“晋升”为老对象，不需要任何拷贝。

## 写屏障与记忆集

Eden GC 不遍历老对象，带来一个问题：如果新对象 Y **只**被老对象 O 引用，Y 就会被误回收。

解决办法是写屏障（`Heap::writeBarrier`）。每次往堆对象中写入引用后调用：

```cpp
void writeBarrier(const JSCell* owner, JSValue value) {
    if (isMarked(owner) && value.isCell() && !isMarked(value.asCell()))
        m_rememberedSet.insert(owner);   // 老 → 新 的边
}
```

Eden GC 开始时，把记忆集中的每个 owner **无条件**放入工作栈（`appendUnconditionally`），重新扫描它们的子对象，然后清空记忆集。

JSC 中对应 `CellState`（`PossiblyBlack` / `DefinitelyWhite`）和 JIT 代码里内联的屏障快路径。原理相同，只是把“是否已在记忆集”编码进了 cell 头部的一个字节。

### 写屏障覆盖的位置

| 写入点 | 文件 |
|--------|------|
| `putDirect` / `setStructure` / `putIndex` | `runtime/JSObject.cpp` |
| 闭包变量写入（LLInt / Baseline / DFG） | `Interpreter.cpp`、`JIT.cpp`、`DFGJITCode.cpp` |
| Structure 转换表 | `runtime/Structure.cpp` |
| FunctionExecutable 惰性创建 CodeBlock | `runtime/JSFunction.cpp` |
| CodeBlock 常量 | `bytecode/CodeBlock.cpp` |

### “永久记忆”的 CodeBlock

CodeBlock 内部有大量不经过屏障的写入：IC 元数据（`md.structure`、`md.holder` 等）、安装 Baseline/DFG/FTL 代码（代码中引用了常量 cell）。逐一加屏障容易遗漏，所以 CodeBlock 在创建时调用 `addAlwaysRemembered`，每次 Eden GC 都重新扫描所有已标记的 CodeBlock。

这样做是安全的，只是保守一些。JSC 中 CodeBlock 也是在 GC 期间特殊处理的（`CodeBlockSet`，以及对 IC 的弱引用清理）。

## 回收策略

`Heap::allocate` 在达到分配阈值（或压力模式）时选择 GC 类型：

- `m_oldBytes`：估计的老生代大小。Full GC 后它等于存活字节数，每次 Eden GC 累加晋升的字节数。
- 当 `m_oldBytes > max(minHeapBytes, 2 × 上次 Full GC 存活量)` 时做 Full GC，否则做 Eden GC。
- `heap.generational = false` 时总是做 Full GC，便于对比。
- `collect()` 的默认参数仍是 Full，显式调用保持旧语义。

## 校验器（Verifier）

`heap.verifyMarking = true` 时，每次 GC 标记完成后，再从根出发做一次**不依赖标记位**的完整遍历（用 `std::unordered_set` 记录已访问对象）。每发现一个“可达但未标记”的 cell，`verifierViolations` 加一。这意味着漏掉了写屏障，下一步清扫就会产生悬垂指针。

测试在所有差分程序上开启“每 11 次分配一次 GC + 校验器”，要求违规数为 0。另有测试故意绕过屏障，确认校验器能发现问题。

## 测试（`tests/test_generational_gc.cpp`）

- `gen_write_barrier_keeps_young_object_alive`：老对象存入新对象后进入记忆集，Eden GC 后新对象存活并晋升。
- `gen_barrier_filters_uninteresting_stores`：新对象作 owner、老对象存老对象，都不会进入记忆集。
- `gen_eden_reclaims_only_young`：Eden 只回收新垃圾；已死的老对象要等 Full GC 才回收。
- `gen_policy_eden_vs_full`：自动 GC 默认是 Eden；关闭分代后全是 Full。
- `gen_corpus_under_eden_stress_with_verifier`：全部 JIT 差分程序在 Eden 压力 + 校验器下结果正确且无违规。
- `gen_verifier_detects_missing_barrier`：校验器能检测漏掉的屏障。

## 与 JSC 的差异

- JSC 的 Full GC 是**并发、增量**的（Riptide 收集器），与 mutator 同时运行，并使用“分配即黑色”等技巧。这里两种 GC 都是 stop-the-world。
- JSC 的屏障是内联在 JIT 代码中的快路径（检查 cell 头的 `cellState` 与屏障阈值）。这里是 C++ 函数调用。
- JSC 中 IC 对 Structure 是弱引用。这里是强引用，并把 CodeBlock 视为永久记忆。
