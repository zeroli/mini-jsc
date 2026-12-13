// 第 12 步：new / prototype / constructor / instanceof / in / 方法调用的 this。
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

TEST(construct_sets_this_and_prototype) {
    CHECK_EQ(run("function P(x, y) { this.x = x; this.y = y; } var p = new P(1, 2); p.x + p.y;"), std::string("3"));
    CHECK_EQ(run("function P() {} P.prototype.hello = function () { return 'hi ' + this.n; };"
                 "var p = new P(); p.n = 'bob'; p.hello();"),
             std::string("hi bob"));
    CHECK_EQ(run("function P() {} var p = new P(); p.constructor === P;"), std::string("true"));
}

TEST(construct_return_value_rules) {
    // 返回对象则替换 this，返回原始值则忽略
    CHECK_EQ(run("function F() { this.a = 1; return {a: 2}; } new F().a;"), std::string("2"));
    CHECK_EQ(run("function F() { this.a = 1; return 5; } new F().a;"), std::string("1"));
    CHECK_EQ(run("var x = 3; new x();"), std::string("throw TypeError: 3 is not a constructor"));
}

TEST(construct_shares_structure_via_prototype) {
    // 同一构造函数创建的对象经过相同的 Structure 转换链，方法调用会命中原型 IC
    CHECK_EQ(run("function V(x) { this.x = x; } V.prototype.get = function () { return this.x; };"
                 "var s = 0; for (var i = 0; i < 100; i++) s += new V(i).get(); s;"),
             std::string("4950"));
}

TEST(instanceof_walks_prototype_chain) {
    CHECK_EQ(run("function A() {} var a = new A(); a instanceof A;"), std::string("true"));
    CHECK_EQ(run("function A() {} function B() {} new A() instanceof B;"), std::string("false"));
    // 手工搭原型链实现“继承”
    CHECK_EQ(run("function A() {} function B() {} B.prototype = new A(); var b = new B();"
                 "(b instanceof B) && (b instanceof A);"),
             std::string("true"));
    CHECK_EQ(run("1 instanceof Object;"), std::string("throw ReferenceError: Object is not defined"));
    CHECK_EQ(run("({}) instanceof 1;"), std::string("throw TypeError: Right-hand side of 'instanceof' is not callable"));
}

TEST(in_operator) {
    CHECK_EQ(run("var o = {a: 1}; ('a' in o) + ',' + ('b' in o);"), std::string("true,false"));
    CHECK_EQ(run("function P() {} P.prototype.m = 1; 'm' in new P();"), std::string("true"));
    CHECK_EQ(run("var a = [1, 2]; (0 in a) + ',' + (2 in a) + ',' + ('length' in a);"), std::string("true,false,true"));
    CHECK_EQ(run("'x' in 5;"), std::string("throw TypeError: Cannot use 'in' operator to search for 'x' in 5"));
}

TEST(method_call_this) {
    CHECK_EQ(run("var o = {v: 7, get: function () { return this.v; }}; o.get();"), std::string("7"));
    CHECK_EQ(run("var o = {v: 7, get: function () { return this.v; }}; o['get']();"), std::string("7"));
    CHECK_EQ(run("var o = {v: 7, get: function () { return this; }}; var g = o.get; g();"), std::string("undefined"));
}
