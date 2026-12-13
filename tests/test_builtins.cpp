// 第 14 步：内置对象（Object / Function / Array / String / Number / Math / 全局函数）。
#include <string>

#include "TestHarness.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

static std::string run(const std::string& src) {
    VM vm;
    try {
        return toString(vm, vm.evaluate(src));
    } catch (const JSException&) {
        return "throw " + toString(vm, vm.exception);
    }
}

TEST(builtins_array_methods) {
    CHECK_EQ(run("var a = [1,2,3]; a.push(4); a.join('-');"), std::string("1-2-3-4"));
    CHECK_EQ(run("[1,2,3].map(function(x){return x*2;}).join();"), std::string("2,4,6"));
    CHECK_EQ(run("[1,2,3,4].filter(function(x){return x%2==0;}).join();"), std::string("2,4"));
    CHECK_EQ(run("[1,2,3,4].reduce(function(a,b){return a+b;}, 0);"), std::string("10"));
    CHECK_EQ(run("[3,1,2].sort().join();"), std::string("1,2,3"));
    CHECK_EQ(run("[1,2,3].indexOf(3);"), std::string("2"));
    CHECK_EQ(run("[1,2,3].slice(1).concat([9]).reverse().join();"), std::string("9,3,2"));
    CHECK_EQ(run("Array.isArray([]) && !Array.isArray({});"), std::string("true"));
}

TEST(builtins_string_methods) {
    CHECK_EQ(run("'hello'.charAt(1) + 'abc'.toUpperCase();"), std::string("eABC"));
    CHECK_EQ(run("'a,b,c'.split(',').length;"), std::string("3"));
    CHECK_EQ(run("'  x '.trim() + 'hello'.slice(1,3) + 'hello'.indexOf('l');"), std::string("xel2"));
    CHECK_EQ(run("String.fromCharCode(65, 66) + 'A'.charCodeAt(0);"), std::string("AB65"));
}

TEST(builtins_number_math_globals) {
    CHECK_EQ(run("(255).toString(16) + (1.005).toFixed(1);"), std::string("ff1.0"));
    CHECK_EQ(run("Math.max(1, 5, 3) + Math.floor(2.7) + Math.abs(-1);"), std::string("8"));
    CHECK_EQ(run("parseInt('42px') + parseFloat('1.5');"), std::string("43.5"));
    CHECK_EQ(run("isNaN(NaN) && !isFinite(Infinity);"), std::string("true"));
}

TEST(builtins_object_and_function) {
    CHECK_EQ(run("Object.keys({a:1, b:2}).join();"), std::string("a,b"));
    CHECK_EQ(run("var p = {x: 7}; var o = Object.create(p); o.x + (Object.getPrototypeOf(o) === p);"),
             std::string("8"));
    CHECK_EQ(run("({a:1}).hasOwnProperty('a') + '' + ({}).toString();"), std::string("true[object Object]"));
    CHECK_EQ(run("function f(a, b) { return this.v + a + b; } f.call({v:1}, 2, 3) + f.apply({v:1}, [2, 3]);"),
             std::string("12"));
}

TEST(builtins_print_hook) {
    VM vm;
    std::string out;
    vm.printHook = [&](const std::string& s) { out += s + "\n"; };
    vm.evaluate("print('a', 1); console.log('b');");
    CHECK_EQ(out, std::string("a 1\nb\n"));
}

TEST(builtins_gc_during_callbacks) {
    VM vm;
    vm.heap.gcStressInterval = 7;
    CHECK_EQ(toString(vm, vm.evaluate("var r = [1,2,3,4,5].map(function(x){ return {v: x * x}; });"
                                      "r.map(function(o){ return o.v; }).join();")),
             std::string("1,4,9,16,25"));
}
