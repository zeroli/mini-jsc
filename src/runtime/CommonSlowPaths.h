// 各层共享的操作语义（对应 JSC 的 runtime/CommonSlowPaths.h）。
//
// LLInt、Baseline JIT、DFG/FTL 的“通用（Generic）”节点都调用这里的函数，保证各层语义一致：
// 先走 int32 快速路径，失败再走 double / 通用慢路径。
#pragma once
#include <cmath>
#include <cstdint>

#include "runtime/JSValue.h"
#include "runtime/Operations.h"

namespace JSC {
namespace slow {

inline JSValue add(VM& vm, JSValue a, JSValue b) {
    int32_t r;
    if (a.isInt32() && b.isInt32() && !__builtin_add_overflow(a.asInt32(), b.asInt32(), &r)) return JSValue::int32(r);
    if (a.isNumber() && b.isNumber()) return JSValue::number(a.asNumber() + b.asNumber());
    return jsAdd(vm, a, b);
}
inline JSValue sub(VM& vm, JSValue a, JSValue b) {
    int32_t r;
    if (a.isInt32() && b.isInt32() && !__builtin_sub_overflow(a.asInt32(), b.asInt32(), &r)) return JSValue::int32(r);
    return JSValue::number(toNumber(vm, a) - toNumber(vm, b));
}
inline JSValue mul(VM& vm, JSValue a, JSValue b) {
    int32_t r;
    // 结果为 0 时可能应是 -0（如 -1*0），交给 double 路径
    if (a.isInt32() && b.isInt32() && !__builtin_mul_overflow(a.asInt32(), b.asInt32(), &r) && r != 0)
        return JSValue::int32(r);
    return JSValue::number(toNumber(vm, a) * toNumber(vm, b));
}
inline JSValue div(VM& vm, JSValue a, JSValue b) { return JSValue::number(toNumber(vm, a) / toNumber(vm, b)); }
inline JSValue mod(VM& vm, JSValue a, JSValue b) {
    if (a.isInt32() && b.isInt32() && a.asInt32() > 0 && b.asInt32() > 0) return JSValue::int32(a.asInt32() % b.asInt32());
    return JSValue::number(std::fmod(toNumber(vm, a), toNumber(vm, b)));
}
inline JSValue negate(VM& vm, JSValue a) {
    if (a.isInt32() && a.asInt32() != 0 && a.asInt32() != INT32_MIN) return JSValue::int32(-a.asInt32());
    return JSValue::number(-toNumber(vm, a));
}
inline JSValue inc(VM& vm, JSValue a) {
    if (a.isInt32() && a.asInt32() != INT32_MAX) return JSValue::int32(a.asInt32() + 1);
    return JSValue::number(toNumber(vm, a) + 1);
}
inline JSValue dec(VM& vm, JSValue a) {
    if (a.isInt32() && a.asInt32() != INT32_MIN) return JSValue::int32(a.asInt32() - 1);
    return JSValue::number(toNumber(vm, a) - 1);
}
inline JSValue toNumberValue(VM& vm, JSValue a) { return a.isNumber() ? a : JSValue::number(toNumber(vm, a)); }

enum class BitOp { And, Or, Xor, LShift, RShift, URShift };
inline JSValue bitop(VM& vm, BitOp op, JSValue a, JSValue b) {
    int32_t x = toInt32(toNumber(vm, a));
    int32_t y = toInt32(toNumber(vm, b));
    switch (op) {
    case BitOp::And: return JSValue::int32(x & y);
    case BitOp::Or: return JSValue::int32(x | y);
    case BitOp::Xor: return JSValue::int32(x ^ y);
    case BitOp::LShift: return JSValue::int32(static_cast<int32_t>(static_cast<uint32_t>(x) << (y & 31)));
    case BitOp::RShift: return JSValue::int32(x >> (y & 31));
    case BitOp::URShift: return JSValue::number(static_cast<double>(static_cast<uint32_t>(x) >> (y & 31)));
    }
    return JSValue::undefined();
}

inline bool compare(VM& vm, CompareOp op, JSValue a, JSValue b) {
    if (a.isInt32() && b.isInt32()) {
        int32_t x = a.asInt32(), y = b.asInt32();
        switch (op) {
        case CompareOp::Less: return x < y;
        case CompareOp::LessEq: return x <= y;
        case CompareOp::Greater: return x > y;
        case CompareOp::GreaterEq: return x >= y;
        }
    }
    return jsCompare(vm, a, b, op);
}

}  // namespace slow
}  // namespace JSC
