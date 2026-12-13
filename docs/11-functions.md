# 第 11 步：函数、调用帧与闭包

## 目标

让 mini-jsc 支持函数声明/表达式、调用、递归、闭包，以及跨帧的异常展开。对应 JSC 中的：

| mini-jsc | JSC |
| --- | --- |
| `parser/ScopeAnalysis.cpp` | `Parser` 中的 captured variable 分析（`VariableEnvironment`） |
| `runtime/JSFunction.h` 的 `FunctionExecutable` | `runtime/FunctionExecutable.h` + `UnlinkedFunctionExecutable` |
| `JSLexicalEnvironment` | `runtime/JSLexicalEnvironment.h`（scope object） |
| `JSFunction` | `runtime/JSFunction.h`、`InternalFunction` / `NativeExecutable` |
| `op_call` / `op_ret` | `llint/LowLevelInterpreter64.asm` 中的 `doCall` / `doReturn` |

## 1. 哪些变量要放到堆上？

JSC 的核心优化：**只有被内层函数捕获的变量才放进作用域对象**，其余变量一律在寄存器（调用帧槽）里。

```js
function f(a) {
    var t = a * 2;                         // t 未被捕获 → 寄存器 loc0
    return function () { return a; };      // a 被捕获 → 作用域对象槽 0
}
```

`analyzeClosures` 在解析结束后做一遍后序遍历：

- `free(g)`：g 中引用、但 g 自己没声明的名字；
- 对 f 的每个内层函数 g：`free(g) ∩ declared(f)` 就是 f 中被捕获的变量 → `FunctionNode::captured`；
- 同时记录 `freeVars`、`hasInnerFunctions`，用于判断函数是否需要“作用域寄存器”。

## 2. 作用域链的编译期表示

每个 `UnlinkedCodeBlock` 带一个 `scopeChain`：`vector<map<名字, 槽位>>`，由内向外。
内层函数生成字节码时把外层的 `scopeChain` 当作 `outerScopes`。因此**变量的位置在编译期就完全确定**：

```
resolve(name):
  1. 本函数寄存器（参数 / 未捕获 var）       → Local
  2. 本函数作用域对象（若有）               → Closure(depth 0, slot)
  3. 函数表达式自己的名字                    → Callee（读调用帧的 callee 槽）
  4. 外层作用域链第 d 层                     → Closure(depth d, slot)
  5. 否则                                   → Global（全局对象属性）
```

字节码：

```
enter
get_scope        loc1                 ; loc1 = callee.[[Scope]]
create_lexical_environment loc1, loc1, 1   ; 本函数有被捕获变量才有这条
put_closure_var  loc1, 0, arg0        ; 被捕获的参数拷贝进作用域对象
...
resolve_scope    loc2, loc1, 2        ; 向外走 2 层（depth 0 直接用 loc1）
get_closure_var  loc2, loc2, 3
new_func         loc3, loc1, f0       ; 闭包 = 函数体 + 当前作用域
```

只有“有自己的作用域对象 / 体内创建函数 / 引用外层变量”的函数才分配 `<scope>` 寄存器，
普通叶子函数完全没有闭包开销。

## 3. 调用帧与 op_call

调用者在自己的临时寄存器里**连续**分配新帧（第 7 步已设计好）：

```
高地址   arg1         ← newFp + 7
         arg0         ← newFp + 6
         this         ← newFp + 5
         argumentCount← newFp + 4
         callee       ← newFp + 3
         codeBlock    ← newFp + 2
         returnPC     ← newFp + 1
低地址   callerFrame  ← newFp + 0
         被调用者的局部变量 ...（op_enter 分配）
```

`op_call` 的执行：

1. callee 不是函数 → `TypeError: x is not a function`；
2. 原生函数：直接以 `(this, args, argc)` 调用 C++ 函数；
3. JS 函数：首次调用时才生成字节码（`FunctionExecutable::codeBlock`，惰性编译）；
4. **arity fixup**：实参少于形参时，把整个帧下移 `missing` 个槽并补 `undefined`，
   这样被调用者总能按固定偏移访问形参（JSC 的 `arityFixup` 做的是同一件事）；
5. 写帧头（callerFrame/returnPC 编码成 int32，GC 扫描时不会误判为指针），
   然后**只切换 fp / cb / pc，继续同一个分派循环**——JS→JS 调用不消耗 C++ 栈。

`op_ret`：入口帧（`returnPC == -1`）直接返回给 C++；否则恢复调用者的 fp/cb/pc，
把结果写到调用指令的 dst，并跳过这条 `call` 指令。

## 4. 异常展开

`catch (JSException&)` 中逐帧查找：当前帧的处理器表覆盖 pc → 跳过去；否则弹出本帧，
用调用者的 `returnPC`（即 call 指令位置）继续查，直到入口帧再抛给 C++。
这与 JSC 的 `Interpreter::unwind` + `UnwindFunctor` 相同。

## 5. 从 C++ 调用 JS

`Interpreter::callFunction` / `VM::call` 在 `m_sp` 之下建一个入口帧再进入 `run()`，
原生函数也可借此回调 JS（第 14 步的 `Array.prototype.forEach` 等会用到）。

## 6. 与 JSC 的差异

- 普通函数调用的 `this` 由调用表达式决定（方法调用传对象，普通调用传 undefined），尚未实现非严格模式下的 `this → 全局对象` 替换；
- `arguments` 对象未实现；
- JSC 的作用域对象还有 `SymbolTable`、TDZ、`let/const` 的块级作用域等，这里只实现 `var` 的函数级作用域。

## 测试

`tests/test_functions.cpp`：基本调用与递归（fib）、参数补齐、计数器闭包、多层闭包深度、具名函数表达式自引用、
跨帧异常、栈溢出 RangeError、闭包在 GC 后存活、原生函数与 C++→JS 调用、未捕获变量仍在寄存器中。
