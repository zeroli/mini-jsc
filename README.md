# mini-jsc

一个用 C++17 编写的教学型 JavaScript 引擎，模仿 WebKit JavaScriptCore 的内部架构：
NaN-boxing 的 JSValue、Structure 隐藏类与转换、寄存器式字节码与 LLInt 解释器、
内联缓存与值剖析、分层编译（Baseline JIT / DFG / FTL，OSR entry / OSR exit）、
尺寸分级的 MarkedBlock 堆与分代（sticky mark bits）垃圾回收、写屏障与增量标记。

- 总体设计与实现计划：[docs/00-architecture.md](docs/00-architecture.md)
- 每一步的实现说明见 `docs/NN-*.md`，每一步对应一次提交和一个 `step-NN-*` tag。

## 构建

```powershell
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j
./build/mjsc_tests
```

## 运行 shell

```powershell
./build/mjsc_shell examples/fib.js --log-tier-up      # 观察 LLInt → Baseline → DFG → FTL
./build/mjsc_shell examples/osr_exit.js --log-tier-up # 投机失败触发 OSR exit
./build/mjsc_shell examples/gc.js --gc-stats          # 分代 GC：大量 Eden 回收
./build/mjsc_shell --dump-bytecode --dump-jit -e "function f(a){return a+1} for(var i=0;i<20000;i++) f(i)"
./build/mjsc_shell                                    # 交互式 REPL
```

选项：`--dump-bytecode`、`--dump-profile`、`--dump-jit`、`--log-tier-up`、`--gc-stats`、
`--no-jit`、`--no-dfg`、`--no-ftl`、`--no-generational`、`-e <代码>`。

## 学习路线（每一步一个 tag）

| 步骤 | 主题 | 文档 |
|------|------|------|
| 01 | 工程骨架与测试框架 | [docs/01-skeleton.md](docs/01-skeleton.md) |
| 02 | NaN-boxing JSValue | [docs/02-jsvalue.md](docs/02-jsvalue.md) |
| 03 | 词法分析 | [docs/03-lexer.md](docs/03-lexer.md) |
| 04 | 语法分析 / AST | [docs/04-parser.md](docs/04-parser.md) |
| 05 | MarkedBlock 堆与标记-清除 GC | [docs/05-heap.md](docs/05-heap.md) |
| 06 | Structure 隐藏类 | [docs/06-structure.md](docs/06-structure.md) |
| 07 | 寄存器式字节码 | [docs/07-bytecode.md](docs/07-bytecode.md) |
| 08 | LLInt 解释器 | [docs/08-llint.md](docs/08-llint.md) |
| 09 | 对象与数组 | [docs/09-objects.md](docs/09-objects.md) |
| 10 | 内联缓存 | [docs/10-inline-cache.md](docs/10-inline-cache.md) |
| 11 | 函数与闭包 | [docs/11-functions.md](docs/11-functions.md) |
| 12 | 构造与原型 | [docs/12-construct.md](docs/12-construct.md) |
| 13 | 异常 | [docs/13-errors.md](docs/13-errors.md) |
| 14 | 内建对象 | [docs/14-builtins.md](docs/14-builtins.md) |
| 15 | 值剖析与分层计数 | [docs/15-profiling.md](docs/15-profiling.md) |
| 16 | Baseline JIT + OSR entry | [docs/16-baseline-jit.md](docs/16-baseline-jit.md) |
| 17 | DFG 优化编译器 + OSR exit | [docs/17-dfg.md](docs/17-dfg.md) |
| 18 | FTL：SSA / GVN / LICM | [docs/18-ftl.md](docs/18-ftl.md) |
| 19 | 分代 GC：粘性标记位 + 写屏障 | [docs/19-generational-gc.md](docs/19-generational-gc.md) |
| 20 | 命令行 shell 与示例 | [docs/20-shell.md](docs/20-shell.md) |