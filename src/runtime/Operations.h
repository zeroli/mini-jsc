// 通用运行时操作：类型转换、相等/比较、+ 运算等（对应 JSC 的 runtime/Operations.h、
// JSCJSValueInlines.h 中的 toNumber/toString/toBoolean、以及 CommonSlowPaths 里的慢路径）。
//
// 解释器的快速路径只处理 int32/double 这类简单情况，其余都调用这里的“慢路径”。
#pragma once
#include <string>

#include "runtime/JSValue.h"

namespace JSC {

class VM;

// 在 GC 堆上创建字符串值
JSValue jsString(VM& vm, std::string s);

bool toBoolean(JSValue v);
double toNumber(VM& vm, JSValue v);
std::string toString(VM& vm, JSValue v);
double stringToNumber(const std::string& s);
int32_t toInt32(double d);
uint32_t toUint32(double d);

// a + b：任一侧是字符串（或对象转成的字符串）则拼接，否则数值相加
JSValue jsAdd(VM& vm, JSValue a, JSValue b);
bool strictEquals(JSValue a, JSValue b);
bool looseEquals(VM& vm, JSValue a, JSValue b);

enum class CompareOp { Less, LessEq, Greater, GreaterEq };
bool jsCompare(VM& vm, JSValue a, JSValue b, CompareOp op);

const char* typeofString(JSValue v);

// 抛出 JS 异常：把异常值存入 vm.exception，再抛出 C++ 的 JSException 作为“信号”。
// 第 13 步之前异常值是 "Kind: message" 字符串，第 13 步换成真正的 Error 对象。
[[noreturn]] void throwError(VM& vm, const char* kind, const std::string& message);
[[noreturn]] void throwException(VM& vm, JSValue value);

// C++ 异常本身不携带 JSValue：值放在 VM 中（是 GC 根），避免 GC 看不到它
struct JSException {};

}  // namespace JSC
