// LLInt 解释器测试：通过 VM::evaluate 执行程序，检查完成值、类型转换、全局变量与异常。
#include <cmath>
#include <string>

#include "TestHarness.h"
#include "interpreter/Interpreter.h"
#include "parser/Lexer.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

// 执行并把完成值转成字符串；未捕获异常返回 "throw <值>"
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

TEST(llint_arithmetic) {
    CHECK_EQ(run("1 + 2 * 3;"), std::string("7"));
    CHECK_EQ(run("(1 + 2) * 3 - 4 / 2;"), std::string("7"));
    CHECK_EQ(run("7 % 3;"), std::string("1"));
    CHECK_EQ(run("-7 % 3;"), std::string("-1"));
    CHECK_EQ(run("1 / 0;"), std::string("Infinity"));
    CHECK_EQ(run("0.1 + 0.2;"), std::string("0.30000000000000004"));
    CHECK_EQ(run("2147483647 + 1;"), std::string("2147483648"));  // int32 溢出转 double
    CHECK_EQ(run("1 / (-1 * 0);"), std::string("-Infinity"));     // -0 被正确保留
}

TEST(llint_int32_overflow_keeps_type) {
    VM vm;
    JSValue v = vm.evaluate("2147483647 + 1;");
    CHECK(v.isDouble());
    CHECK(vm.evaluate("40 + 2;").isInt32());
}

TEST(llint_bitwise_and_unary) {
    CHECK_EQ(run("5 & 3;"), std::string("1"));
    CHECK_EQ(run("5 | 3;"), std::string("7"));
    CHECK_EQ(run("5 ^ 3;"), std::string("6"));
    CHECK_EQ(run("1 << 31;"), std::string("-2147483648"));
    CHECK_EQ(run("-1 >>> 0;"), std::string("4294967295"));
    CHECK_EQ(run("-16 >> 2;"), std::string("-4"));
    CHECK_EQ(run("~5;"), std::string("-6"));
    CHECK_EQ(run("!0;"), std::string("true"));
    CHECK_EQ(run("+'42';"), std::string("42"));
    CHECK_EQ(run("-'x';"), std::string("NaN"));
}

TEST(llint_strings_and_conversions) {
    CHECK_EQ(run("'a' + 'b' + 1;"), std::string("ab1"));
    CHECK_EQ(run("1 + 2 + 'x';"), std::string("3x"));
    CHECK_EQ(run("'3' * '4';"), std::string("12"));
    CHECK_EQ(run("'b' > 'a';"), std::string("true"));
    CHECK_EQ(run("'10' < '9';"), std::string("true"));  // 字符串按字典序比较
    CHECK_EQ(run("'10' < 9;"), std::string("false"));   // 混合时按数字比较
    CHECK_EQ(run("typeof 1;"), std::string("number"));
    CHECK_EQ(run("typeof 'x';"), std::string("string"));
    CHECK_EQ(run("typeof null;"), std::string("object"));
    CHECK_EQ(run("typeof undefinedVariable;"), std::string("undefined"));
}

TEST(llint_equality) {
    CHECK_EQ(run("1 == '1';"), std::string("true"));
    CHECK_EQ(run("1 === '1';"), std::string("false"));
    CHECK_EQ(run("null == undefined;"), std::string("true"));
    CHECK_EQ(run("null === undefined;"), std::string("false"));
    CHECK_EQ(run("0 / 0 == 0 / 0;"), std::string("false"));  // NaN 不等于自身
    CHECK_EQ(run("true == 1;"), std::string("true"));
    CHECK_EQ(run("'ab' === 'a' + 'b';"), std::string("true"));  // 比较内容而不是 cell 指针
}

TEST(llint_globals_and_control_flow) {
    CHECK_EQ(run("var s = 0; for (var i = 1; i <= 100; i++) s += i; s;"), std::string("5050"));
    CHECK_EQ(run("var n = 10, a = 0, b = 1; while (n-- > 0) { var t = a + b; a = b; b = t; } a;"), std::string("55"));
    CHECK_EQ(run("var x = 0; do { x++; } while (x < 5); x;"), std::string("5"));
    CHECK_EQ(run("var r = 0; for (var i = 0; i < 10; i++) { if (i == 3) continue; if (i == 6) break; r += i; } r;"),
             std::string("12"));  // 0+1+2+4+5
    CHECK_EQ(run("var x = 5; x > 3 ? 'big' : 'small';"), std::string("big"));
    CHECK_EQ(run("0 || 'd';"), std::string("d"));
    CHECK_EQ(run("1 && 0;"), std::string("0"));
}

TEST(llint_globals_persist_across_evaluations) {
    VM vm;
    run(vm, "var counter = 41;");
    CHECK_EQ(run(vm, "counter + 1;"), std::string("42"));
}

TEST(llint_reference_error) {
    CHECK_EQ(run("missing + 1;"), std::string("throw ReferenceError: missing is not defined"));
}

TEST(llint_try_catch_finally) {
    CHECK_EQ(run("var r; try { throw 1; } catch (e) { r = e + 1; } r;"), std::string("2"));
    CHECK_EQ(run("var r = ''; try { r += 'a'; } finally { r += 'b'; } r;"), std::string("ab"));
    CHECK_EQ(run("var r = ''; try { try { throw 'x'; } finally { r += 'f'; } } catch (e) { r += e; } r;"),
             std::string("fx"));
    CHECK_EQ(run("var r; try { nope; } catch (e) { r = e; } r;"), std::string("ReferenceError: nope is not defined"));
    CHECK_EQ(run("var r = 0; for (var i = 0; i < 3; i++) { try { if (i == 1) break; } finally { r++; } } r;"),
             std::string("2"));
    CHECK_EQ(run("throw 'boom';"), std::string("throw boom"));
}

TEST(llint_syntax_error_propagates) {
    VM vm;
    bool threw = false;
    try {
        vm.evaluate("var = ;");
    } catch (const SyntaxError&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(llint_gc_during_execution_keeps_values_alive) {
    VM vm;
    vm.heap.gcStressInterval = 3;  // 频繁 GC：寄存器文件、常量、全局对象都必须被正确地当作根
    CHECK_EQ(run(vm, "var s = ''; for (var i = 0; i < 200; i++) s = s + 'x'; s;").size(),
             static_cast<size_t>(200));
    CHECK_EQ(run(vm, "var a = 'he', b = 'llo'; a + b;"), std::string("hello"));
    CHECK_EQ(vm.interpreter->usedSlots(), static_cast<size_t>(0));  // 执行完后寄存器文件被弹空
}
