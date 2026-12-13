#include "runtime/JSGlobalObject.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>

#include "heap/Heap.h"
#include "runtime/ErrorConstructors.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/Operations.h"
#include "runtime/Structure.h"
#include "runtime/VM.h"

namespace JSC {

namespace {

// ------------------------------------------------------------------ 小工具

JSValue arg(const JSValue* args, int argc, int i) { return i < argc ? args[i] : JSValue::undefined(); }
bool isStr(JSValue v) { return v.isCell() && v.asCell()->isString(); }

void method(VM& vm, JSValue holder, const char* name, NativeFunction f, int length = 0) {
    asObject(holder)->put(vm, vm.ident(name), JSValue::cell(JSFunction::createNative(vm, name, f, length)), DontEnum);
}

JSFunction* constructor(VM& vm, const char* name, NativeFunction f, JSValue proto, int length = 1) {
    JSFunction* c = JSFunction::createNative(vm, name, f, length);
    c->put(vm, vm.ident("prototype"), proto, DontEnum);
    asObject(proto)->put(vm, vm.ident("constructor"), JSValue::cell(c), DontEnum);
    vm.globalObject->put(vm, vm.ident(name), JSValue::cell(c), DontEnum);
    return c;
}

// 相对下标（slice 等）：负数从末尾算起，再夹到 [0, len]
uint32_t relativeIndex(VM& vm, JSValue v, uint32_t len, uint32_t dflt) {
    if (v.isUndefined()) return dflt;
    double d = toNumber(vm, v);
    if (std::isnan(d)) return 0;
    d = std::trunc(d);
    if (d < 0) d = std::max(0.0, len + d);
    return static_cast<uint32_t>(std::min<double>(d, len));
}

JSObject* toObjectOrThrow(VM& vm, JSValue v, const char* fn) {
    if (!isObject(v)) throwError(vm, "TypeError", std::string(fn) + " called on non-object");
    return asObject(v);
}

// 数组类方法只支持真正的 JSArray（JSC 的实现是通用的 array-like）
JSArray* thisArray(VM& vm, JSValue v, const char* fn) {
    if (!isArray(v)) throwError(vm, "TypeError", std::string("Array.prototype.") + fn + " called on non-array");
    return static_cast<JSArray*>(asObject(v));
}

JSValue elementAt(VM& vm, JSArray* a, uint32_t i) {
    JSValue v = a->getIndexWithProto(vm, i);
    return v.isEmpty() ? JSValue::undefined() : v;
}

JSValue requireCallable(VM& vm, JSValue f, const char* fn) {
    if (!isFunction(f)) throwError(vm, "TypeError", std::string(fn) + ": " + toString(vm, f) + " is not a function");
    return f;
}

// ------------------------------------------------------------------ Object

JSValue objectCtor(VM& vm, JSValue, const JSValue* args, int argc) {
    JSValue v = arg(args, argc, 0);
    if (isObject(v)) return v;
    return JSValue::cell(constructEmptyObject(vm));
}

JSValue objectKeys(VM& vm, JSValue, const JSValue* args, int argc) {
    JSObject* o = toObjectOrThrow(vm, arg(args, argc, 0), "Object.keys");
    JSArray* out = JSArray::create(vm, 0);
    for (auto& k : o->ownKeys(vm)) out->push(vm, jsString(vm, k));
    return JSValue::cell(out);
}

JSValue objectCreate(VM& vm, JSValue, const JSValue* args, int argc) {
    JSValue proto = arg(args, argc, 0);
    if (!isObject(proto) && !proto.isNull()) throwError(vm, "TypeError", "Object prototype may only be an Object or null");
    return JSValue::cell(JSObject::create(vm, vm.emptyStructureForPrototype(proto)));
}

JSValue objectGetPrototypeOf(VM& vm, JSValue, const JSValue* args, int argc) {
    return toObjectOrThrow(vm, arg(args, argc, 0), "Object.getPrototypeOf")->prototype();
}

JSValue objectProtoToString(VM&, JSValue thisV, const JSValue*, int);

JSValue objectProtoHasOwnProperty(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSObject* o = toObjectOrThrow(vm, thisV, "hasOwnProperty");
    Identifier name = toPropertyKey(vm, arg(args, argc, 0));
    uint32_t i;
    JSValue out;
    if (parseArrayIndex(name.string(), i)) return JSValue::boolean(o->getIndex(i, out));
    if (isArray(thisV) && name.string() == "length") return JSValue::boolean(true);
    return JSValue::boolean(o->getOwn(name, out));
}

JSValue objectProtoValueOf(VM&, JSValue thisV, const JSValue*, int) { return thisV; }

// ------------------------------------------------------------------ Function

JSValue functionProtoCall(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::vector<JSValue> rest(args + std::min(argc, 1), args + argc);
    return vm.call(thisV, arg(args, argc, 0), rest);
}

JSValue functionProtoApply(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::vector<JSValue> list;
    JSValue a = arg(args, argc, 1);
    if (isArray(a)) {
        auto* arr = static_cast<JSArray*>(asObject(a));
        for (uint32_t i = 0; i < arr->length(); ++i) list.push_back(elementAt(vm, arr, i));
    } else if (!a.isUndefinedOrNull()) {
        throwError(vm, "TypeError", "second argument to Function.prototype.apply must be an array");
    }
    // list 中的值都来自仍然存活的数组 a（在参数区，是 GC 根）
    return vm.call(thisV, arg(args, argc, 0), list);
}

JSValue functionProtoToString(VM& vm, JSValue thisV, const JSValue*, int) {
    if (!isFunction(thisV)) throwError(vm, "TypeError", "Function.prototype.toString called on non-function");
    JSFunction* f = asFunction(thisV);
    return jsString(vm, "function " + f->name() + (f->isNative() ? "() { [native code] }" : "() { ... }"));
}

// ------------------------------------------------------------------ Array

JSValue arrayCtor(VM& vm, JSValue, const JSValue* args, int argc) {
    if (argc == 1 && args[0].isNumber()) {
        double n = args[0].asNumber();
        if (n < 0 || n != std::floor(n) || n > 4294967295.0) throwError(vm, "RangeError", "Invalid array length");
        JSArray* a = JSArray::create(vm, 0);
        a->setLength(vm, static_cast<uint32_t>(n));
        return JSValue::cell(a);
    }
    JSArray* a = JSArray::create(vm, 0);
    for (int i = 0; i < argc; ++i) a->push(vm, args[i]);
    return JSValue::cell(a);
}

JSValue arrayIsArray(VM&, JSValue, const JSValue* args, int argc) { return JSValue::boolean(isArray(arg(args, argc, 0))); }

JSValue arrayPush(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "push");
    for (int i = 0; i < argc; ++i) a->push(vm, args[i]);
    return JSValue::number(a->length());
}

JSValue arrayPop(VM& vm, JSValue thisV, const JSValue*, int) {
    JSArray* a = thisArray(vm, thisV, "pop");
    if (a->length() == 0) return JSValue::undefined();
    JSValue v = elementAt(vm, a, a->length() - 1);
    a->setLength(vm, a->length() - 1);
    return v;
}

JSValue arrayShift(VM& vm, JSValue thisV, const JSValue*, int) {
    JSArray* a = thisArray(vm, thisV, "shift");
    uint32_t n = a->length();
    if (n == 0) return JSValue::undefined();
    JSValue first = elementAt(vm, a, 0);
    for (uint32_t i = 1; i < n; ++i) a->putIndex(vm, i - 1, elementAt(vm, a, i));
    a->setLength(vm, n - 1);
    return first;
}

JSValue arrayJoin(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "join");
    JSValue sepV = arg(args, argc, 0);
    std::string sep = sepV.isUndefined() ? "," : toString(vm, sepV);
    std::string out;
    for (uint32_t i = 0; i < a->length(); ++i) {
        if (i) out += sep;
        JSValue e = elementAt(vm, a, i);
        if (!e.isUndefinedOrNull()) out += toString(vm, e);
    }
    return jsString(vm, out);
}

JSValue arrayToString(VM& vm, JSValue thisV, const JSValue*, int) { return arrayJoin(vm, thisV, nullptr, 0); }

JSValue arrayIndexOf(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "indexOf");
    JSValue target = arg(args, argc, 0);
    for (uint32_t i = 0; i < a->length(); ++i) {
        JSValue e;
        if (a->getIndex(i, e) && strictEquals(e, target)) return JSValue::int32(static_cast<int32_t>(i));
    }
    return JSValue::int32(-1);
}

JSValue arraySlice(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "slice");
    uint32_t len = a->length();
    uint32_t b = relativeIndex(vm, arg(args, argc, 0), len, 0);
    uint32_t e = relativeIndex(vm, arg(args, argc, 1), len, len);
    JSArray* out = JSArray::create(vm, 0);
    for (uint32_t i = b; i < e; ++i) out->push(vm, elementAt(vm, a, i));
    return JSValue::cell(out);
}

JSValue arrayConcat(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "concat");
    JSArray* out = JSArray::create(vm, 0);
    for (uint32_t i = 0; i < a->length(); ++i) out->push(vm, elementAt(vm, a, i));
    for (int k = 0; k < argc; ++k) {
        if (isArray(args[k])) {
            auto* b = static_cast<JSArray*>(asObject(args[k]));
            for (uint32_t i = 0; i < b->length(); ++i) out->push(vm, elementAt(vm, b, i));
        } else {
            out->push(vm, args[k]);
        }
    }
    return JSValue::cell(out);
}

JSValue arrayReverse(VM& vm, JSValue thisV, const JSValue*, int) {
    JSArray* a = thisArray(vm, thisV, "reverse");
    uint32_t n = a->length();
    for (uint32_t i = 0; i < n / 2; ++i) {
        JSValue x = elementAt(vm, a, i), y = elementAt(vm, a, n - 1 - i);
        a->putIndex(vm, i, y);
        a->putIndex(vm, n - 1 - i, x);
    }
    return thisV;
}

JSValue arrayForEach(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "forEach");
    JSValue f = requireCallable(vm, arg(args, argc, 0), "Array.prototype.forEach");
    for (uint32_t i = 0; i < a->length(); ++i)
        vm.call(f, arg(args, argc, 1), {elementAt(vm, a, i), JSValue::number(i), thisV});
    return JSValue::undefined();
}

JSValue arrayMap(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "map");
    JSValue f = requireCallable(vm, arg(args, argc, 0), "Array.prototype.map");
    // 结果直接写进 GC 堆上的数组（放在 std::vector 里的 JSValue 不会被 GC 扫描到）
    JSArray* out = JSArray::create(vm, 0);
    for (uint32_t i = 0; i < a->length(); ++i)
        out->push(vm, vm.call(f, arg(args, argc, 1), {elementAt(vm, a, i), JSValue::number(i), thisV}));
    return JSValue::cell(out);
}

JSValue arrayFilter(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "filter");
    JSValue f = requireCallable(vm, arg(args, argc, 0), "Array.prototype.filter");
    JSArray* out = JSArray::create(vm, 0);
    for (uint32_t i = 0; i < a->length(); ++i) {
        JSValue e = elementAt(vm, a, i);
        if (toBoolean(vm.call(f, arg(args, argc, 1), {e, JSValue::number(i), thisV}))) out->push(vm, e);
    }
    return JSValue::cell(out);
}

JSValue arrayReduce(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "reduce");
    JSValue f = requireCallable(vm, arg(args, argc, 0), "Array.prototype.reduce");
    uint32_t i = 0;
    JSValue acc;
    if (argc >= 2) {
        acc = args[1];
    } else {
        if (a->length() == 0) throwError(vm, "TypeError", "Reduce of empty array with no initial value");
        acc = elementAt(vm, a, i++);
    }
    for (; i < a->length(); ++i) acc = vm.call(f, JSValue::undefined(), {acc, elementAt(vm, a, i), JSValue::number(i), thisV});
    return acc;
}

// 默认比较：按字符串比较；undefined 排在最后
bool sortLess(VM& vm, JSValue cmp, JSValue x, JSValue y) {
    if (x.isUndefined()) return false;
    if (y.isUndefined()) return true;
    if (!cmp.isUndefined()) return toNumber(vm, vm.call(cmp, JSValue::undefined(), {x, y})) < 0;
    return toString(vm, x) < toString(vm, y);
}

JSValue arraySort(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    JSArray* a = thisArray(vm, thisV, "sort");
    JSValue cmp = arg(args, argc, 0);
    if (!cmp.isUndefined()) requireCallable(vm, cmp, "Array.prototype.sort");
    // 稳定的插入排序，元素始终留在数组里（比较函数可能触发 GC）
    for (uint32_t i = 1; i < a->length(); ++i) {
        JSValue x = elementAt(vm, a, i);
        uint32_t j = i;
        while (j > 0 && sortLess(vm, cmp, x, elementAt(vm, a, j - 1))) {
            a->putIndex(vm, j, elementAt(vm, a, j - 1));
            --j;
        }
        a->putIndex(vm, j, x);
    }
    return thisV;
}

// ------------------------------------------------------------------ String

std::string thisString(VM& vm, JSValue v, const char* fn) {
    if (v.isUndefinedOrNull()) throwError(vm, "TypeError", std::string("String.prototype.") + fn + " called on null or undefined");
    return toString(vm, v);
}

JSValue stringCtor(VM& vm, JSValue, const JSValue* args, int argc) {
    return argc ? jsString(vm, toString(vm, args[0])) : jsString(vm, "");
}

JSValue stringFromCharCode(VM& vm, JSValue, const JSValue* args, int argc) {
    std::string s;
    for (int i = 0; i < argc; ++i) s += static_cast<char>(toUint32(toNumber(vm, args[i])) & 0xFF);
    return jsString(vm, s);
}

JSValue stringProtoToString(VM& vm, JSValue thisV, const JSValue*, int) {
    if (!isStr(thisV)) throwError(vm, "TypeError", "String.prototype.toString requires a string");
    return thisV;
}

JSValue stringCharAt(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "charAt");
    double i = std::trunc(toNumber(vm, arg(args, argc, 0)));
    if (std::isnan(i)) i = 0;
    return jsString(vm, i >= 0 && i < s.size() ? std::string(1, s[static_cast<size_t>(i)]) : "");
}

JSValue stringCharCodeAt(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "charCodeAt");
    double i = std::trunc(toNumber(vm, arg(args, argc, 0)));
    if (std::isnan(i)) i = 0;
    if (i < 0 || i >= s.size()) return JSValue::number(NAN);
    return JSValue::int32(static_cast<unsigned char>(s[static_cast<size_t>(i)]));
}

JSValue stringIndexOf(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "indexOf");
    size_t p = s.find(toString(vm, arg(args, argc, 0)));
    return JSValue::int32(p == std::string::npos ? -1 : static_cast<int32_t>(p));
}

JSValue stringSlice(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "slice");
    uint32_t len = static_cast<uint32_t>(s.size());
    uint32_t b = relativeIndex(vm, arg(args, argc, 0), len, 0);
    uint32_t e = relativeIndex(vm, arg(args, argc, 1), len, len);
    return jsString(vm, b < e ? s.substr(b, e - b) : "");
}

JSValue stringSubstring(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "substring");
    auto clamp = [&](JSValue v, double dflt) {
        double d = v.isUndefined() ? dflt : toNumber(vm, v);
        if (std::isnan(d)) d = 0;
        return static_cast<size_t>(std::min<double>(std::max(0.0, std::trunc(d)), s.size()));
    };
    size_t b = clamp(arg(args, argc, 0), 0), e = clamp(arg(args, argc, 1), static_cast<double>(s.size()));
    if (b > e) std::swap(b, e);
    return jsString(vm, s.substr(b, e - b));
}

JSValue stringSplit(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    std::string s = thisString(vm, thisV, "split");
    JSArray* out = JSArray::create(vm, 0);
    JSValue sepV = arg(args, argc, 0);
    if (sepV.isUndefined()) {
        out->push(vm, jsString(vm, s));
        return JSValue::cell(out);
    }
    std::string sep = toString(vm, sepV);
    if (sep.empty()) {
        for (char c : s) out->push(vm, jsString(vm, std::string(1, c)));
        return JSValue::cell(out);
    }
    size_t start = 0, p;
    while ((p = s.find(sep, start)) != std::string::npos) {
        out->push(vm, jsString(vm, s.substr(start, p - start)));
        start = p + sep.size();
    }
    out->push(vm, jsString(vm, s.substr(start)));
    return JSValue::cell(out);
}

JSValue stringToUpperCase(VM& vm, JSValue thisV, const JSValue*, int) {
    std::string s = thisString(vm, thisV, "toUpperCase");
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return jsString(vm, s);
}

JSValue stringToLowerCase(VM& vm, JSValue thisV, const JSValue*, int) {
    std::string s = thisString(vm, thisV, "toLowerCase");
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return jsString(vm, s);
}

JSValue stringTrim(VM& vm, JSValue thisV, const JSValue*, int) {
    std::string s = thisString(vm, thisV, "trim");
    size_t b = s.find_first_not_of(" \t\n\r\f\v"), e = s.find_last_not_of(" \t\n\r\f\v");
    return jsString(vm, b == std::string::npos ? "" : s.substr(b, e - b + 1));
}

// ------------------------------------------------------------------ Number / Boolean

JSValue numberCtor(VM& vm, JSValue, const JSValue* args, int argc) {
    return JSValue::number(argc ? toNumber(vm, args[0]) : 0);
}

JSValue numberProtoToString(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    if (!thisV.isNumber()) throwError(vm, "TypeError", "Number.prototype.toString requires a number");
    JSValue r = arg(args, argc, 0);
    int radix = r.isUndefined() ? 10 : static_cast<int>(toNumber(vm, r));
    if (radix < 2 || radix > 36) throwError(vm, "RangeError", "toString() radix must be between 2 and 36");
    double d = thisV.asNumber();
    if (radix == 10 || d != std::trunc(d) || !std::isfinite(d)) return jsString(vm, toString(vm, thisV));
    // 整数的任意进制转换
    bool neg = d < 0;
    double m = std::fabs(d);
    std::string out;
    do {
        int digit = static_cast<int>(std::fmod(m, radix));
        out += "0123456789abcdefghijklmnopqrstuvwxyz"[digit];
        m = std::floor(m / radix);
    } while (m > 0);
    if (neg) out += '-';
    std::reverse(out.begin(), out.end());
    return jsString(vm, out);
}

JSValue numberToFixed(VM& vm, JSValue thisV, const JSValue* args, int argc) {
    if (!thisV.isNumber()) throwError(vm, "TypeError", "Number.prototype.toFixed requires a number");
    int digits = static_cast<int>(toNumber(vm, arg(args, argc, 0)));
    if (digits < 0 || digits > 100) throwError(vm, "RangeError", "toFixed() digits argument must be between 0 and 100");
    char buf[512];
    std::snprintf(buf, sizeof buf, "%.*f", digits, thisV.asNumber());
    return jsString(vm, buf);
}

JSValue primitiveValueOf(VM&, JSValue thisV, const JSValue*, int) { return thisV; }

JSValue booleanCtor(VM&, JSValue, const JSValue* args, int argc) { return JSValue::boolean(toBoolean(arg(args, argc, 0))); }

JSValue booleanProtoToString(VM& vm, JSValue thisV, const JSValue*, int) {
    return jsString(vm, toBoolean(thisV) ? "true" : "false");
}

// ------------------------------------------------------------------ Math

#define MATH1(name, expr)                                                    \
    JSValue math_##name(VM& vm, JSValue, const JSValue* args, int argc) {    \
        double x = toNumber(vm, arg(args, argc, 0));                         \
        return JSValue::number(expr);                                        \
    }
MATH1(abs, std::fabs(x))
MATH1(floor, std::floor(x))
MATH1(ceil, std::ceil(x))
MATH1(round, std::floor(x + 0.5))
MATH1(sqrt, std::sqrt(x))
MATH1(sin, std::sin(x))
MATH1(cos, std::cos(x))
MATH1(tan, std::tan(x))
MATH1(log, std::log(x))
MATH1(exp, std::exp(x))
MATH1(trunc, std::trunc(x))
#undef MATH1

JSValue math_pow(VM& vm, JSValue, const JSValue* args, int argc) {
    return JSValue::number(std::pow(toNumber(vm, arg(args, argc, 0)), toNumber(vm, arg(args, argc, 1))));
}

JSValue math_max(VM& vm, JSValue, const JSValue* args, int argc) {
    double r = -INFINITY;
    for (int i = 0; i < argc; ++i) {
        double x = toNumber(vm, args[i]);
        if (std::isnan(x)) return JSValue::number(NAN);
        r = std::max(r, x);
    }
    return JSValue::number(r);
}

JSValue math_min(VM& vm, JSValue, const JSValue* args, int argc) {
    double r = INFINITY;
    for (int i = 0; i < argc; ++i) {
        double x = toNumber(vm, args[i]);
        if (std::isnan(x)) return JSValue::number(NAN);
        r = std::min(r, x);
    }
    return JSValue::number(r);
}

// 确定性的伪随机数（xorshift），便于测试复现
JSValue math_random(VM&, JSValue, const JSValue*, int) {
    static uint64_t s = 0x9E3779B97F4A7C15ull;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return JSValue::number(static_cast<double>(s >> 11) / 9007199254740992.0);
}

// ------------------------------------------------------------------ 全局函数

JSValue globalPrint(VM& vm, JSValue, const JSValue* args, int argc) {
    std::string line;
    for (int i = 0; i < argc; ++i) {
        if (i) line += " ";
        line += toString(vm, args[i]);
    }
    if (vm.printHook) vm.printHook(line);
    else std::cout << line << std::endl;
    return JSValue::undefined();
}

JSValue globalParseInt(VM& vm, JSValue, const JSValue* args, int argc) {
    std::string s = toString(vm, arg(args, argc, 0));
    JSValue rv = arg(args, argc, 1);
    int radix = rv.isUndefined() ? 0 : toInt32(toNumber(vm, rv));
    size_t i = s.find_first_not_of(" \t\n\r");
    if (i == std::string::npos) return JSValue::number(NAN);
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') neg = s[i++] == '-';
    if ((radix == 0 || radix == 16) && i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        radix = 16;
        i += 2;
    }
    if (radix == 0) radix = 10;
    if (radix < 2 || radix > 36) return JSValue::number(NAN);
    double r = 0;
    size_t start = i;
    for (; i < s.size(); ++i) {
        int c = std::tolower(static_cast<unsigned char>(s[i]));
        int d = std::isdigit(c) ? c - '0' : (c >= 'a' && c <= 'z') ? c - 'a' + 10 : 99;
        if (d >= radix) break;
        r = r * radix + d;
    }
    if (i == start) return JSValue::number(NAN);
    return JSValue::number(neg ? -r : r);
}

JSValue globalParseFloat(VM& vm, JSValue, const JSValue* args, int argc) {
    std::string s = toString(vm, arg(args, argc, 0));
    size_t b = s.find_first_not_of(" \t\n\r");
    if (b == std::string::npos) return JSValue::number(NAN);
    // 取最长的合法数字前缀
    for (size_t e = s.size(); e > b; --e) {
        double d = stringToNumber(s.substr(b, e - b));
        if (!std::isnan(d) && s.substr(b, e - b).find_first_not_of(" ") != std::string::npos) return JSValue::number(d);
    }
    return JSValue::number(NAN);
}

JSValue globalIsNaN(VM& vm, JSValue, const JSValue* args, int argc) {
    return JSValue::boolean(std::isnan(toNumber(vm, arg(args, argc, 0))));
}

JSValue globalIsFinite(VM& vm, JSValue, const JSValue* args, int argc) {
    return JSValue::boolean(std::isfinite(toNumber(vm, arg(args, argc, 0))));
}

JSValue globalGC(VM& vm, JSValue, const JSValue*, int) {
    vm.heap.collect();
    return JSValue::undefined();
}

}  // namespace

static JSValue objectProtoToStringImpl(VM& vm, JSValue thisV) {
    if (thisV.isUndefined()) return jsString(vm, "[object Undefined]");
    if (thisV.isNull()) return jsString(vm, "[object Null]");
    if (isArray(thisV)) return jsString(vm, "[object Array]");
    if (isFunction(thisV)) return jsString(vm, "[object Function]");
    if (isErrorInstance(vm, thisV)) return jsString(vm, "[object Error]");
    if (isStr(thisV)) return jsString(vm, "[object String]");
    if (thisV.isNumber()) return jsString(vm, "[object Number]");
    if (thisV.isBoolean()) return jsString(vm, "[object Boolean]");
    return jsString(vm, "[object Object]");
}

namespace {
JSValue objectProtoToString(VM& vm, JSValue thisV, const JSValue*, int) { return objectProtoToStringImpl(vm, thisV); }
}  // namespace

void installBuiltins(VM& vm) {
    DeferGC defer(vm.heap);

    // ---- 原型对象与各类对象的初始 Structure ----
    JSObject* objectProto = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()));
    vm.objectPrototype = JSValue::cell(objectProto);
    // 规范中 Function.prototype 本身是一个函数；这里简化为普通对象
    vm.functionPrototype = JSValue::cell(constructEmptyObject(vm));
    vm.functionStructure = Structure::create(vm, vm.functionPrototype, JSType::Function, &JSFunction::s_info);
    vm.arrayPrototype = JSValue::cell(constructEmptyObject(vm));
    vm.arrayStructure = Structure::create(vm, vm.arrayPrototype, JSType::Array, &JSArray::s_info);
    vm.arrayStructure = Structure::indexingTransition(vm, vm.arrayStructure, IndexingType::Contiguous);
    vm.stringPrototype = JSValue::cell(constructEmptyObject(vm));
    vm.numberPrototype = JSValue::cell(constructEmptyObject(vm));
    vm.booleanPrototype = JSValue::cell(constructEmptyObject(vm));
    vm.globalObject = constructEmptyObject(vm);
    JSObject* global = vm.globalObject;

    // ---- Object ----
    JSFunction* objectCtorF = constructor(vm, "Object", objectCtor, vm.objectPrototype);
    method(vm, JSValue::cell(objectCtorF), "keys", objectKeys, 1);
    method(vm, JSValue::cell(objectCtorF), "create", objectCreate, 1);
    method(vm, JSValue::cell(objectCtorF), "getPrototypeOf", objectGetPrototypeOf, 1);
    method(vm, vm.objectPrototype, "toString", objectProtoToString);
    method(vm, vm.objectPrototype, "hasOwnProperty", objectProtoHasOwnProperty, 1);
    method(vm, vm.objectPrototype, "valueOf", objectProtoValueOf);

    // ---- Function ----
    method(vm, vm.functionPrototype, "call", functionProtoCall, 1);
    method(vm, vm.functionPrototype, "apply", functionProtoApply, 2);
    method(vm, vm.functionPrototype, "toString", functionProtoToString);
    global->put(vm, vm.ident("Function"), JSValue::cell(JSFunction::createNative(vm, "Function", objectCtor)), DontEnum);
    asObject(global->get(vm, vm.ident("Function")))->put(vm, vm.ident("prototype"), vm.functionPrototype, DontEnum);

    // ---- Array ----
    JSFunction* arrayCtorF = constructor(vm, "Array", arrayCtor, vm.arrayPrototype);
    method(vm, JSValue::cell(arrayCtorF), "isArray", arrayIsArray, 1);
    JSValue ap = vm.arrayPrototype;
    method(vm, ap, "push", arrayPush, 1);
    method(vm, ap, "pop", arrayPop);
    method(vm, ap, "shift", arrayShift);
    method(vm, ap, "join", arrayJoin, 1);
    method(vm, ap, "toString", arrayToString);
    method(vm, ap, "indexOf", arrayIndexOf, 1);
    method(vm, ap, "slice", arraySlice, 2);
    method(vm, ap, "concat", arrayConcat, 1);
    method(vm, ap, "reverse", arrayReverse);
    method(vm, ap, "forEach", arrayForEach, 1);
    method(vm, ap, "map", arrayMap, 1);
    method(vm, ap, "filter", arrayFilter, 1);
    method(vm, ap, "reduce", arrayReduce, 1);
    method(vm, ap, "sort", arraySort, 1);

    // ---- String ----
    JSFunction* stringCtorF = constructor(vm, "String", stringCtor, vm.stringPrototype);
    method(vm, JSValue::cell(stringCtorF), "fromCharCode", stringFromCharCode, 1);
    JSValue sp = vm.stringPrototype;
    method(vm, sp, "toString", stringProtoToString);
    method(vm, sp, "valueOf", stringProtoToString);
    method(vm, sp, "charAt", stringCharAt, 1);
    method(vm, sp, "charCodeAt", stringCharCodeAt, 1);
    method(vm, sp, "indexOf", stringIndexOf, 1);
    method(vm, sp, "slice", stringSlice, 2);
    method(vm, sp, "substring", stringSubstring, 2);
    method(vm, sp, "split", stringSplit, 1);
    method(vm, sp, "toUpperCase", stringToUpperCase);
    method(vm, sp, "toLowerCase", stringToLowerCase);
    method(vm, sp, "trim", stringTrim);

    // ---- Number / Boolean ----
    constructor(vm, "Number", numberCtor, vm.numberPrototype);
    method(vm, vm.numberPrototype, "toString", numberProtoToString, 1);
    method(vm, vm.numberPrototype, "toFixed", numberToFixed, 1);
    method(vm, vm.numberPrototype, "valueOf", primitiveValueOf);
    constructor(vm, "Boolean", booleanCtor, vm.booleanPrototype);
    method(vm, vm.booleanPrototype, "toString", booleanProtoToString);
    method(vm, vm.booleanPrototype, "valueOf", primitiveValueOf);

    // ---- Math ----
    JSObject* math = constructEmptyObject(vm);
    global->put(vm, vm.ident("Math"), JSValue::cell(math), DontEnum);
    JSValue m = JSValue::cell(math);
    method(vm, m, "abs", math_abs, 1);
    method(vm, m, "floor", math_floor, 1);
    method(vm, m, "ceil", math_ceil, 1);
    method(vm, m, "round", math_round, 1);
    method(vm, m, "sqrt", math_sqrt, 1);
    method(vm, m, "sin", math_sin, 1);
    method(vm, m, "cos", math_cos, 1);
    method(vm, m, "tan", math_tan, 1);
    method(vm, m, "log", math_log, 1);
    method(vm, m, "exp", math_exp, 1);
    method(vm, m, "trunc", math_trunc, 1);
    method(vm, m, "pow", math_pow, 2);
    method(vm, m, "max", math_max, 2);
    method(vm, m, "min", math_min, 2);
    method(vm, m, "random", math_random);
    math->put(vm, vm.ident("PI"), JSValue::number(3.141592653589793), DontEnum);
    math->put(vm, vm.ident("E"), JSValue::number(2.718281828459045), DontEnum);

    // ---- 全局函数与常量 ----
    global->put(vm, vm.ident("NaN"), JSValue::number(NAN), DontEnum);
    global->put(vm, vm.ident("Infinity"), JSValue::number(INFINITY), DontEnum);
    method(vm, JSValue::cell(global), "print", globalPrint);
    method(vm, JSValue::cell(global), "parseInt", globalParseInt, 2);
    method(vm, JSValue::cell(global), "parseFloat", globalParseFloat, 1);
    method(vm, JSValue::cell(global), "isNaN", globalIsNaN, 1);
    method(vm, JSValue::cell(global), "isFinite", globalIsFinite, 1);
    method(vm, JSValue::cell(global), "gc", globalGC);
    JSObject* console = constructEmptyObject(vm);
    global->put(vm, vm.ident("console"), JSValue::cell(console), DontEnum);
    method(vm, JSValue::cell(console), "log", globalPrint);

    installErrorConstructors(vm, global);
}

}  // namespace JSC
