# 06 Structure 隐藏类、JSObject、Butterfly、JSArray

对应 JSC 的 `runtime/Structure.h`、`runtime/JSObject.h`、`runtime/Butterfly.h`、
`runtime/JSArray.h`、`runtime/Identifier.h`、`runtime/StructureCache.h`。

## Identifier

属性名在 VM 的 `IdentifierTable` 中驻留，相同名字共享一个 `std::string`，
比较只比指针（JSC 的 `UniquedStringImpl`/`AtomString`）。

## Structure（隐藏类）

[`Structure`](../src/runtime/Structure.h) 本身也是 GC cell，记录：

- 属性表：名字 → 偏移（`PropertyOffset`）+ 特性（如 `DontEnum`）
- 原型（JSC 把原型放在 Structure 里，所以**改原型也会改 Structure**）
- 对象类型、`IndexingType`（是否有索引元素）
- 转换表 `(属性名, 特性) → Structure`

添加属性走 **transition**：命中转换表直接复用，否则克隆出新 Structure 并登记。
于是“以相同顺序添加相同属性”的对象共享同一个 Structure——这是内联缓存的基础。

**字典模式**：删除属性或属性数超过 64 时，对象拿到一个独占的 Structure 并原地修改。
内联缓存不会缓存字典 Structure（JSC 的 `UncacheableDictionary`）。

`VM::emptyStructureForPrototype(proto)` 缓存每个原型对应的初始 Structure，
保证 `new F()` 创建的对象从同一个起点开始转换。

简化：JSC 的转换表是弱引用、属性表是惰性物化的；这里都是强引用并直接复制。

## JSObject 布局

```
JSObject (64B) = JSCell头(16) | Structure* | Butterfly* | inline槽[4]
```

偏移 `< 4` 的属性直接存在对象内（一次加载），其余在 butterfly 中。

## Butterfly

```
[... prop1 prop0 | IndexingHeader | elem0 elem1 ...]
                                   ^ Butterfly*
```

一个指针同时服务于 out-of-line 命名属性（左翼）和索引元素（右翼）。
`IndexingHeader` 记录 `publicLength`（数组 length）、`vectorLength`（容量）。
butterfly 用 malloc 分配，属于对象，在对象的 `destroy` 中释放（JSC 中它在 GC 的辅助空间里）。

## 索引属性与 JSArray

任何对象第一次写索引属性时经历 `NonArray → Contiguous` 的索引类型转换。
`JSArray` 的 `length` 就是 `publicLength`；写越界下标自动扩容（容量按 2 倍增长），
中间的槽为 empty（空洞）。字符串形式的规范下标（`"5"`）也走索引存储。

## 写屏障钩子

所有把引用写入堆对象的地方（`putDirect`、`putIndex`、`setStructure`、转换表）都调用
`heap.writeBarrier(owner, value)`。当前是空操作，第 19 步实现分代 GC 时填充。
