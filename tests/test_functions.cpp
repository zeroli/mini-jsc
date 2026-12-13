// 第 11 步：函数调用、递归、闭包、参数补齐、跨帧异常、栈溢出、C++→JS 调用。
#include <string>

#include "TestHarness.h"
#include "bytecode/BytecodeGenerator.h"
#include "bytecode/Opcodes.h"
#include "heap/Heap.h"
#include "interpreter/Interpreter.h"
#include "parser/Parser.h"
#include "runtime/JSFunction.h"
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

TEST(functions_basic_calls_and_recursion) {
    CHECK_EQ(run("function add(a, b) { return a + b; } add(2, 3);"), std::string("5"));
    CHECK_EQ(run("function f() {} f();"), std::string("undefined"));
    CHECK_EQ(run("function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); } fib(20);"), std::string("6765"));
    CHECK_EQ(run("var sq = function (x) { return x * x; }; sq(9);"), std::string("81"));
    CHECK_EQ(run("typeof function () {};"), std::string("function"));
}

TEST(functions_arity_fixup_and_extra_args) {
    CHECK_EQ(run("function f(a, b, c) { return c; } f(1);"), std::string("undefined"));
    CHECK_EQ(run("function f(a, b, c) { return a + b; } f(1, 2, 3, 4, 5);"), std::string("3"));
    // 参数补齐后下移的帧仍能正常返回并继续使用调用者的寄存器
    CHECK_EQ(run("function g(a, b, c, d) { return d === undefined; } var x = 7; g(1) && x === 7;"),
             std::string("true"));
}

TEST(functions_closures_counter) {
    CHECK_EQ(run("function counter() { var n = 0; return function () { n = n + 1; return n; }; }"
                 "var c = counter(); c(); c(); c();"),
             std::string("3"));
    // 两次调用外层函数得到彼此独立的作用域对象
    CHECK_EQ(run("function counter() { var n = 0; return function () { return ++n; }; }"
                 "var a = counter(), b = counter(); a(); a(); b();"),
             std::string("1"));
    // 被捕获的参数
    CHECK_EQ(run("function adder(x) { return function (y) { return x + y; }; } adder(10)(5);"), std::string("15"));
}

TEST(functions_nested_closures_depth) {
    CHECK_EQ(run("function a() { var x = 1; return function b() { var y = 2;"
                 "  return function c() { x = x + 10; return x + y; }; }; }"
                 "var c = a()(); c(); c();"),
             std::string("23"));
    // 中间层没有自己的作用域对象，深度计算仍正确
    CHECK_EQ(run("function a(x) { return function () { return function () { return x; }; }; } a(42)()();"),
             std::string("42"));
}

TEST(functions_named_function_expression_self_reference) {
    CHECK_EQ(run("var f = function fact(n) { return n <= 1 ? 1 : n * fact(n - 1); }; f(5);"), std::string("120"));
    CHECK_EQ(run("var f = function g() { return typeof g; }; f();"), std::string("function"));
}

TEST(functions_exceptions_unwind_across_frames) {
    CHECK_EQ(run("function thrower() { throw 'boom'; } function mid() { thrower(); return 1; }"
                 "var r; try { mid(); } catch (e) { r = e; } r;"),
             std::string("boom"));
    CHECK_EQ(run("function f() { try { throw 1; } catch (e) { return e + 1; } } f();"), std::string("2"));
    CHECK_EQ(run("function f() { throw 'x'; } f();"), std::string("throw x"));
    CHECK_EQ(run("var o = {}; o.f();"), std::string("throw TypeError: undefined is not a function"));
    // 异常后寄存器文件恢复，VM 可继续使用
    VM vm;
    CHECK_EQ(run(vm, "function f() { throw 'e'; } f();"), std::string("throw e"));
    CHECK_EQ(run(vm, "function g(a) { return a * 2; } g(21);"), std::string("42"));
    CHECK_EQ(vm.interpreter->usedSlots(), static_cast<size_t>(0));
}

TEST(functions_stack_overflow_is_range_error) {
    VM vm;
    CHECK_EQ(run(vm, "function r(n) { return r(n + 1) + 1; } r(0);"),
             std::string("throw RangeError: Maximum call stack size exceeded"));
    CHECK_EQ(run(vm, "function r(n) { return n == 0 ? 0 : r(n - 1) + 1; } r(1000);"), std::string("1000"));
}

TEST(functions_closures_survive_gc) {
    VM vm;
    run(vm, "function mk(i) { var s = 'v' + i; return function () { return s; }; }"
            "var fs = []; for (var i = 0; i < 200; i++) fs[i] = mk(i);");
    vm.heap.collect();
    CHECK_EQ(run(vm, "var t = ''; for (var i = 0; i < 200; i += 50) t = t + fs[i](); t;"),
             std::string("v0v50v100v150"));
}

static JSValue nativeDouble(VM&, JSValue, const JSValue* args, int argc) {
    return JSValue::number(argc > 0 ? args[0].asNumber() * 2 : 0);
}

TEST(functions_native_and_cpp_to_js_calls) {
    VM vm;
    vm.globalObject->put(vm, vm.ident("twice"), JSValue::cell(JSFunction::createNative(vm, "twice", nativeDouble)));
    CHECK_EQ(run(vm, "twice(21);"), std::string("42"));
    run(vm, "function add(a, b) { return a + b; }");
    JSValue add = vm.globalObject->get(vm, vm.ident("add"));
    JSValue r = vm.call(add, JSValue::undefined(), {JSValue::int32(40), JSValue::int32(2)});
    CHECK_EQ(toString(vm, r), std::string("42"));
}

TEST(functions_bytecode_uses_registers_for_uncaptured_vars) {
    auto ast = parse("function f(a) { var t = a; return function () { return a; }; }");
    auto cb = BytecodeGenerator::generate(*ast->functions[0]);
    std::string d = dumpBytecode(*cb);
    CHECK(cb->needsLexicalEnvironment);
    CHECK_EQ(cb->numClosureVars, 1);  // 只有 a 被捕获，t 仍在寄存器里
    CHECK(d.find("create_lexical_environment") != std::string::npos);
    CHECK(d.find("put_closure_var") != std::string::npos);
}
