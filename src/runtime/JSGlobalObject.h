// 全局对象与内建库（对应 JSC 的 runtime/JSGlobalObject.cpp 以及 ObjectPrototype、ArrayPrototype、
// StringPrototype、MathObject 等一系列文件）。
//
// installBuiltins 按依赖顺序搭建对象图：
//   Object.prototype（原型 null）
//     ├── Function.prototype ── 所有函数的原型（functionStructure）
//     ├── Array.prototype    ── 所有数组的原型（arrayStructure）
//     ├── String/Number/Boolean.prototype ── 原始值方法查找用
//     ├── Error.prototype ...（第 13 步）
//     └── 全局对象本身
#pragma once

namespace JSC {

class VM;

void installBuiltins(VM& vm);

}  // namespace JSC
