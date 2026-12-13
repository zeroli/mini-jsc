#include "runtime/Operations.h"

#include <cctype>
#include <cmath>
#include <cstdlib>

#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/VM.h"

namespace JSC {

JSValue jsString(VM& vm, std::string s) { return JSValue::cell(JSString::create(vm, std::move(s))); }

static bool isString(JSValue v) { return v.isCell() && v.asCell()->isString(); }

bool toBoolean(JSValue v) {
    if (v.isInt32()) return v.asInt32() != 0;
    if (v.isNumber()) {
        double d = v.asDouble();
        return d == d && d != 0;
    }
    if (v.isBoolean()) return v.asBoolean();
    if (v.isUndefinedOrNull() || v.isEmpty()) return false;
    if (isString(v)) return !asString(v)->value().empty();
    return true;  // 对象恒为真
}

double stringToNumber(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    std::string t = s.substr(b, e - b);
    if (t.empty()) return 0;
    if (t == "Infinity" || t == "+Infinity") return INFINITY;
    if (t == "-Infinity") return -INFINITY;
    char* end = nullptr;
    double d;
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X'))
        d = static_cast<double>(std::strtoull(t.c_str() + 2, &end, 16));
    else {
        // strtod 会接受 "inf"/"nan"/十六进制浮点等 JS 不接受的写法，先过滤
        for (char c : t)
            if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-'))
                return NAN;
        d = std::strtod(t.c_str(), &end);
    }
    return *end ? NAN : d;
}

double toNumber(VM& vm, JSValue v) {
    if (v.isNumber()) return v.asNumber();
    if (v.isBoolean()) return v.asBoolean() ? 1 : 0;
    if (v.isNull()) return 0;
    if (v.isUndefined() || v.isEmpty()) return NAN;
    if (isString(v)) return stringToNumber(asString(v)->value());
    return stringToNumber(toString(vm, v));  // 对象：ToPrimitive(hint Number) 的简化版
}

std::string toString(VM& vm, JSValue v) {
    if (v.isInt32()) return std::to_string(v.asInt32());
    if (v.isNumber()) return numberToString(v.asDouble());
    if (v.isBoolean()) return v.asBoolean() ? "true" : "false";
    if (v.isNull()) return "null";
    if (v.isUndefined() || v.isEmpty()) return "undefined";
    if (isString(v)) return asString(v)->value();
    if (isArray(v)) {  // Array.prototype.toString → join(",")
        auto* a = static_cast<JSArray*>(asObject(v));
        std::string out;
        for (uint32_t i = 0; i < a->length(); ++i) {
            if (i) out += ",";
            JSValue e = a->getIndexWithProto(vm, i);
            if (!e.isUndefinedOrNull() && !e.isEmpty()) out += toString(vm, e);
        }
        return out;
    }
    if (v.asCell()->isFunction()) return "function";
    return "[object Object]";
}

int32_t toInt32(double d) {
    if (!std::isfinite(d)) return 0;
    double m = std::fmod(std::trunc(d), 4294967296.0);
    if (m < 0) m += 4294967296.0;
    return static_cast<int32_t>(static_cast<uint32_t>(m));
}

uint32_t toUint32(double d) { return static_cast<uint32_t>(toInt32(d)); }

JSValue jsAdd(VM& vm, JSValue a, JSValue b) {
    // 对象先转原始值（简化：数组/对象都转字符串）
    bool aStr = isString(a) || isObject(a);
    bool bStr = isString(b) || isObject(b);
    if (aStr || bStr) return jsString(vm, toString(vm, a) + toString(vm, b));
    return JSValue::number(toNumber(vm, a) + toNumber(vm, b));
}

bool strictEquals(JSValue a, JSValue b) {
    if (a.isNumber() && b.isNumber()) return a.asNumber() == b.asNumber();  // NaN≠NaN，+0 === -0
    if (isString(a) && isString(b)) return asString(a)->value() == asString(b)->value();
    return a == b;
}

bool looseEquals(VM& vm, JSValue a, JSValue b) {
    if (a.isUndefinedOrNull() && b.isUndefinedOrNull()) return true;
    if (a.isUndefinedOrNull() || b.isUndefinedOrNull()) return false;
    if (a.isNumber() && b.isNumber()) return a.asNumber() == b.asNumber();
    if (isString(a) && isString(b)) return strictEquals(a, b);
    if (isObject(a) && isObject(b)) return a == b;
    // 其余情况：两边都转成原始值再按数字比较（布尔→数字，字符串→数字）
    if (isObject(a)) return looseEquals(vm, jsString(vm, toString(vm, a)), b);
    if (isObject(b)) return looseEquals(vm, a, jsString(vm, toString(vm, b)));
    return toNumber(vm, a) == toNumber(vm, b);
}

bool jsCompare(VM& vm, JSValue a, JSValue b, CompareOp op) {
    if (isString(a) && isString(b)) {
        int c = asString(a)->value().compare(asString(b)->value());
        switch (op) {
        case CompareOp::Less: return c < 0;
        case CompareOp::LessEq: return c <= 0;
        case CompareOp::Greater: return c > 0;
        case CompareOp::GreaterEq: return c >= 0;
        }
    }
    double x = toNumber(vm, a), y = toNumber(vm, b);  // 有 NaN 时下面都为 false
    switch (op) {
    case CompareOp::Less: return x < y;
    case CompareOp::LessEq: return x <= y;
    case CompareOp::Greater: return x > y;
    case CompareOp::GreaterEq: return x >= y;
    }
    return false;
}

const char* typeofString(JSValue v) {
    if (v.isUndefined() || v.isEmpty()) return "undefined";
    if (v.isNull()) return "object";
    if (v.isBoolean()) return "boolean";
    if (v.isNumber()) return "number";
    if (isString(v)) return "string";
    if (v.asCell()->isFunction()) return "function";
    return "object";
}

void throwException(VM& vm, JSValue value) {
    vm.exception = value;
    throw JSException{};
}

void throwError(VM& vm, const char* kind, const std::string& message) {
    throwException(vm, jsString(vm, std::string(kind) + ": " + message));
}

}  // namespace JSC
