# 03 词法分析器

对应 JSC 的 `Source/JavaScriptCore/parser/Lexer.cpp`。

- [`Lexer`](../src/parser/Lexer.h) 逐字符扫描，产生 `Token{type, text, number, line, newlineBefore}`。
- 数字：十进制/小数/指数用 `strtod`，`0x` 前缀用十六进制。
- 字符串：支持 `'` 和 `"`，以及 `\n \t \r \0 \\ \'` 等转义。
- 标识符先扫描，再查关键字表区分关键字。
- 运算符用**最长匹配**：表中长的运算符（`>>>`、`===`）排在前面。
- `newlineBefore` 记录 token 前是否出现换行，供语法分析器实现**自动分号插入（ASI）**，
  例如 `return\nx` 中 `return` 后面不再接表达式。
- 错误抛出 `SyntaxError`。

JSC 真正的 Lexer 是模板化的（同时支持 Latin-1 与 UTF-16），并且可以按需“惰性”地
被 Parser 驱动；mini-jsc 只处理 ASCII，一次性切分成 token 数组以简化回溯。
