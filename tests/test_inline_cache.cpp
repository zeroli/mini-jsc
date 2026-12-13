// 内联缓存测试：命中率、自身/原型/转换三种缓存，以及形状变化后的正确性。
#include <string>

#include "TestHarness.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

static std::string str(VM& vm, JSValue v) { return toString(vm, v); }

TEST(ic_monomorphic_get_hits) {
    VM vm;
    vm.evaluate("var o = {a: 1, b: 2};");
    auto before = vm.icStats;
    vm.evaluate("var s = 0; for (var i = 0; i < 1000; i++) s += o.b;");
    // 循环中的 o.b：第一次未命中，之后 999 次命中
    CHECK(vm.icStats.hits - before.hits >= 999);
    CHECK(vm.icStats.misses - before.misses <= 2);
    CHECK_EQ(str(vm, vm.evaluate("s;")), std::string("2000"));
}

TEST(ic_put_transition_cache) {
    VM vm;
    // 同一条 put_by_id（o.x = i）在循环里给不同的新对象添加属性：缓存的是 Structure 转换
    vm.evaluate("var list = []; for (var i = 0; i < 100; i++) { var o = {}; o.x = i; o.y = i * 2; list[i] = o; }");
    CHECK(vm.icStats.hits >= 190);
    CHECK_EQ(str(vm, vm.evaluate("list[42].x + list[42].y;")), std::string("126"));
    JSObject* a = asObject(vm.evaluate("list[0];"));
    JSObject* b = asObject(vm.evaluate("list[99];"));
    CHECK(a->structure() == b->structure());
}

TEST(ic_polymorphic_sites_stay_correct) {
    VM vm;
    // 两种形状交替出现：单态缓存会反复失效，但结果必须正确
    CHECK_EQ(str(vm, vm.evaluate("var p = {x: 1}; var q = {y: 0, x: 10}; var s = 0;"
                                 "for (var i = 0; i < 10; i++) { var t = i % 2 ? p : q; s += t.x; } s;")),
             std::string("55"));
}

TEST(ic_prototype_hit_and_invalidation) {
    VM vm;
    // 在 C++ 中构造原型关系（语言层的 new/prototype 在第 12 步）
    JSObject* proto = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()));
    proto->put(vm, vm.ident("greet"), jsString(vm, "hi"));
    JSObject* obj = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::cell(proto)));
    vm.globalObject->put(vm, vm.ident("obj"), JSValue::cell(obj));
    vm.globalObject->put(vm, vm.ident("proto"), JSValue::cell(proto));

    auto h0 = vm.icStats.hits;
    CHECK_EQ(str(vm, vm.evaluate("var r = ''; for (var i = 0; i < 50; i++) r = obj.greet; r;")), std::string("hi"));
    CHECK(vm.icStats.hits - h0 >= 49);  // 原型缓存命中

    // 原型上的属性被修改：holder 的 structure 未变，缓存仍读同一槽位，读到新值
    CHECK_EQ(str(vm, vm.evaluate("proto.greet = 'hello'; obj.greet;")), std::string("hello"));
    // 对象自身遮蔽（shadow）该属性：对象 structure 改变 → 缓存失效 → 读到自身属性
    CHECK_EQ(str(vm, vm.evaluate("obj.greet = 'own'; var r2; for (var i = 0; i < 3; i++) r2 = obj.greet; r2;")),
             std::string("own"));
}

TEST(ic_dictionary_objects_not_cached) {
    VM vm;
    CHECK_EQ(str(vm, vm.evaluate("var o = {a: 1, b: 2}; delete o.a; var s = 0;"
                                 "for (var i = 0; i < 5; i++) { o.c = i; s += o.b + o.c; } s;")),
             std::string("20"));
}

TEST(ic_survives_gc) {
    VM vm;
    vm.heap.gcStressInterval = 7;
    CHECK_EQ(str(vm, vm.evaluate("var t = 0; for (var i = 0; i < 200; i++) { var o = {k: i}; o.m = 1; t += o.k + o.m; } t;")),
             std::string("20100"));
}
