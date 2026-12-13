# 第 17 步：DFG 优化编译器（Data Flow Graph JIT）

## 目标

JSC 的第三层是 DFG（Data Flow Graph）JIT。它的核心思想是：
**利用低层收集到的剖析信息做“推测”（speculation），生成只适用于常见情况的快速代码；
一旦推测失败，就通过 OSR exit 退回 Baseline 继续执行。**

本步实现：

| 组件 | 文件 | 对应 JSC |
|---|---|---|
| IR：Node / BasicBlock / Graph | `src/dfg/DFGGraph.h/.cpp` | `dfg/DFGGraph.h`、`DFGNode.h`、`DFGNodeType.h` |
| 字节码 → 图 | `src/dfg/DFGByteCodeParser.cpp` | `dfg/DFGByteCodeParser.cpp` |
| 优化阶段 | `src/dfg/DFGPhases.cpp` | `DFGConstantFoldingPhase`、`DFGCSEPhase`、`DFGDCEPhase` |
| 执行器 + OSR exit | `src/dfg/DFGJITCode.h/.cpp` | `DFGSpeculativeJIT`、`DFGOSRExit` |
| 编译入口 | `src/dfg/DFGPlan.h` 中的 `compileDFG` | `dfg/DFGPlan.cpp` |
| 分层 | `Interpreter::checkTierUp` | `operationOptimize` / `triggerTierUpNow` |

## 1. 分层流程

```
LLInt ──(baselineThreshold)──> Baseline ──(dfgThreshold)──> DFG ──(第 18 步)──> FTL
  ▲                               ▲                           │
  └──────── 解释执行 ─────────────┴──── OSR exit ◄────────────┘ 推测失败
```

`checkTierUp` 在 `enter`（权重 `entryWeight`）和 `loop_hint`（权重 `loopWeight`）处累加计数。
Baseline 层的计数超过 `dfgThreshold` 时调用 `compileDFG`：

- 成功：`cb->setOptimizedCode(...)`，`jitType` 变为 DFG。入口处的代码立即切换过去；
  循环头处则 **OSR entry** 到对应的块。
- 失败（例如函数里有 `try/catch`）：设置 `cb->dfgCompileFailed`，以后不再尝试。
- 已经被作废（jettison）3 次的函数不再优化，相当于 JSC 里“这个函数太不稳定”的判断。

## 2. IR：CPS 形式的图

```
Block #1 (bc#12) preds: #0 #2
  @5 = LoopHint()  bc#12
  @6 = GetLocal() loc1  bc#13
  @7 = JSConstant() 1000  bc#13
  @8 = Compare(@6, @7)  bc#13
  @9 = Branch(@8) -> #2 -> #3  bc#17
```

- 节点通过 `children`（节点下标）引用其他节点的值，形成数据流图。基本块组成控制流图。
- **CPS（continuation-passing style）**：局部变量通过 `GetLocal`/`SetLocal` 访问调用帧。
  解析器在每个块内维护“寄存器 → 当前值节点”的缓存。
  块内重复读取同一个寄存器会复用节点，写入后再读则直接取写入的值（存储转发）。
  跨块的数据流仍然经过帧。
- 每次写寄存器都会立即生成 `SetLocal`，所以 **帧在每条字节码边界上都是最新的**。
  这让 OSR exit 极其简单：只要把栈指针恢复好，从失败节点的起源字节码（`bytecodeOffset`）
  开始交给 Baseline 执行即可。推测检查总是出现在副作用之前，重新执行这条字节码是安全的。

## 3. 推测（Speculation）

解析器读取第 15 步的剖析信息和第 10 步的内联缓存，为每个操作选择模式：

| 字节码 | 剖析结果 | DFG 节点 | 失败时 |
|---|---|---|---|
| `add/sub/mul/mod` | 操作数、结果都只见过 int32 | `ArithAdd<Int32>` 等 | 输入非 int32、溢出、-0 → exit |
| `add/sub/mul/div/mod` | 操作数只见过数字 | `ArithXxx<Double>` | 输入非数字 → exit |
| `get_by_id` | IC 为 Self | `CheckStructure` + `GetByOffset` | 形状不同 → exit |
| `get_by_id` | IC 为 Proto | `CheckStructure(o)` + `CheckStructure(原型常量)` + `GetByOffset(原型)` | 同上 |
| `put_by_id` | IC 为 Self | `CheckStructure` + `PutByOffset` | 同上 |
| `get_by_val` | base 只见过数组，key 只见过 int32 | `GetByVal<Int32>` | 类型不符 → exit；越界/空洞走慢路径 |
| 其他 | — | 通用节点（调用 runtime，与 Baseline 语义相同） | 不会 exit |

`div` 永远不用 Int32 模式（`7/2` 的结果不是整数）。

## 4. 优化阶段

1. **常量折叠**（`constantFolding`）：输入全是数字常量的算术或比较节点在编译期算出结果；
   条件为常量的 `Branch` 变成 `Jump`。例如 `s + (2 * 3 + 1)` 会折叠成 `s + 7`。
2. **局部 CSE**（`localCSE`）：在块内合并重复计算。
   - 纯节点（常量、推测模式的算术……）：操作和输入都相同就复用。
   - `CheckStructure(o, S)` 与 `GetByOffset(o, off)`：在遇到“可能改写堆”（clobber）的节点之前只做一次。
     clobber 包括调用、通用属性访问、通用算术（可能调用 `valueOf`）等。

     ```js
     function len(p) { return p.x * p.x + p.y * p.y; }
     // 4 次 get_by_id → 1 个 CheckStructure + 2 个 GetByOffset
     ```
3. **DCE**（`deadCodeElimination`）：无副作用且无人使用的节点被删除，反复执行直到不动点。

## 5. 执行器与 OSR

真正的 DFG 会做寄存器分配并生成机器码。本项目用 `OptimizedJITCode::execute` 直接运行优化后的图：

- 节点值放在 `values[节点下标]` 中。这个数组在 C++ 堆上，因此用 `MarkedArgumentBuffer`
  注册为 GC 根（≈ 机器码里活跃寄存器由保守栈扫描找到）。
- **OSR entry**：`execute(fp, offset)` 中 `offset` 不为 0 时，找到以该 `loop_hint` 开头的块，从那里开始执行。
  帧里已经是 Baseline 算好的局部变量，而块开头的缓存为空，一切都从帧读取。
- **OSR exit**：
  1. 推测检查失败时，`++osrExitCount` 并记录日志 `osr-exit: f at bc#N (ArithAdd)`。
  2. 超过 `maxOSRExits` 次时 jettison：把代码移入 CodeBlock 的“墓地”（当前仍可能有帧在执行它），
     并清零计数器。
  3. 调用 `baselineCode()->execute(fp, 起源字节码)` 完成本次调用的剩余部分。

  Baseline 在重新执行失败的那条字节码时会更新剖析信息（例如记下“结果出现过 double”）。
  之后重新编译 DFG 时就会选择更保守的模式。这就是 JSC 中“推测 → 失败 → 重新剖析 → 重新编译”的闭环。
- 异常：含 `catch` 的函数不编译，因此异常一律飞出本帧。`annotateExceptionLine` 会记录出错行号。

## 6. 测试

`tests/test_dfg.cpp`：

- `dfg_matches_llint_on_corpus`：45 个差分程序分别在“立刻升级”和“剖析后升级”两种配置下，
  结果都必须与纯 LLInt 一致。
- `dfg_tier_up_and_speculation`：IR 中出现 `ArithMul<Int32>`。
- `dfg_osr_exit_on_overflow_and_jettison`：int32 溢出 → OSR exit → jettison → 用新剖析信息重新编译。
- `dfg_check_structure_cse`：CSE 之后剩 1 个 `CheckStructure` 和 2 个 `GetByOffset`；
  形状不同时 exit 结果仍然正确。
- `dfg_constant_folding_and_osr_entry`：常量折叠，以及从循环中途 OSR entry。
- `dfg_refuses_exception_handlers`：含 `try/catch` 的函数不编译。
- `dfg_gc_stress`：每 13 次分配触发一次 GC，验证节点值数组确实是根。

## 与 JSC 的差异

- JSC 的 DFG 有完整的类型推断（prediction propagation、abstract interpreter / CFA），
  会据此消除重复的类型检查。这里只在节点级别按剖析结果选择模式。
- JSC 的 DFG 支持内联（inlining）被调函数和异常处理；这里都没有实现。
- JSC 的 OSR exit 会生成专门的 exit 代码并做值恢复。CPS 形式下帧总是最新的，所以这里省去了恢复步骤；
  第 18 步的 FTL（SSA 形式）就需要 `exitState` 来恢复帧。
