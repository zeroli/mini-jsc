#include "runtime/Operations.h"

#include <cctype>
#include <cmath>
#include <cstdlib>

#include "runtime/ErrorConstructors.h"
#include "runtime/JSFunction.h"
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
    return toNumber(vm, toPrimitive(vm, v, true));
}

// 没有可用的 valueOf/toString 方法时（例如原型为 null 的对象）的兜底字符串
static std::string defaultObjectString(VM& vm, JSValue v) {
    if (isArray(v)) {  // Array.prototype.join(",") 的语义
        auto* a = static_cast<JSArray*>(asObject(v));
        std::string out;
        for (uint32_t i = 0; i < a->length(); ++i) {
            if (i) out += ",";
            JSValue e = a->getIndexWithProto(vm, i);
            if (!e.isUndefinedOrNull() && !e.isEmpty()) out += toString(vm, e);
        }
        return out;
    }
    if (v.asCell()->isFunction()) return "function " + static_cast<JSFunction*>(asObject(v))->name() + "() { [code] }";
    return "[object Object]";
}

JSValue toPrimitive(VM& vm, JSValue v, bool preferNumber) {
    if (!isObject(v)) return v;
    const char* order[2] = {"valueOf", "toString"};
    if (!preferNumber) std::swap(order[0], order[1]);
    for (const char* m : order) {
        JSValue f = asObject(v)->get(vm, vm.ident(m));
        if (isFunction(f)) {
            JSValue r = vm.call(f, v, {});
            if (!isObject(r)) return r;
        }
    }
    return jsString(vm, defaultObjectString(vm, v));
}

std::string toString(VM& vm, JSValue v) {
    if (v.isInt32()) return std::to_string(v.asInt32());
    if (v.isNumber()) return numberToString(v.asDouble());
    if (v.isBoolean()) return v.asBoolean() ? "true" : "false";
    if (v.isNull()) return "null";
    if (v.isUndefined() || v.isEmpty()) return "undefined";
    if (isString(v)) return asString(v)->value();
    return toString(vm, toPrimitive(vm, v, false));
}

int32_t toInt32(double d) {
    if (!std::isfinite(d)) return 0;
    double m = std::fmod(std::trunc(d), 4294967296.0);
    if (m < 0) m += 4294967296.0;
    return static_cast<int32_t>(static_cast<uint32_t>(m));
}

uint32_t toUint32(double d) { return static_cast<uint32_t>(toInt32(d)); }

JSValue jsAdd(VM& vm, JSValue a, JSValue b) {
    // 对象先 ToPrimitive（无 hint，按 valueOf → toString 的顺序；Date 除外，这里不涉及）
    if (isObject(a)) a = toPrimitive(vm, a, true);
    if (isObject(b)) b = toPrimitive(vm, b, true);
    if (isString(a) || isString(b)) return jsString(vm, toString(vm, a) + toString(vm, b));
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
    if (isObject(a)) return looseEquals(vm, toPrimitive(vm, a, true), b);
    if (isObject(b)) return looseEquals(vm, a, toPrimitive(vm, b, true));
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

// ------------------------------------------------------------------ 属性访问

Identifier toPropertyKey(VM& vm, JSValue key) {
    if (isString(key)) return vm.ident(asString(key)->value());
    return vm.ident(toString(vm, key));
}

static void checkObjectCoercible(VM& vm, JSValue base, const std::string& name, const char* verb) {
    if (base.isUndefinedOrNull() || base.isEmpty())
        throwError(vm, "TypeError", std::string("Cannot ") + verb + " property '" + name + "' of " + toString(vm, base));
}

JSValue getById(VM& vm, JSValue base, Identifier name) {
    checkObjectCoercible(vm, base, name.string(), "read");
    if (isObject(base)) {
        if (isArray(base) && name.string() == "length")
            return JSValue::number(static_cast<JSArray*>(asObject(base))->length());
        JSValue v = asObject(base)->get(vm, name);
        return v.isEmpty() ? JSValue::undefined() : v;
    }
    if (isString(base)) {
        const std::string& s = asString(base)->value();
        if (name.string() == "length") return JSValue::int32(static_cast<int32_t>(s.size()));
        uint32_t i;
        if (parseArrayIndex(name.string(), i) && i < s.size()) return jsString(vm, std::string(1, s[i]));
    }
    // 原始值的方法查找：沿对应包装类型的原型（JSC 在这里不会真的创建包装对象）
    JSValue proto = isString(base) ? vm.stringPrototype
                    : base.isNumber() ? vm.numberPrototype
                    : base.isBoolean() ? vm.booleanPrototype
                                       : JSValue::null();
    if (isObject(proto)) {
        JSValue v = asObject(proto)->get(vm, name);
        if (!v.isEmpty()) return v;
    }
    return JSValue::undefined();
}

void putById(VM& vm, JSValue base, Identifier name, JSValue value) {
    checkObjectCoercible(vm, base, name.string(), "set");
    if (!isObject(base)) return;  // 给原始值设置属性：非严格模式下静默忽略
    JSObject* o = asObject(base);
    if (isArray(base) && name.string() == "length") {
        double n = toNumber(vm, value);
        if (n < 0 || n != std::floor(n) || n > 4294967295.0) throwError(vm, "RangeError", "Invalid array length");
        static_cast<JSArray*>(o)->setLength(vm, static_cast<uint32_t>(n));
        return;
    }
    o->put(vm, name, value);
}

JSValue getByVal(VM& vm, JSValue base, JSValue key) {
    // 快速路径：对象 + 非负 int32 下标，直接读 butterfly
    if (key.isInt32() && key.asInt32() >= 0) {
        uint32_t i = static_cast<uint32_t>(key.asInt32());
        if (isObject(base)) {
            JSValue v = asObject(base)->getIndexWithProto(vm, i);
            return v.isEmpty() ? JSValue::undefined() : v;
        }
        if (isString(base)) {
            const std::string& s = asString(base)->value();
            return i < s.size() ? jsString(vm, std::string(1, s[i])) : JSValue::undefined();
        }
    }
    checkObjectCoercible(vm, base, toString(vm, key), "read");
    return getById(vm, base, toPropertyKey(vm, key));
}

void putByVal(VM& vm, JSValue base, JSValue key, JSValue value) {
    if (key.isInt32() && key.asInt32() >= 0 && isObject(base)) {
        asObject(base)->putIndex(vm, static_cast<uint32_t>(key.asInt32()), value);
        return;
    }
    checkObjectCoercible(vm, base, toString(vm, key), "set");
    putById(vm, base, toPropertyKey(vm, key), value);
}

bool deleteById(VM& vm, JSValue base, Identifier name) {
    checkObjectCoercible(vm, base, name.string(), "delete");
    if (!isObject(base)) return true;
    if (isArray(base) && name.string() == "length") return false;  // 不可配置
    return asObject(base)->deleteProperty(vm, name);
}

bool deleteByVal(VM& vm, JSValue base, JSValue key) { return deleteById(vm, base, toPropertyKey(vm, key)); }

// ------------------------------------------------------------------ 构造与原型

JSObject* constructEmptyObject(VM& vm) {
    return JSObject::create(vm, vm.emptyStructureForPrototype(vm.objectPrototype));
}

JSObject* createThisForConstruct(VM& vm, JSValue callee) {
    JSValue proto = getById(vm, callee, vm.ident("prototype"));
    if (!isObject(proto)) proto = vm.objectPrototype;
    return JSObject::create(vm, vm.emptyStructureForPrototype(proto));
}

bool jsInstanceOf(VM& vm, JSValue value, JSValue constructor) {
    if (!constructor.isCell() || !constructor.asCell()->isFunction())
        throwError(vm, "TypeError", "Right-hand side of 'instanceof' is not callable");
    if (!isObject(value)) return false;
    JSValue proto = getById(vm, constructor, vm.ident("prototype"));
    if (!isObject(proto)) throwError(vm, "TypeError", "Function has non-object prototype in instanceof check");
    for (JSValue p = asObject(value)->prototype(); isObject(p); p = asObject(p)->prototype())
        if (p == proto) return true;
    return false;
}

bool jsIn(VM& vm, JSValue key, JSValue object) {
    if (!isObject(object))
        throwError(vm, "TypeError",
                   "Cannot use 'in' operator to search for '" + toString(vm, key) + "' in " + toString(vm, object));
    JSObject* o = asObject(object);
    Identifier name = toPropertyKey(vm, key);
    uint32_t i;
    if (parseArrayIndex(name.string(), i)) return !o->getIndexWithProto(vm, i).isEmpty();
    if (isArray(object) && name.string() == "length") return true;
    return o->hasProperty(vm, name);
}

void throwException(VM& vm, JSValue value) {
    vm.exception = value;
    throw JSException{};
}

void throwError(VM& vm, const char* kind, const std::string& message) {
    throwException(vm, JSValue::cell(createError(vm, kind, message)));
}

}  // namespace JSC
