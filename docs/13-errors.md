# 第 13 步：Error 对象与 ToPrimitive

## 目标

把第 8 步以来用字符串 `"TypeError: ..."` 冒充的异常值换成真正的 Error 对象，
并实现 `Error / TypeError / RangeError / ReferenceError / SyntaxError / EvalError / URIError` 构造函数。

| mini-jsc | JSC |
| --- | --- |
| `runtime/ErrorConstructors.cpp` | `ErrorConstructor`、`NativeErrorConstructor`、`ErrorPrototype`、`ErrorInstance` |
| `createError(vm, kind, msg)` | `createTypeError` / `createRangeError` ...（`runtime/Error.h`） |
| `toPrimitive` | `JSObject::toPrimitive` / `ordinaryToPrimitive` |

## 1. 原型结构

```
Error.prototype      { name:"Error", message:"", toString, constructor }  ── [[Prototype]] → Object.prototype
TypeError.prototype  { name:"TypeError", message:"", constructor }       ── [[Prototype]] → Error.prototype
```

`e.toString()` 由 `Error.prototype.toString` 实现：`name` 与 `message` 都非空时为 `"name: message"`。
所以 `"throw " + toString(exception)` 这类测试输出保持不变，但异常值已经是对象：

```js
try { null.x } catch (e) { e instanceof TypeError }   // true
```

## 2. 原生构造函数

原生函数签名是 `(vm, this, args, argc)`，不知道 callee 是谁。七种错误各用一个模板实例
`errorConstructor<K>` 区分。`new TypeError(m)` 时 `op_construct` 已经按 `TypeError.prototype` 建好了 `this`，
构造函数只需写入 `message`；不带 `new` 调用时自己创建对象——两种方式结果相同。

## 3. 行号

异常第一次在解释器的 `catch` 中被处理时，若值是 Error 实例且还没有 `line`，就用
`CodeBlock::lineForPC(pc)`（查第 7 步记录的 lineTable）写入 `line` 属性。
JSC 则在创建 Error 时抓取整个调用栈，生成 `stack` 字符串、`line`、`column`、`sourceURL`。

## 4. ToPrimitive

对象参与 `+`、`==`、数值运算或转字符串时，按规范调用用户方法：

| 场景 | hint | 调用顺序 |
| --- | --- | --- |
| `toNumber`、`+`、`==` | number/default | `valueOf` → `toString` |
| `toString` | string | `toString` → `valueOf` |

方法都不存在（例如原型为 null 的对象）时退回内置的默认字符串（数组 join、`[object Object]`）。
这里第一次出现了 **C++ 运行时 → JS 代码** 的回调（`vm.call`），可能抛出异常，可能触发 GC——
这正是 JIT 中“任何慢路径调用都可能有副作用”的根源，第 17 步 DFG 会把这类节点标记为 clobber 一切。

## 测试

`tests/test_errors.cpp`：构造函数与 toString、引擎内部错误类型、通过原型链自定义错误、
行号记录、valueOf/toString 参与运算、C++ 侧 createError。
