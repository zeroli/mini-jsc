# 第 16 步：Baseline JIT

## JSC 里的 Baseline JIT
JSC 的第二层是 **Baseline JIT**（`jit/JIT.cpp`、`JITOpcodes.cpp`、`JITArithmetic.cpp` ...）。它是一个“模板 JIT”：
- 对每条字节码按固定模板生成一段机器码，**不做跨指令优化、不做类型推测**；
- 省掉了 LLInt 的取指、解码、分派开销，常量与跳转目标在编译期就确定；
- 仍然收集 ValueProfile 等剖析信息，为 DFG 做准备；
- 与 LLInt 使用**完全相同的调用帧布局**，因此可以在循环头 OSR entry。

## 本项目的实现（`src/jit/`）
为了可移植和便于单步调试，本项目不生成 x86 机器码，而是生成“预解码指令数组”：

```
BaselineInstruction {
    handler        // 处理函数指针 ≈ 这条字节码对应的机器码模板
    op[]           // 已解码的操作数
    k[]            // 常量操作数直接指向 CodeBlock 常量表（编译期解析）
    target         // 跳转目标已链接成指令下标
}
执行：  i = code[i].handler(ctx, code[i], i)   // 没有 switch，没有格式解析
```

编译分两遍，与 JSC 同名：
1. **main pass**：线性扫描字节码，每条翻译成一个 BaselineInstruction；
2. **link pass**：把相对字节码偏移的跳转改写成指令下标。

| 文件 | 作用 |
|---|---|
| `jit/JITCode.h` | 各层编译产物的公共基类：`execute(vm, fp, bytecodeOffset)`、`canEnterAt`、`dump` |
| `jit/JIT.cpp` | Baseline 编译器与执行器 |
| `runtime/CommonSlowPaths.h` | 各层共享的运算语义（int32 快速路径 + 慢路径），保证 LLInt/Baseline/DFG 行为一致 |

## 层与层之间如何切换
- **升级**：`Interpreter::checkTierUp` 在 `op_enter` / `op_loop_hint` 处计数，达到 `baselineThreshold` 就调用 `compileBaseline`。
  - 在 `op_enter` 触发：直接用 Baseline 从头执行本帧；
  - 在 `op_loop_hint` 触发：**OSR entry**，Baseline 从这条 loop_hint 对应的指令继续执行，帧里的局部变量原样沿用。
- **调用**：LLInt 发现被调函数已有 JIT 代码时，通过 `Interpreter::callFromJIT` 建帧并执行；
  JIT 代码调用任何函数也走 `callFromJIT`。被调帧被标记为“入口帧”（returnPC = -1），返回时回到 C++。
  这会递归 C++ 栈（真实 JSC 的 JIT 代码也直接使用机器栈），所以有 `kMaxNativeCallDepth` 限制并把线程栈调大到 256MB，
  超出时抛 `RangeError`，对应 JSC 的 `softStackLimit` 检查。
- **异常**：JIT 代码在本帧里查异常处理表；找不到就让 C++ 异常飞出 `execute`，表示“本帧已死”。
  如果本帧是从 LLInt OSR entry 进来的，LLInt 用 `frameIsDead` 标记跳过本帧，从调用者继续展开。

## 测试
`tests/JITCorpus.h` 是一组覆盖算术、闭包、递归、对象、异常、内建回调、类型变化的程序，
`tests/test_baseline_jit.cpp` 把它们分别在“只用 LLInt”和“强制 Baseline（阈值 0）”下运行，结果必须逐一相同（差分测试）；
另外测试了升级日志、循环 OSR entry、栈溢出与 GC 压力。后续 DFG/FTL 复用同一份语料。
