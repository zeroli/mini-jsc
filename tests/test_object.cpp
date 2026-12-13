#include "TestHarness.h"
#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/VM.h"

using namespace JSC;

TEST(structure_transitions_are_shared) {
    VM vm;
    Structure* s0 = vm.nullPrototypeObjectStructure;
    JSObject* a = JSObject::create(vm, s0);
    JSObject* b = JSObject::create(vm, s0);
    a->put(vm, vm.ident("x"), JSValue::int32(1));
    a->put(vm, vm.ident("y"), JSValue::int32(2));
    b->put(vm, vm.ident("x"), JSValue::int32(3));
    b->put(vm, vm.ident("y"), JSValue::int32(4));
    CHECK(a->structure() == b->structure());  // 同样顺序 → 同一 Structure
    CHECK(a->structure()->previous()->previous() == s0);
    CHECK_EQ(s0->transitionCount(), size_t(1));
    JSObject* c = JSObject::create(vm, s0);
    c->put(vm, vm.ident("y"), JSValue::int32(5));
    CHECK(c->structure() != a->structure());  // 不同顺序 → 不同 Structure
    CHECK_EQ(a->structure()->get(vm.ident("y")), 1);
    CHECK_EQ(c->structure()->get(vm.ident("y")), 0);
    CHECK_EQ(b->get(vm, vm.ident("y")).asInt32(), 4);
    CHECK(b->get(vm, vm.ident("z")).isEmpty());
}

TEST(object_inline_and_out_of_line_properties) {
    VM vm;
    JSObject* o = JSObject::create(vm, vm.nullPrototypeObjectStructure);
    for (int i = 0; i < 20; ++i) o->put(vm, vm.ident("p" + std::to_string(i)), JSValue::int32(i * 10));
    CHECK(o->butterfly() != nullptr);
    CHECK(o->butterfly()->propertyCapacity() >= 16u);
    for (int i = 0; i < 20; ++i) CHECK_EQ(o->get(vm, vm.ident("p" + std::to_string(i))).asInt32(), i * 10);
    CHECK_EQ(o->inlineStorage()[3].asInt32(), 30);           // 第 4 个属性在 inline 槽
    CHECK_EQ(o->butterfly()->property(0).asInt32(), 40);     // 第 5 个属性在 butterfly 左翼
    CHECK_EQ(o->ownKeys(vm).size(), size_t(20));
}

TEST(object_delete_goes_dictionary) {
    VM vm;
    JSObject* o = JSObject::create(vm, vm.nullPrototypeObjectStructure);
    o->put(vm, vm.ident("a"), JSValue::int32(1));
    o->put(vm, vm.ident("b"), JSValue::int32(2));
    Structure* before = o->structure();
    o->deleteProperty(vm, vm.ident("a"));
    CHECK(o->structure()->isDictionary());
    CHECK(!before->isDictionary());               // 共享的 Structure 不受影响
    CHECK(o->get(vm, vm.ident("a")).isEmpty());
    CHECK_EQ(o->get(vm, vm.ident("b")).asInt32(), 2);
    o->put(vm, vm.ident("c"), JSValue::int32(3));
    CHECK_EQ(o->get(vm, vm.ident("c")).asInt32(), 3);
}

TEST(object_prototype_chain) {
    VM vm;
    JSObject* proto = JSObject::create(vm, vm.nullPrototypeObjectStructure);
    proto->put(vm, vm.ident("greet"), JSValue::int32(7));
    JSObject* o = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::cell(proto)));
    CHECK(vm.emptyStructureForPrototype(JSValue::cell(proto)) == o->structure());
    CHECK_EQ(o->get(vm, vm.ident("greet")).asInt32(), 7);
    o->put(vm, vm.ident("greet"), JSValue::int32(8));  // 遮蔽
    CHECK_EQ(o->get(vm, vm.ident("greet")).asInt32(), 8);
    CHECK_EQ(proto->get(vm, vm.ident("greet")).asInt32(), 7);
}

TEST(array_butterfly_elements) {
    VM vm;
    JSArray* a = JSArray::create(vm);
    for (int i = 0; i < 100; ++i) a->push(vm, JSValue::int32(i));
    CHECK_EQ(a->length(), 100u);
    JSValue v;
    CHECK(a->getIndex(99, v) && v.asInt32() == 99);
    a->putIndex(vm, 200, JSValue::boolean(true));
    CHECK_EQ(a->length(), 201u);
    CHECK(!a->getIndex(150, v));                    // 空洞
    a->put(vm, vm.ident("5"), JSValue::int32(-5));  // 字符串下标也走索引存储
    CHECK(a->getIndex(5, v) && v.asInt32() == -5);
    a->setLength(vm, 3);
    CHECK_EQ(a->length(), 3u);
    CHECK(!a->getIndex(5, v));
    a->put(vm, vm.ident("name"), JSValue::int32(1));  // 数组也可以有命名属性
    CHECK_EQ(a->ownKeys(vm).size(), size_t(4));
}

TEST(objects_survive_gc_through_structure_and_butterfly) {
    VM vm;
    vm.heap.gcStressInterval = 7;  // 频繁 GC
    JSArray* a = JSArray::create(vm);
    for (int i = 0; i < 300; ++i) {
        JSObject* o = JSObject::create(vm, vm.nullPrototypeObjectStructure);
        o->put(vm, vm.ident("s"), JSValue::cell(JSString::create(vm, "str" + std::to_string(i))));
        for (int k = 0; k < 6; ++k) o->put(vm, vm.ident("k" + std::to_string(k)), JSValue::cell(JSString::create(vm, "v")));
        a->push(vm, JSValue::cell(o));
    }
    vm.heap.collect();
    JSValue v;
    CHECK(a->getIndex(123, v));
    JSValue s = asObject(v)->get(vm, vm.ident("s"));
    CHECK_EQ(asString(s)->value(), std::string("str123"));
    CHECK(asObject(v)->get(vm, vm.ident("k5")).isCell());
}
