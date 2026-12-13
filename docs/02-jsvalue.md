# 02 JSValue：NaN-boxing

JSC 在 64 位平台上把所有 JS 值塞进一个 `uint64_t`（`EncodedJSValue`）。
mini-jsc 的 [`JSValue`](../src/runtime/JSValue.h) 采用**与 JSC 完全相同**的位布局：

| 高 16 位 | 含义 |
|---|---|
| `0000` | 指针（`JSCell*`）或特殊常量（低位很小，不可能是合法指针） |
| `0002`..`FFFC` | double：原始 IEEE754 位 + `2^49`（`DoubleEncodeOffset`） |
| `FFFE` | int32：`NumberTag | (uint32)value` |

为什么 double 要加 `2^49`？所有 NaN 都会被规范化，合法 double 的位模式加上偏移后
高 16 位落在 `0002..FFFC`，于是 `0000` 留给指针、`FFFE` 留给 int32，互不重叠。

特殊常量：`null=0x02`，`false=0x06`，`true=0x07`，`undefined=0x0a`，`empty=0`
（empty 用作“空洞/未初始化”的哨兵，JS 代码永远看不到）。

常用判断都是位运算：

- `isInt32`：`(bits & NumberTag) == NumberTag`
- `isNumber`：`bits & NumberTag` 非 0
- `isCell`：`(bits & (NumberTag|OtherTag)) == 0`

`JSValue::number(double)` 会把可无损表示的整数（非 -0）编码为 int32，这正是 JSC
“int32 快路径”的来源；`pureDouble` 强制 double 编码，后续 DFG 的推测类型会用到。

`numberToString` 实现了 JS 的数字转字符串：整数直接输出，其余使用“最短可往返”的有效位数。
