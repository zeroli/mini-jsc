// 第 13 步：Error 对象、NativeError 构造函数、引擎内部错误、ToPrimitive。
#include <string>

#include "TestHarness.h"
#include "runtime/ErrorConstructors.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

static std::string run(VM& vm, const std::string& src) {
    try {
        return toString(vm, vm.evaluate(src));
    } catch (const JSException&) {
        std::string s = "throw " + toString(vm, vm.exception);
        vm.exception = JSValue::empty();
        return s;
    }
}

static std::string run(const std::string& src) {
    VM vm;
    return run(vm, src);
}

TEST(errors_constructors_and_to_string) {
    CHECK_EQ(run("var e = new Error('bad'); e.message;"), std::string("bad"));
    CHECK_EQ(run("'' + new TypeError('nope');"), std::string("TypeError: nope"));
    CHECK_EQ(run("'' + RangeError('r');"), std::string("RangeError: r"));  // 不用 new 也可以
    CHECK_EQ(run("'' + new Error();"), std::string("Error"));
    CHECK_EQ(run("new TypeError('x') instanceof Error;"), std::string("true"));
    CHECK_EQ(run("new TypeError('x') instanceof RangeError;"), std::string("false"));
    CHECK_EQ(run("var e = new ReferenceError('q'); e.name;"), std::string("ReferenceError"));
    CHECK_EQ(run("TypeError.prototype.constructor === TypeError;"), std::string("true"));
}

TEST(errors_thrown_by_engine_are_error_objects) {
    CHECK_EQ(run("try { undefinedVar; } catch (e) { (e instanceof ReferenceError) + ':' + e.message; }"),
             std::string("true:undefinedVar is not defined"));
    CHECK_EQ(run("try { null.x; } catch (e) { e.name; }"), std::string("TypeError"));
    CHECK_EQ(run("try { var a = []; a.length = -1; } catch (e) { e instanceof RangeError; }"), std::string("true"));
    CHECK_EQ(run("null.x;"), std::string("throw TypeError: Cannot read property 'x' of null"));
}

TEST(errors_user_subclass_via_prototype) {
    CHECK_EQ(run("function MyErr(m) { this.message = m; }"
                 "MyErr.prototype = new Error(); MyErr.prototype.name = 'MyErr';"
                 "try { throw new MyErr('oops'); } catch (e) { (e instanceof Error) + ' ' + e; }"),
             std::string("true MyErr: oops"));
}

TEST(errors_record_line_number) {
    CHECK_EQ(run("var x = 1;\nvar y = 2;\ntry {\n  null.f;\n} catch (e) { e.line; }"), std::string("4"));
    CHECK_EQ(run("function f() {\n  throw new Error('a');\n}\ntry { f(); } catch (e) { e.line; }"), std::string("2"));
}

TEST(to_primitive_calls_user_methods) {
    CHECK_EQ(run("var o = {valueOf: function () { return 41; }}; o + 1;"), std::string("42"));
    CHECK_EQ(run("var o = {toString: function () { return 'T'; }}; 'x' + o;"), std::string("xT"));
    CHECK_EQ(run("var o = {valueOf: function () { return 5; }}; o * 2;"), std::string("10"));
    CHECK_EQ(run("var o = {valueOf: function () { return 3; }}; o == 3;"), std::string("true"));
    CHECK_EQ(run("var o = {toString: function () { throw 'inner'; }}; '' + o;"), std::string("throw inner"));
}

TEST(errors_created_from_cpp) {
    VM vm;
    JSObject* e = createError(vm, "InternalError", "boom");
    CHECK(isErrorInstance(vm, JSValue::cell(e)));
    CHECK_EQ(toString(vm, JSValue::cell(e)), std::string("InternalError: boom"));
}
