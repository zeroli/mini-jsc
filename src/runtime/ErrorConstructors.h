// Error 对象与各类错误构造函数（对应 JSC 的 runtime/ErrorInstance.h、ErrorConstructor.h、
// ErrorPrototype.h、NativeErrorConstructor.h）。
//
//   Error.prototype      = { name: "Error", message: "", toString, constructor: Error }
//   TypeError.prototype  = { name: "TypeError", message: "", constructor } ──[[Prototype]]──▶ Error.prototype
//   ...
// 引擎内部报错（throwError）与 JS 代码 `new TypeError(msg)` 创建的是同一种对象。
#pragma once
#include <string>

#include "runtime/JSValue.h"

namespace JSC {

class VM;
class JSObject;

enum class ErrorType : int { Error, TypeError, RangeError, ReferenceError, SyntaxError, EvalError, URIError, Count };
constexpr int kNumErrorTypes = static_cast<int>(ErrorType::Count);
const char* errorTypeName(ErrorType t);

// 创建 Error.prototype 及各 NativeError 构造函数，挂到全局对象上
void installErrorConstructors(VM& vm, JSObject* global);
// 按名字创建错误对象；未知名字（如 "InternalError"）使用 Error.prototype 并设置自身的 name
JSObject* createError(VM& vm, const std::string& kind, const std::string& message);
// 值是否是 Error 实例（原型链上有 Error.prototype）
bool isErrorInstance(VM& vm, JSValue v);

}  // namespace JSC
