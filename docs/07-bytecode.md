# 第 07 步：字节码与 BytecodeGenerator

对应 JSC 源码：`bytecode/Opcodes.h`、`bytecode/BytecodeList.rb`、`bytecode/UnlinkedCodeBlock.h`、`bytecompiler/BytecodeGenerator.cpp`。

## 1. 为什么是寄存器式字节码

JSC 的 LLInt、Baseline JIT、DFG 都以字节码为输入。JSC 选择**寄存器式**（而非 V8 早期/CPython 的栈式）字节码：

- 每条指令显式写出源/目的寄存器，如 `add loc0, arg0, arg1`；
- 寄存器就是调用帧（CallFrame）里的槽位，局部变量直接驻留在寄存器中；
- 指令数少，便于后续 JIT 一一翻译、便于 DFG 解析成 SSA 前的 IR。

## 2. 指令编码

`Opcodes.h` 用 X-macro `FOR_EACH_OPCODE(V)` 定义所有指令及其操作数格式（类似 JSC 的 `BytecodeList.rb` 生成的代码）。
指令流是 `std::vector<int32_t>`：操作码 + 若干操作数。操作数格式字母：

| 字母 | 含义 |
|---|---|
| `r` | 虚拟寄存器（VirtualRegister） |
| `j` | 相对跳转偏移（相对于本条指令起点） |
| `i` | 标识符表下标 |
| `f` | 函数表下标（内层 FunctionNode） |
| `n` | 立即数 |
| `m` | Metadata 下标（第 10/15 步的内联缓存、值剖析存放在这里） |

## 3. VirtualRegister：与 JSC 一致的编号

```
     高地址
  argN      = 6+N
  ...
  arg0/this = 5
  argumentCount = 4   ┐
  callee        = 3   │ 调用帧头（CallFrameHeader，5 个槽）
  codeBlock     = 2   │
  returnPC      = 1   │
  callerFrame   = 0   ┘ ← fp
  loc0 = -1
  loc1 = -2           局部变量 + 临时寄存器（向低地址增长）
  ...
     低地址
  常量：编号 ≥ 0x40000000，即 k0、k1 …
```

反汇编中：`argN` 指第 N 个形参（arg0 之前的 5 号是 this），`locN` 是局部，`kN(值)` 是常量。

## 4. 零拷贝调用

`o.g(1, 2)` 生成：

```
mov loc4, arg0                      ; this 直接算进新帧
get_by_id loc1, loc4, id0(g), md0   ; callee
mov loc3, k0(1)                     ; 参数 0
mov loc2, k1(2)                     ; 参数 1
call loc0, loc1, 3, loc9, md1       ; argc 含 this；新帧基址为 loc9
```

生成器在当前帧**最底部**连续分配 `5 + argc` 个临时寄存器作为被调用者的帧，被调用者的 fp 就是其中地址最低的那个。参数直接求值到被调用者帧里，调用时不需要拷贝——这正是 JSC `BytecodeGenerator::emitCall` 的做法。

## 5. 寄存器分配策略

- 参数：正编号；函数内 `var`：`loc0..loc(numVars-1)`；其余为临时寄存器，用 `TempScope`（RAII）像栈一样分配/回收，帧大小 `numCalleeLocals` 取历史最大值。
- `emitExpr(node, dst)`：调用者可以指定目的寄存器，避免多余的 `mov`。例如 `var c = a + b` 直接生成 `add loc0, arg0, arg1`。
- 变量寄存器可以直接作为操作数使用；但若右侧表达式可能改写该变量（如 `a + (a = 1)`），先拷贝到临时寄存器（`mayHaveSideEffects`）。
- 程序顶层的 `var`/函数声明成为**全局对象属性**（`get_global`/`put_global`）；程序有一个“完成值”寄存器 loc0，表达式语句的值写入它，最后 `end loc0`。
- `typeof x` 对全局变量使用 `try_get_global`，未声明时得到 undefined 而不是抛 ReferenceError。

## 6. 控制流

- `if`、`?:`、`&&`/`||` 通过 `jtrue`/`jfalse`/`jmp` 实现；标签（Label）先记录引用，`bind` 时回填。
- 循环头部发射 `loop_hint`：第 15/16 步在这里累加执行计数，触发 Baseline JIT 编译和 OSR 进入。

## 7. try / catch / finally

异常处理表 `handlers` 的每一项是 `[start, end) → target`。布局：

```
  try 块                      ← catch 区域、finally 区域
  [finally 内联]  jmp after
catch:
  catch_ e; 绑定 e
  catch 块                    ← finally 区域
  [finally 内联]  jmp after
finallyHandler:
  catch_ t; finally 块; throw_ t
after:
```

- finally 在每一个正常出口**内联**一份（JSC 也是这样做的）。
- `break`/`continue`/`return` 跳出 try 时，先**暂停**被跳出的受保护区域（把区间切开），再由内向外内联 finally，最后跳转——这样内联的 finally 代码出错时不会被错误地交给自己的处理器。
- 区域弹出时追加处理器项：内层在前，解释器查找时取第一个匹配项。

## 8. 测试

`tests/test_bytecode.cpp` 通过反汇编文本与结构断言检查：全局与完成值、参数/局部编号、循环 `loop_hint` 与回边、调用帧布局、异常处理表区间、`&&`/`?:` 跳转、函数提升、非法 `break` 报错、行号表。

## 9. 与 JSC 的差异

- JSC 的指令有窄/宽（8/16/32 位）编码，这里统一为 32 位；
- JSC 的 Metadata 按操作码分表存放，这里只分配统一的下标，第 08 步由 CodeBlock 链接；
- `instanceof`/`in` 运算符的指令已定义，词法/语法支持在第 12 步加入；
- 闭包变量（`resolve_scope`/`get_closure_var`）的分析在第 11 步完成。
