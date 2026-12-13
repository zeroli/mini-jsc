# mini-jsc 总体架构设计与实现计划

mini-jsc 是一个用 C++17 编写的**教学型** JavaScript 引擎，按照 WebKit 的
JavaScriptCore（JSC）的内部结构来组织代码。目标不是性能或完整的 ECMAScript 兼容，
而是让每一个核心子系统都“麻雀虽小，五脏俱全”，便于对照 JSC 源码学习。

## 1. JSC 的整体流水线（以及 mini-jsc 的对应）

```
源码 ──► Lexer ──► Parser ──► AST
                               │
                               ▼
                     BytecodeGenerator (寄存器式字节码, UnlinkedCodeBlock)
                               │
                               ▼
     ┌──────────── CodeBlock (字节码 + Metadata/ValueProfile) ───────────┐
     │                                                                   │
     ▼                                                                   │
  LLInt 解释器 ──(执行计数器)──► Baseline JIT ──► DFG JIT ──► FTL JIT    │
     ▲                              ▲              │            │        │
     └───────────── OSR exit（去优化）─────────────┴────────────┘        │
                                                                         │
  运行时：JSValue(NaN-boxing) / JSCell / Structure / JSObject / Butterfly │
  内存：Heap / MarkedBlock / 分代(sticky mark bits) / 写屏障 / 增量标记   │
```

| JSC 组件 | mini-jsc 文件 | 说明 |
|---|---|---|
| `JSValue` (JSCJSValue.h) | `src/runtime/JSValue.h` | 64 位 NaN-boxing，编码方式与 JSC 一致 |
| `Lexer`/`Parser`/`Nodes` | `src/parser/` | 手写递归下降 |
| `BytecodeGenerator` | `src/bytecode/BytecodeGenerator.*` | AST→寄存器式字节码，作用域分析 |
| `CodeBlock`/`Metadata` | `src/bytecode/CodeBlock.*` | 指令流 + 常量池 + IC 元数据 + 值剖析 |
| LLInt | `src/interpreter/Interpreter.*` | switch 派发的解释器，非递归 JS→JS 调用 |
| Baseline JIT | `src/jit/BaselineJIT.*` | 模板编译：每条字节码 → 预解码的“机器码片段”(闭包) |
| DFG | `src/dfg/` | 基于剖析信息的推测优化，CFG+数据流 IR，OSR exit |
| FTL (B3) | `src/ftl/` | SSA 形式，更激进的优化（LICM、GVN、DCE） |
| `Heap`/`MarkedBlock` | `src/heap/` | 尺寸分级分配器，标记-清除，分代，写屏障 |
| `Structure` | `src/runtime/Structure.*` | 隐藏类 + 转换表 |
| `JSObject`/`Butterfly` | `src/runtime/JSObject.*` | 命名属性槽 + 索引存储 |

## 2. 关于“JIT”的说明

真实的 JSC 会生成 x86-64/ARM64 机器码。为保持可移植、可调试、易读，mini-jsc 的
各级 JIT 都生成**可执行的闭包序列**（“closure compilation”/直接线程化代码）：

- 编译期完成：操作数解码、常量折叠、寄存器地址计算、类型检查的选择；
- 运行期只执行这些预先特化好的小函数。

这保留了分层编译最重要的思想：**越高层的编译越慢，但产生的代码越快，
且依赖推测（speculation），推测失败时通过 OSR exit 回退到低层**。

## 3. 实现计划（每一步 = 一次提交 + 一个 tag + 一篇 docs）

| 步骤 | tag | 内容 |
|---|---|---|
| 01 | step-01-skeleton | 工程骨架、CMake、单元测试框架、本文档 |
| 02 | step-02-jsvalue | JSValue NaN-boxing 编码 |
| 03 | step-03-lexer | 词法分析器 |
| 04 | step-04-parser | 语法分析器与 AST |
| 05 | step-05-heap | Heap / MarkedBlock / JSCell / JSString / 标记-清除 GC |
| 06 | step-06-structure | Structure 隐藏类、JSObject、JSArray |
| 07 | step-07-bytecode | 寄存器式字节码、BytecodeGenerator、反汇编 |
| 08 | step-08-llint | LLInt 解释器 |
| 09 | step-09-objects | 语言层面的对象/数组/属性访问 |
| 10 | step-10-inline-cache | get_by_id/put_by_id 内联缓存（Metadata） |
| 11 | step-11-functions | 函数、闭包、作用域分析、JSLexicalEnvironment、调用帧 |
| 12 | step-12-prototype | this / new / 原型链 / 方法调用 |
| 13 | step-13-exceptions | throw / try / catch / finally、异常展开 |
| 14 | step-14-builtins | 内置库、GC 安全点与根集合 |
| 15 | step-15-profiling | ValueProfile、ArithProfile、执行计数器、分层策略 |
| 16 | step-16-baseline-jit | Baseline JIT 与 LLInt→Baseline 的 OSR entry |
| 17 | step-17-dfg | DFG：IR、推测类型、优化、OSR exit |
| 18 | step-18-ftl | FTL：SSA、LICM、GVN、DCE |
| 19 | step-19-generational-gc | 分代 GC（sticky mark bits）、写屏障、增量标记 |
| 20 | step-20-shell | 命令行 shell、--dump-bytecode/--dump-dfg、示例 |

## 4. 支持的语言子集

数字、字符串、布尔、null、undefined、对象/数组字面量、`var/let/const`（为简化均按
函数作用域处理）、函数声明/表达式、闭包、`this`、`new`、原型、`if/while/do/for`、
`break/continue`、`return`、`throw/try/catch/finally`、三目、逻辑与或、`typeof`、
复合赋值、`++/--`。不支持：箭头函数、类、生成器、正则、模块等。
