# 第 10 步：内联缓存（Inline Cache）

对应 JSC 源码：`llint/LLIntSlowPaths.cpp`（`setupGetByIdPrototypeCache`、`LLINT_SLOW_PATH_DECL(slow_path_put_by_id)`）、
`bytecode/GetByIdMetadata.h`、`bytecode/PutByIdStatus.cpp`、`bytecode/StructureStubInfo.h`。

## 1. 为什么需要 IC

`o.x` 的通用查找：取 Structure → 在属性表中按名字查偏移 → 找不到再沿原型链……
可是同一条 `get_by_id` 指令实际看到的对象几乎总是同一种“形状”。于是：

```
第一次：慢路径查找，把 (Structure*, offset) 记到这条指令的 Metadata 里
之后：  if (o->structure() == md.structure) return o->slot[md.offset];   // 一次比较 + 一次加载
```

JSC 的 LLInt 把这些缓存放在每条指令的 Metadata 中；Baseline JIT 更进一步，把缓存直接
“打补丁”进机器码（这正是 *inline* cache 名字的由来）。

## 2. 三种缓存模式（`src/bytecode/InlineCache.*`）

| 模式 | 适用 | 命中条件 | 动作 |
|---|---|---|---|
| Self | get/put 自身已有属性 | `o.structure == S` | 读/写 `o.slot[offset]` |
| Proto | get 直接原型上的属性 | `o.structure == S && holder.structure == H` | 读 `holder.slot[offset]` |
| Transition | put 添加新属性 | `o.structure == S` | `o.structure = S'`；写 `o.slot[offset]` |

**Proto 模式为什么只需两次检查**：Structure 包含原型，所以 `o.structure == S` 同时保证了
① 对象自身仍然没有这个属性、② 原型对象仍是 holder；`holder.structure == H` 保证属性仍在原槽位。
JSC 对更深的原型链使用 “Structure chain” 或 watchpoint（属性条件）做同样的保证。

**Transition 模式只缓存不需扩容的转换**：`S` 与 `S'` 的 out-of-line 容量相同，新槽位已经存在。

## 3. 不缓存的情况

- 字典模式对象（Structure 会被原地修改，指针相等不再意味着布局相同）；
- 数组的 `length`（不在 Structure 里）、下标形式的名字；
- 原始值（字符串的 `length` 等）。

## 4. 单态与多态

本实现是**单态**（monomorphic）缓存：新形状会覆盖旧缓存。JSC 的 Baseline/DFG 还支持
**多态**（polymorphic）缓存，用一串 Structure 比较生成桩代码（`PolymorphicAccess`）。
`test_inline_cache.cpp` 中两种形状交替的用例验证了缓存失效时结果仍然正确。

## 5. IC 也是剖析信息

第 17 步的 DFG 读取这些 Metadata：如果某条 `get_by_id` 一直是 Self 模式，就把它编译成
`CheckStructure(S) + GetByOffset(offset)`，检查失败时 OSR exit 回到 Baseline。

## 6. GC

Metadata 中的 Structure/holder 指针由 `CodeBlock::visitChildren` 标记。JSC 中它们是**弱引用**：
若 Structure 死亡，GC 会清空对应缓存（`CodeBlock::finalizeUnconditionally`）。这里简化为强引用。

## 7. 测试

`tests/test_inline_cache.cpp`：循环中命中计数（`vm.icStats`）、put 转换缓存使对象共享 Structure、
多态站点结果正确、原型缓存命中以及原型修改/自身遮蔽后的正确性、字典对象不缓存、GC 压力下正确。
