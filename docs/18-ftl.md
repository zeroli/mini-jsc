# 第 18 步：FTL 优化编译器（SSA + GVN + LICM）

## 目标

FTL（Faster Than Light）是 JSC 的最高层编译器。它复用 DFG 的前端（字节码解析、推测、局部优化），
然后把图转换成 **SSA** 形式，做更昂贵的全局优化，最后交给 B3 后端生成高度优化的机器码。
本步实现 FTL 的中端：

| 阶段 | 文件 / 函数 | 对应 JSC |
|---|---|---|
| SSA 转换 | `src/ftl/FTLCompile.cpp` `convertToSSA` | `DFGSSAConversionPhase.cpp` |
| 全局值编号 | `globalValueNumbering` | `DFGGlobalValueNumberingPhase.cpp` |
| 循环不变量外提 | `loopInvariantCodeMotion` | `DFGLICMPhase.cpp` |
| 死代码消除（标记式） | `DFGPhases.cpp` `deadCodeElimination` | `DFGDCEPhase.cpp` |
| 编译入口 | `compileFTL` | `ftl/FTLCompile.cpp` |
| 带值恢复的 OSR exit | `OptimizedJITCode::execute` 中的 `exitState` 处理 | `FTLOSRExit`、`ValueRecovery` |

流水线：

```
parseBytecode → constantFolding → localCSE → DCE        （与 DFG 相同）
  → convertToSSA → globalValueNumbering → loopInvariantCodeMotion → DCE
```

## 1. 分层：DFG → FTL

DFG 代码在入口和 `LoopHint` 处继续调用 `checkTierUp`。计数超过 `ftlThreshold` 后：

- 编译 FTL 代码，`setOptimizedCode` 替换掉 DFG 代码；
- 旧的 DFG 代码此刻可能正在执行（编译就是由它触发的），所以被放进 CodeBlock 的墓地，不会立即释放；
- FTL 图是 SSA 形式，局部变量不在帧上，**没有 OSR entry**（`canEnterAt` 只接受 0）。
  因此新代码从下一次调用开始生效。真实的 JSC 为了从循环中途进入 FTL，会专门编译一份
  “FTL for OSR entry” 代码，这里省略了。

## 2. SSA 转换

DFG 的 CPS 图里，跨块的值都经过帧（`SetLocal` → `GetLocal`）。SSA 转换把它们变成节点之间的直接数据流。

1. 按逆后序（RPO）遍历可达块，删除不可达块。如果入口块有前驱（入口本身是循环头），放弃 FTL 编译。
2. 为每个块维护 `defs[变量] = 当前值节点`：
   - 入口块：为每个变量生成一个 `GetLocal`（此时帧里是参数和 undefined）；
   - 只有一个前驱：继承前驱的 `defs`；
   - 多个前驱：为每个变量生成一个 `Phi`。
3. 在块内：
   - `GetLocal r` 替换成 `defs[r]`；
   - `SetLocal r, v` 只更新 `defs[r] = v`，然后删除；
   - 可能 OSR exit 的节点记录 **exitState** = 当前所有 `(r, defs[r])`；
   - `Call`：被调用者从帧上读取 this 和参数，所以调用前为这些寄存器重新生成 `SetLocal`，
     调用后再生成 `GetLocal` 读回（被调用者可能修改了自己的参数槽）。
4. 在每个前驱的终结节点之前插入 `Upsilon(值) ^Phi`。
   这是 JSC SSA 的特有表示：Phi 的输入不挂在 Phi 上，而是由前驱里的 Upsilon “推”过去。
   执行器里，Upsilon 写 `shadow[phi]`，Phi 读 `shadow[phi]`。
5. **平凡 Phi 消除**：如果一个 Phi 的所有输入（除它自己外）都是同一个值，它就等于那个值。

```
Block #2 (bc#10) preds: #1 #3
  @40 = Phi()                 ; s
  @41 = Phi()                 ; i
  @12 = Compare(@41, @33)
  @13 = Branch(@12) -> #3 -> #4
Block #3 (bc#20) preds: #2
  @20 = ArithAdd<Int32>(@40, @41)   exit-state:5
  @22 = ArithInc(@41)
  @50 = Upsilon(@20) ^@40
  @51 = Upsilon(@22) ^@41
  @23 = Jump() -> #2
```

## 3. GVN（全局值编号）

1. 用 Cooper–Harvey–Kennedy 迭代算法计算支配树。
2. 沿支配树先序遍历，维护一个作用域化的哈希表（离开子树时撤销登记）。
3. 一个纯节点如果在支配它的块里已经计算过，就直接复用。

```js
function g(x, y, c) { var t = x * y; if (c) return x * y + t; return t; }
// 分支里的 x * y 被入口块的 x * y 替代
```

## 4. LICM（循环不变量外提）

1. 找自然循环：对每条回边 `B → H`（H 支配 B），循环体是所有能不经过 H 到达 B 的块。
2. 由内向外（循环体小的先处理）为每个循环确定**前置块**：
   - 循环头只有一个循环外前驱 P 时：如果 P 只有一个后继，P 就是前置块；
   - 否则在 P 与 H 之间插入一个新块。
3. 循环体里“所有输入都在循环外定义”的纯节点，被移到前置块的终结节点之前。
4. 外提推测性节点（例如 `ArithMul<Int32>`）是**推测性执行**：即使循环一次都不执行，它也会先执行。
   如果它在前置块里 exit：
   - `exitState` 取前置块末尾的变量值（`BasicBlock::tailState`）；
   - 起源字节码改为循环头（`loop_hint`）。

   这样 Baseline 会从循环开头正确地继续执行。

```js
function f(a, b, n) { var s = 0; for (var i = 0; i < n; i++) s = s + a * b; return s; }
// a * b 被外提到循环之前，只计算一次
```

## 5. 带值恢复的 OSR exit

SSA 下帧不再总是最新的。OSR exit 时，执行器先执行 `fp[r] = values[node]`
（对 exitState 中的每一项），把帧恢复成 Baseline 在这条字节码处期望的样子，然后调用
`baselineCode()->execute(fp, 起源字节码)`。

测试 `ftl_osr_exit_restores_ssa_values` 构造了一个循环中途 int32 溢出的场景：
`s`、`i` 只存在于 SSA 值中，退出后 Baseline 必须拿到正确的值才能算出 `3221225472`。

## 6. DCE 改为标记式

SSA 引入了 Phi ↔ Upsilon 的环形依赖（Upsilon 引用 Phi，Phi 的值又可能流回 Upsilon），
简单的“引用计数为零就删”无法删除整个无用的环。新的 DCE：

1. 从所有有副作用的节点（不可删除、且不是 Upsilon）出发，沿 `children` 和 `exitState` 标记；
2. Phi 被标记时，把喂给它的 Upsilon 也加入标记；
3. 未被标记的节点全部删除。

## 测试

`tests/test_ftl.cpp`：

- 差分语料：45 个程序在“立刻升级”与“剖析后升级”两种配置下，结果都与纯 LLInt 一致。
- SSA 形式：没有 `SetLocal`，有 `Phi`，`canEnterAt` 只接受入口。
- LICM：`licmHoisted ≥ 1`。
- GVN：`gvnEliminated ≥ 1`。
- 循环中途 OSR exit 后正确恢复值。
- 调用与闭包。
- GC 压力测试。

## 与 JSC 的差异

- JSC 的 FTL 把 DFG SSA 降级到 B3 IR，再到 Air（汇编级 IR），做寄存器分配、指令选择等；
  这里直接解释执行 SSA 图。
- JSC 的 LICM 会检查节点是否“在循环前置块执行也安全”（`safeToExecute`），并用 abstract interpreter
  证明类型检查可以外提；这里只外提纯节点，推测失败时靠 OSR exit 兜底。
- JSC 有 FTL OSR entry（为循环中途进入专门编译的一份代码）；这里只能从函数入口进入。
