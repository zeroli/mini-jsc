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
