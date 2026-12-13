// 值剖析（对应 JSC 的 bytecode/SpeculatedType.h、ValueProfile.h、ArithProfile.h）。
//
// LLInt / Baseline 在执行时把“看到过的值的类型”累积成一个位集合 SpeculatedType，
// 优化编译器（DFG/FTL）据此做“推测”：例如 a+b 只见过 int32，就生成 int32 加法 + 溢出检查，
// 推测失败时 OSR exit 回到低层。
#pragma once
#include <cstdint>
#include <string>

#include "runtime/JSValue.h"

namespace JSC {

using SpeculatedType = uint16_t;
constexpr SpeculatedType SpecNone = 0;
constexpr SpeculatedType SpecInt32 = 1 << 0;       // int32 编码的数字
constexpr SpeculatedType SpecDouble = 1 << 1;      // 非 int32 的数字
constexpr SpeculatedType SpecBoolean = 1 << 2;
constexpr SpeculatedType SpecOther = 1 << 3;       // undefined / null
constexpr SpeculatedType SpecString = 1 << 4;
constexpr SpeculatedType SpecArray = 1 << 5;
constexpr SpeculatedType SpecFunction = 1 << 6;
constexpr SpeculatedType SpecObjectOther = 1 << 7;  // 其他对象
constexpr SpeculatedType SpecCellOther = 1 << 8;    // 其他 cell（内部对象）
constexpr SpeculatedType SpecNumber = SpecInt32 | SpecDouble;
constexpr SpeculatedType SpecObject = SpecArray | SpecFunction | SpecObjectOther;

SpeculatedType speculationFromValue(JSValue v);
std::string speculationToString(SpeculatedType t);

// “只见过 t 中的类型且至少见过一次”
inline bool isSpeculated(SpeculatedType observed, SpeculatedType t) {
    return observed != SpecNone && (observed & ~t) == 0;
}

}  // namespace JSC
