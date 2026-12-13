# 第 08 步：LLInt 解释器

对应 JSC 源码：`llint/LowLevelInterpreter.asm`、`llint/LowLevelInterpreter64.asm`、`llint/LLIntSlowPaths.cpp`、
`interpreter/Interpreter.cpp`、`bytecode/CodeBlock.h`、`runtime/CommonSlowPaths.cpp`、`runtime/Operations.h`。

## 1. LLInt 在 JSC 分层中的位置

```
源码 → Parser → BytecodeGenerator → UnlinkedCodeBlock
                                         │  链接（CodeBlock）
                                         ▼
                 LLInt（解释执行，收集剖析信息）  ← 本步
                    │ 热了
                    ▼
                 Baseline JIT → DFG → FTL         ← 第 16~18 步
```

所有代码都从 LLInt 开始执行。真正的 LLInt 用 JSC 自己的可移植汇编 offlineasm 编写，
mini-jsc 用 C++ 的 `switch` 分派循环模拟它（`src/interpreter/Interpreter.cpp`）。

## 2. CodeBlock：链接

`UnlinkedCodeBlock` 与 VM 无关；`CodeBlock::create` 把它链接到具体的 VM：

| 未链接 | 链接后 |
|---|---|
| `ConstantValue{String,"abc"}` | `JSString*` cell |
| `identifiers` 里的 `std::string` | 驻留的 `Identifier` |
| `numMetadata` | `std::vector<Metadata>`（第 10、15 步放 IC 与剖析数据） |

CodeBlock 是 GC cell，被调用帧的 `codeBlock` 槽引用；它的 `visitChildren` 标记常量。

## 3. 寄存器文件与调用帧

解释器拥有一块 1M 槽（8MB）的 `JSValue` 数组，调用帧从高地址向低地址增长：

```
end() ─►┌───────────────┐
        │ this / 参数    │  fp[5], fp[6]...
        │ 帧头 5 槽      │  fp[0..4]
  fp ─► ├───────────────┤
        │ loc0, loc1 ... │  fp[-1], fp[-2]...
  sp ─► └───────────────┘
```

- 操作数 `r` 直接映射到 `fp[r]`，常量寄存器（≥ 0x40000000）映射到 `codeBlock->constant(r)`；
- 帧头里的 `callerFrame`/`returnPC`/`argumentCount` 都以 **int32** 编码存放，
  这样 GC 把寄存器文件 `[sp, end)` 整体当作根扫描时不会把它们误认为指针；
- `op_enter` 把所有局部与临时寄存器初始化为 `undefined`——既符合语义，也保证 GC 只看到合法值；
- `returnPC == -1` 标记**入口帧**：`ret`/`end` 在入口帧上直接返回到 C++。第 11 步的 JS→JS 调用
  不再递归 C++ 栈，只切换 `fp`/`pc`。

## 4. 快速路径与慢路径

每条指令先尝试内联的快速路径，失败再调用 `runtime/Operations.cpp` 里的慢路径，例如 `op_add`：

```cpp
if (a.isInt32() && b.isInt32() && !__builtin_add_overflow(...)) → int32
else if (a.isNumber() && b.isNumber())                           → double
else                                                             → jsAdd(vm, a, b)  // 字符串拼接等
```

细节：

- `mul` 的 int32 结果为 0 时改走 double 路径，因为 `-1 * 0` 应是 `-0`；
- `negate` 对 0 与 `INT32_MIN` 也走 double 路径；
- 比较运算：两个字符串按字典序比较，否则都转数字（NaN 参与时结果都为 false）；
- `===` 比较字符串**内容**，不是 cell 指针。

这正是 JSC LLInt 的结构：`LowLevelInterpreter64.asm` 里的快速路径失败时调用 `slowPathFor...`。
第 15 步会在这些位置记录 ArithProfile（是否出现过溢出、double 等），供 DFG 推测类型。

## 5. 异常

- 异常值存放在 `vm.exception` 中（是 GC 根），C++ 的 `JSException{}` 只用作控制流“信号”；
- 解释器循环外层的 `catch` 用当前 `pc` 查找异常处理表，跳到处理器后恢复 `sp`；
- `op_catch_` 取出 `vm.exception` 并清空；没有处理器时把 `JSException` 继续抛给 `VM::evaluate` 的调用者；
- 第 13 步之前，运行时错误是 `"ReferenceError: x is not defined"` 这样的字符串值。

## 6. 本步支持与暂未支持的指令

| 已实现 | 留待后续 |
|---|---|
| 算术、位运算、比较、`typeof`、`inc/dec`、跳转、`loop_hint`、`ret/end`、全局变量、`throw/catch` | 对象与属性访问（第 09 步）、调用与闭包（第 11 步）、`instanceof/in`（第 12 步） |

未实现的指令会抛出 `InternalError: opcode not implemented yet: ...`。

## 7. 测试

`tests/test_interpreter.cpp`：算术（含 int32 溢出、-0）、位运算、字符串与类型转换、相等性、
循环/条件/逻辑运算、跨多次 `evaluate` 保留的全局变量、ReferenceError、try/catch/finally（含 break 穿过 finally）、
语法错误、以及在 `gcStressInterval = 3` 的高频 GC 下执行仍然正确、执行后寄存器文件被弹空。
