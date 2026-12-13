# 04 语法分析器与 AST

对应 JSC 的 `parser/Parser.cpp`、`parser/Nodes.h`。

## AST

[`Nodes.h`](../src/parser/Nodes.h) 中每个节点都有一个 `NodeKind`，代码生成器用 `switch` 分派。
JSC 用虚函数 `emitBytecode()` 把代码生成分散到每个节点类中；mini-jsc 选择集中在
`BytecodeGenerator` 里写，便于一次性阅读。

`FunctionNode` 表示一个函数（顶层程序也是一个 `isProgram=true` 的函数），解析时顺便收集：

- `vars`：函数作用域内声明的所有变量（**变量提升**）；
- `functions`：函数声明，进入函数时需要先初始化（**函数提升**）。

这对应 JSC 中 `ParserFunctionInfo`/`VariableEnvironment` 的作用：代码生成前就知道
有多少局部变量，可以一次性分配好寄存器。

## 语法分析

- 语句：递归下降。
- 表达式：赋值（右结合）→ 三目 → **优先级爬升**处理全部二元运算符（左结合）
  → 一元 → 后缀 `++/--` → 成员访问/调用 → 基本表达式。
- `new F(args)`：callee 部分只解析成员访问，避免把 `(args)` 当作普通调用。
- **ASI**：`consumeSemicolon` 在遇到 `}`、文件尾或换行时视为已有分号；`return` 后面
  紧跟换行时不解析返回值；后缀 `++` 前有换行时不结合。
- 错误统一抛出 `SyntaxError`。

`dumpAST` 把 AST 打印为 S 表达式，单元测试通过比较字符串来验证结构。
