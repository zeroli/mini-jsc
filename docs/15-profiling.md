# 第 15 步：值剖析与分层编译计数器

## 为什么需要剖析
JS 是动态类型语言，`a + b` 可能是整数加法、浮点加法、字符串拼接，甚至调用用户的 `valueOf`。
JSC 的思路是：**低层（LLInt、Baseline）一边执行一边记录看到的类型，高层（DFG、FTL）据此“推测”并生成专用代码**，
推测失败时 OSR exit 回到低层。本步实现“记录”这一半。

## 数据结构（`bytecode/ValueProfile.h`、`CodeBlock.h`）
| 本项目 | JSC 对应 | 记录内容 |
|---|---|---|
| `SpeculatedType` 位集合 | `SpeculatedType.h` | Int32 / Double / Boolean / Other / String / Array / Function / Object ... |
| `Metadata::lhsType/rhsType/resultType`（算术指令） | `ArithProfile`（BinaryArithProfile） | 操作数和结果类型；int32+int32 得到 double 即 **溢出** (`didOverflow`) |
| 同上（get_by_val/put_by_val） | `ArrayProfile` | base 是否数组、key 是否 int32 |
| `resultType`（get_by_id/get_global/get_closure_var/call） | `ValueProfile` | 读出值/调用返回值的类型 |

每条带 `m` 操作数的指令都有自己的 Metadata，因此剖析是**按指令位置**的：同一个函数里两处 `a+b` 各自统计。

## 执行计数器（`ExecutionCounter`）
- 函数入口 `op_enter` 加 `entryWeight`（默认 15），循环回边 `op_loop_hint` 加 `loopWeight`（默认 1）；
- 达到 `Options::baselineThreshold` 时触发 LLInt → Baseline（本步只写日志 `vm.tierUpLog`，第 16 步真正编译）；
- 循环回边计数让“只调用一次但循环很久”的代码也能升级——这正是 OSR entry 的用武之地。

所有阈值都在 `runtime/Options.h`，测试可以把它们调小来强制升级（JSC 中对应 `--thresholdForJITAfterWarmUp` 等）。

## 教学工具
`CodeBlock::dumpProfile()` 打印每条带剖析信息的指令，例如：
```
h [LLInt] counter=15
  [4] get_by_val lhs=Array rhs=Int32 result=Int32
```

## 测试
`tests/test_profiling.cpp`：类型集合、算术溢出检测、值剖析、调用返回值剖析、计数器触发升级。
