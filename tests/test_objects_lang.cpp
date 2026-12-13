// 语言层面的对象/数组/属性访问测试（解释器执行 new_object/new_array/get_by_*/put_by_*/del_by_*）。
#include <string>

#include "TestHarness.h"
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

TEST(objects_literals_and_named_properties) {
    CHECK_EQ(run("var o = {x: 1, y: 2}; o.x + o.y;"), std::string("3"));
    CHECK_EQ(run("var o = {}; o.a = 'A'; o.b = 'B'; o.a + o.b;"), std::string("AB"));
    CHECK_EQ(run("var o = {x: 1}; o.x = 5; o.x;"), std::string("5"));
    CHECK_EQ(run("var o = {}; o.missing;"), std::string("undefined"));
    CHECK_EQ(run("var o = {n: 1}; o.n += 10; o.n++; ++o.n; o.n;"), std::string("13"));
    CHECK_EQ(run("var o = {in: {deep: 'yes'}}; o.in.deep;"), std::string("yes"));  // 关键字作属性名
}

TEST(objects_computed_access) {
    CHECK_EQ(run("var o = {}; var k = 'key'; o[k] = 7; o.key;"), std::string("7"));
    CHECK_EQ(run("var o = {ab: 3}; o['a' + 'b'];"), std::string("3"));
    CHECK_EQ(run("var o = {}; o[1] = 'one'; o['1'];"), std::string("one"));  // 数字键与字符串键等价
    CHECK_EQ(run("var o = {}; o[true] = 1; o['true'];"), std::string("1"));
}

TEST(objects_arrays) {
    CHECK_EQ(run("var a = [1, 2, 3]; a[0] + a[1] + a[2];"), std::string("6"));
    CHECK_EQ(run("var a = [1, 2, 3]; a.length;"), std::string("3"));
    CHECK_EQ(run("var a = []; a[5] = 1; a.length;"), std::string("6"));
    CHECK_EQ(run("var a = [1, 2, 3]; a.length = 1; a;"), std::string("1"));
    CHECK_EQ(run("var a = [1, [2, 3]]; a[1][0];"), std::string("2"));
    CHECK_EQ(run("[1, 2] + '';"), std::string("1,2"));
    CHECK_EQ(run("var a = []; a[3];"), std::string("undefined"));
    CHECK_EQ(run("var a = []; for (var i = 0; i < 100; i++) a[i] = i * i; a[99];"), std::string("9801"));
    CHECK_EQ(run("var a = [1]; a.length = -1;"), std::string("throw RangeError: Invalid array length"));
}

TEST(objects_strings_are_indexable) {
    CHECK_EQ(run("'hello'.length;"), std::string("5"));
    CHECK_EQ(run("'hello'[1];"), std::string("e"));
    CHECK_EQ(run("var s = 'abc'; s[s.length - 1];"), std::string("c"));
    CHECK_EQ(run("'abc'[10];"), std::string("undefined"));
}

TEST(objects_delete) {
    CHECK_EQ(run("var o = {a: 1, b: 2}; delete o.a; o.a;"), std::string("undefined"));
    CHECK_EQ(run("var o = {a: 1, b: 2}; delete o.a; o.b;"), std::string("2"));
    CHECK_EQ(run("var o = {a: 1}; delete o['a'];"), std::string("true"));
    CHECK_EQ(run("var a = [1, 2]; delete a[0]; a[0];"), std::string("undefined"));
    CHECK_EQ(run("var a = [1, 2]; delete a.length;"), std::string("false"));
}

TEST(objects_type_errors_on_null_and_undefined) {
    CHECK_EQ(run("var u; u.x;"), std::string("throw TypeError: Cannot read property 'x' of undefined"));
    CHECK_EQ(run("null.x = 1;"), std::string("throw TypeError: Cannot set property 'x' of null"));
    CHECK_EQ(run("var r; try { var u; u[0]; } catch (e) { r = 'caught'; } r;"), std::string("caught"));
    CHECK_EQ(run("var n = 5; n.foo = 1; n.foo;"), std::string("undefined"));  // 原始值上的写入被忽略
}

TEST(objects_share_structures) {
    VM vm;
    vm.evaluate("var p = {x: 1, y: 2}; var q = {x: 3, y: 4};");
    JSObject* p = asObject(vm.globalObject->get(vm, vm.ident("p")));
    JSObject* q = asObject(vm.globalObject->get(vm, vm.ident("q")));
    CHECK(p->structure() == q->structure());  // 相同的属性添加顺序 → 相同的隐藏类
    vm.evaluate("var r = {y: 1, x: 2};");
    JSObject* r = asObject(vm.globalObject->get(vm, vm.ident("r")));
    CHECK(p->structure() != r->structure());
}

TEST(objects_survive_gc_stress) {
    VM vm;
    vm.heap.gcStressInterval = 5;
    CHECK_EQ(run(vm, "var list = []; for (var i = 0; i < 300; i++) list[i] = {v: i, s: 'n' + i}; "
                     "var t = 0; for (var i = 0; i < 300; i++) t += list[i].v; t + list[299].s;"),
             std::string("44850n299"));
}
