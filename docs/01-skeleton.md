# 01 工程骨架

- `CMakeLists.txt`：`src/` 下所有源文件编译成静态库 `mjsc`，`tests/` 编译成 `mjsc_tests`，
  `shell/main.cpp` 存在时编译成 `mjsc_shell`。
- `tests/TestHarness.h`：零依赖的测试框架。`TEST(name)` 利用静态对象构造
  在 `main` 之前完成注册；`CHECK`/`CHECK_EQ` 失败时打印位置并计数，不中断后续检查。
- 命名空间沿用 JSC 的 `JSC`，便于和 WebKit 源码对照阅读。

运行 `mjsc_tests foo` 只运行名字包含 `foo` 的用例。
