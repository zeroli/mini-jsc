# 第 09 步：语言层面的对象、数组与属性访问

对应 JSC 源码：`runtime/JSObject.cpp`（`getPropertySlot`/`put`）、`runtime/CommonSlowPaths.cpp`、
`llint/LLIntSlowPaths.cpp`（`slow_path_get_by_id`/`slow_path_put_by_val` 等）、
`runtime/ProgramExecutable.cpp`（`initializeGlobalProperties`）。

第 06 步实现了对象模型（Structure + Butterfly），本步把它接到字节码与解释器上。

## 1. 指令

| 指令 | 语义 |
|---|---|
| `new_object dst` | 创建空对象（第 14 步之前原型为 null） |
| `new_array dst, first, n` | 用连续寄存器 `first..first+n-1` 中的值创建数组 |
| `get_by_id dst, base, id, md` | `dst = base.name` |
| `put_by_id base, id, value, md` | `base.name = value` |
| `get_by_val dst, base, key, md` | `dst = base[key]` |
| `put_by_val base, key, value, md` | `base[key] = value` |
| `del_by_id dst, base, id` / `del_by_val dst, base, key` | `delete` 运算符 |

`new_array` 的元素寄存器与调用参数一样由生成器连续分配，元素表达式直接求值进去。
本步还在词法/语法分析器中加入了 `delete` 关键字。

## 2. 慢路径（runtime/Operations.cpp）

本步所有属性访问都走“慢路径”函数 `getById / putById / getByVal / putByVal / deleteById / deleteByVal`：

- `base` 为 `undefined`/`null` → `TypeError: Cannot read property 'x' of undefined`；
- 对象：沿 Structure 查找偏移，找不到沿原型链（`JSObject::get`）；
- 数组 `length` 来自 butterfly 的 `publicLength`；写 `length` 会截断/扩展，非法值抛 `RangeError`；
- 字符串：`length` 与 `s[i]`（第 14 步再加入 `String.prototype` 方法）；
- 给数字等原始值写属性：非严格模式静默忽略；
- `get_by_val` 的**快速路径**：对象 + 非负 int32 键直接访问 butterfly 的索引存储，不必把键转成字符串；
  其他键经 `ToPropertyKey` 转换为驻留的 `Identifier`（`o[1]` 与 `o['1']` 等价）。

第 10 步会在 `get_by_id`/`put_by_id` 前加上**内联缓存**：记住上次见到的 Structure 与偏移，
命中时一次比较 + 一次加载即可，不再调用这些慢路径。

## 3. 隐藏类共享

```js
var p = {x: 1, y: 2};
var q = {x: 3, y: 4};   // 与 p 共享同一个 Structure
var r = {y: 1, x: 2};   // 属性添加顺序不同 → 不同的 Structure
```

对象字面量编译成 `new_object` + 一串 `put_by_id`，与 JSC 一样沿 Structure 转换链前进，
相同“形状”的对象最终落在同一个 Structure 上——这是内联缓存能命中的前提。

## 4. 全局声明实例化

`var u; u.x;` 中的 `u` 没有初始化器，不会生成 `put_global`。为此 `VM::evaluate` 在执行前
把程序顶层的 `var`/函数名声明到全局对象上（值为 `undefined`，已存在则保留原值），
对应 JSC 的 `ProgramExecutable::initializeGlobalProperties`。

## 5. 测试

`tests/test_objects_lang.cpp`：对象字面量与命名属性（含复合赋值、`++`）、计算属性键、数组（长度、空洞、
嵌套、截断、非法长度）、字符串下标、`delete`、对 null/undefined 访问的 TypeError（可被 catch）、
同形状对象共享 Structure，以及高频 GC 下创建 300 个对象后数据仍然正确。
