# 第 12 步：构造函数、原型与 instanceof / in

## 目标

支持 `new F(...)`、`F.prototype` / `constructor`、`instanceof`、`in`，以及方法调用时的 `this`。

## 1. 函数的 prototype 属性

每个普通 JS 函数创建时（`op_new_func` → `JSFunction::create`）就带上：

```
F.prototype = { constructor: F }     // 两个属性都是 DontEnum
```

JSC 中这个对象是**惰性**创建的（第一次读 `prototype` 时由 `JSFunction::getOwnPropertySlot` 物化），
以免每个闭包都多分配一个对象。mini-jsc 为了简单直接创建。

## 2. op_construct

`op_construct` 与 `op_call` 共用同一段代码，区别只有两处：

1. 进入被调用者之前：`this = createThisForConstruct(callee)`——
   读 `callee.prototype`，是对象就用它作为新对象的原型，否则用 `Object.prototype`；
   原型相同的对象共享同一个初始 `Structure`（`vm.emptyStructureForPrototype`，对应 JSC 的 `StructureCache` /
   `ObjectAllocationProfile`），所以 `new P()` 出来的对象都走同一条 Structure 转换链，内联缓存可以命中；
2. 返回时（`op_ret`）：如果调用者的指令是 `construct` 且返回值不是对象，结果改为帧里的 `this`。

原生函数作构造函数时同样先创建 `this`；原生函数返回对象则替换它（第 13/14 步的 `Error`、`Array` 用到）。

## 3. instanceof

`OrdinaryHasInstance`：右侧必须可调用，取 `F.prototype`，沿左侧对象的原型链逐个比较。

```js
function A() {} function B() {}
B.prototype = new A();
new B() instanceof A   // true：b → B.prototype(一个 A 实例) → A.prototype
```

JSC 的 `op_instanceof` 还会先查 `Symbol.hasInstance`，并有专门的 `InstanceOfInlineCache`。

## 4. in

`key in obj`：右侧不是对象抛 TypeError；数组下标查 butterfly，其余沿原型链查 Structure。

## 5. 方法调用的 this

字节码生成器在 `o.m(...)` / `o[k](...)` 时把 `o` 直接求值到新帧的 this 槽，再从它取方法；
普通调用 `f()` 的 this 是 `undefined`。

## 6. 新增 VM 字段

`vm.objectPrototype`：`Object.prototype`，第 14 步创建内建对象前为 `null`。
`constructEmptyObject(vm)` 统一用来创建 `{}`，以后只需改一处即可让所有对象继承 `Object.prototype`。

## 测试

`tests/test_construct.cpp`：构造与原型方法、构造函数返回值规则、非构造函数报错、
通过原型链“继承”的 instanceof、in 运算符（对象/原型/数组）、方法调用与脱离对象调用时的 this。
