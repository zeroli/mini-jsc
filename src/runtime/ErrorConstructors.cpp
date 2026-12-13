#include "runtime/ErrorConstructors.h"

#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

static const char* const kNames[kNumErrorTypes] = {"Error",       "TypeError", "RangeError", "ReferenceError",
                                                    "SyntaxError", "EvalError", "URIError"};

const char* errorTypeName(ErrorType t) { return kNames[static_cast<int>(t)]; }

static JSObject* newErrorObject(VM& vm, JSObject* proto, JSValue message) {
    JSObject* o = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::cell(proto)));
    if (!message.isUndefined() && !message.isEmpty()) {
        JSValue m = message.isCell() && message.asCell()->isString() ? message : jsString(vm, toString(vm, message));
        o->put(vm, vm.ident("message"), m, DontEnum);
    }
    return o;
}

// new TypeError(msg) / TypeError(msg)：两种调用方式结果相同。
// 构造调用时 op_construct 已按 TypeError.prototype 创建好 this，直接在它上面初始化。
template <int K>
static JSValue errorConstructor(VM& vm, JSValue thisValue, const JSValue* args, int argc) {
    JSObject* proto = vm.errorPrototypes[K];
    JSValue message = argc > 0 ? args[0] : JSValue::undefined();
    if (isObject(thisValue) && asObject(thisValue)->prototype() == JSValue::cell(proto)) {
        if (!message.isUndefined())
            asObject(thisValue)->put(vm, vm.ident("message"), jsString(vm, toString(vm, message)), DontEnum);
        return thisValue;
    }
    return JSValue::cell(newErrorObject(vm, proto, message));
}

// Error.prototype.toString
static JSValue errorProtoToString(VM& vm, JSValue thisValue, const JSValue*, int) {
    if (!isObject(thisValue)) throwError(vm, "TypeError", "Error.prototype.toString called on non-object");
    JSValue n = getById(vm, thisValue, vm.ident("name"));
    JSValue m = getById(vm, thisValue, vm.ident("message"));
    std::string name = n.isUndefined() ? "Error" : toString(vm, n);
    std::string msg = m.isUndefined() ? "" : toString(vm, m);
    if (name.empty()) return jsString(vm, msg);
    if (msg.empty()) return jsString(vm, name);
    return jsString(vm, name + ": " + msg);
}

using NativeCtor = JSValue (*)(VM&, JSValue, const JSValue*, int);
static const NativeCtor kCtors[kNumErrorTypes] = {errorConstructor<0>, errorConstructor<1>, errorConstructor<2>,
                                                  errorConstructor<3>, errorConstructor<4>, errorConstructor<5>,
                                                  errorConstructor<6>};

void installErrorConstructors(VM& vm, JSObject* global) {
    for (int k = 0; k < kNumErrorTypes; ++k) {
        // NativeError.prototype 的原型是 Error.prototype；Error.prototype 的原型是 Object.prototype
        JSValue parent = k == 0 ? vm.objectPrototype : JSValue::cell(vm.errorPrototypes[0]);
        JSObject* proto = JSObject::create(vm, vm.emptyStructureForPrototype(parent));
        vm.errorPrototypes[k] = proto;
        proto->put(vm, vm.ident("name"), jsString(vm, kNames[k]), DontEnum);
        proto->put(vm, vm.ident("message"), jsString(vm, ""), DontEnum);
        if (k == 0)
            proto->put(vm, vm.ident("toString"),
                       JSValue::cell(JSFunction::createNative(vm, "toString", errorProtoToString)), DontEnum);
        JSFunction* ctor = JSFunction::createNative(vm, kNames[k], kCtors[k], 1);
        ctor->put(vm, vm.ident("prototype"), JSValue::cell(proto), DontEnum);
        proto->put(vm, vm.ident("constructor"), JSValue::cell(ctor), DontEnum);
        global->put(vm, vm.ident(kNames[k]), JSValue::cell(ctor), DontEnum);
    }
}

JSObject* createError(VM& vm, const std::string& kind, const std::string& message) {
    for (int k = 0; k < kNumErrorTypes; ++k)
        if (kind == kNames[k]) return newErrorObject(vm, vm.errorPrototypes[k], jsString(vm, message));
    JSObject* o = newErrorObject(vm, vm.errorPrototypes[0], jsString(vm, message));
    o->put(vm, vm.ident("name"), jsString(vm, kind), DontEnum);
    return o;
}

bool isErrorInstance(VM& vm, JSValue v) {
    if (!isObject(v)) return false;
    JSValue target = JSValue::cell(vm.errorPrototypes[0]);
    for (JSValue p = asObject(v)->prototype(); isObject(p); p = asObject(p)->prototype())
        if (p == target) return true;
    return false;
}

}  // namespace JSC
