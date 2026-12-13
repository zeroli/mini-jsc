# 第 14 步：内置对象（builtins）

## 目标
让引擎拥有“够用”的标准库：`Object`、`Function.prototype`、`Array`、`String`、`Number`、`Boolean`、`Math`，
以及 `print` / `console.log` / `parseInt` / `parseFloat` / `isNaN` / `isFinite` / `gc` 等全局函数。

## 对应 JSC
JSC 中 `JSGlobalObject::init()` 创建所有原型与构造函数（`ObjectPrototype`、`ArrayPrototype`、`StringPrototype` ...），
许多方法用 C++ 实现（`*Prototype.cpp`），也有一部分用 JS 写成 builtins（`builtins/*.js`）由引擎自身编译。
本项目全部用 C++ 原生函数实现，集中在 `src/runtime/JSGlobalObject.cpp` 的 `installBuiltins(VM&)`。

## 关键设计
1. **原型对象挂在 VM 上**：`vm.objectPrototype / functionPrototype / arrayPrototype / stringPrototype / numberPrototype / booleanPrototype`，
   并作为 GC 根。`functionStructure`、`arrayStructure` 在原型建好后重新创建，使新函数/数组自动继承正确原型。
2. **原始值的属性访问**：`getById` 遇到 string/number/boolean 时到对应原型上查找（JSC 中是临时“包装”，这里直接查原型，省去分配）。
3. **原生函数签名**：`JSValue(*)(VM&, JSValue thisV, const JSValue* args, int argc)`。回调 JS（如 `map`）时通过 `vm.call` 重入解释器。
4. **GC 安全**：
   - 安装期间使用 `DeferGC`；
   - `Interpreter::callFunction` 在为被调函数生成 CodeBlock 时 `DeferGC`，因为参数可能放在 GC 扫描不到的 C++ 堆上（如 `std::vector`），
     要等它们拷贝进寄存器文件后才允许回收。
5. **输出钩子**：`vm.printHook` 让测试捕获 `print` 的输出，默认写 stdout。

## 测试
`tests/test_builtins.cpp`：数组/字符串/数字/Math/Object/call/apply、print 钩子，以及在 GC 压力模式下的回调。
