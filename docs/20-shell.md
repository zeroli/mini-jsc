# 第 20 步：命令行 shell 与示例程序

## 目标

提供一个类似 JSC 自带 `jsc` 工具的命令行程序 `mjsc_shell`（源码在 `shell/main.cpp`），用于运行脚本、交互式求值，并“打开引擎的盖子”观察内部状态。

## 功能

| 选项 | 作用 | 对应 JSC |
|------|------|----------|
| `file.js ...` / `-e code` | 执行文件或代码片段；`-e` 会打印完成值 | `jsc file.js` / `jsc -e` |
| 无参数 | REPL，逐行求值 | `jsc` |
| `--dump-bytecode` | 打印所有存活 CodeBlock 的字节码 | `--dumpGeneratedBytecodes` |
| `--dump-profile` | 打印值剖析、执行计数器 | `--dumpValueProfiles` 等 |
| `--dump-jit` | 打印 Baseline 指令表、DFG/FTL 图 | `--dumpDFGGraph` 等 |
| `--log-tier-up` | 打印 tier-up、OSR entry/exit、jettison 事件 | `--verboseOSR` |
| `--no-jit` / `--no-dfg` / `--no-ftl` | 关闭对应层级 | `--useJIT=false` 等 |
| `--no-generational` | 关闭分代 GC | — |
| `--gc-stats` | 打印 Full/Eden 次数等 | `--logGC` |

### 如何找到所有 CodeBlock

引擎里没有单独的 CodeBlock 注册表，CodeBlock 就是普通的 GC cell。新增的 `Heap::forEachLiveCell` 先完成惰性清扫，然后遍历所有已分配的 cell。shell 按 `classInfo() == &CodeBlock::s_info` 过滤出 CodeBlock，并打印其当前层级（`jitType()`）和各种 dump。

这和 JSC 的 `HeapIterationScope` + `forEachLiveCell` 的思路一致。

### 其他细节

- 源文件开头的 UTF-8 BOM 会被跳过（Windows 编辑器常加 BOM）。
- 语法错误与未捕获异常打印到 stderr，退出码为 1。

## 示例程序（`examples/`）

| 文件 | 演示内容 |
|------|----------|
| `fib.js` | 递归函数逐层升级：LLInt → Baseline → DFG → FTL |
| `loop.js` | 热循环触发 OSR entry；FTL 的 LICM 外提不变量；整数溢出触发 OSR exit |
| `objects.js` | 构造函数 + 原型方法：Structure 共享与内联缓存 |
| `osr_exit.js` | 类型投机失败（Int32 → String）触发 OSR exit |
| `gc.js` | 大量短命对象：几十次 Eden GC，0 次 Full GC |

示例输出（`mjsc_shell examples/loop.js --log-tier-up`）：

```
sum = 14999850000
[tier] tier-up: sum LLInt -> Baseline
[tier] osr-entry: sum at bc#7
[tier] tier-up: sum Baseline -> DFG
[tier] osr-entry: sum at bc#7
[tier] tier-up: sum DFG -> FTL
[tier] osr-exit: sum at bc#25 (ArithAdd)
```

最后一行的 OSR exit 是因为 `s` 超出了 Int32 范围：FTL 投机整数加法溢出，退回 Baseline 用 double 继续计算。

## 测试

`tests/test_shell.cpp`：执行一段代码后用 `forEachLiveCell` 枚举 CodeBlock，验证热函数到达 FTL、冷函数停留在低层级。
