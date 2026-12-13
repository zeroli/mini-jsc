// 第 19 步：分代 GC（粘性标记位 + 写屏障 + 记忆集）。
#include <string>

#include "JITCorpus.h"
#include "TestHarness.h"
#include "heap/Heap.h"
#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

// 写屏障：老对象存入新对象后进入记忆集，Eden GC 时新对象因此存活
TEST(gen_write_barrier_keeps_young_object_alive) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    MarkedArgumentBuffer roots(vm.heap);
    roots.append(JSValue::cell(JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()))));
    vm.heap.collect(CollectionScope::Full);  // 对象晋升为老对象（已标记）
    JSObject* old = asObject(roots[0]);
    CHECK(vm.heap.isMarked(old));
    CHECK(!vm.heap.isRemembered(old));
    old->put(vm, vm.ident("x"), JSValue::cell(JSString::create(vm, "young")));
    CHECK(vm.heap.isRemembered(old));
    vm.heap.collect(CollectionScope::Eden);
    CHECK_EQ(vm.heap.rememberedSetSize(), 0u);
    CHECK_EQ(toString(vm, old->get(vm, vm.ident("x"))), std::string("young"));
    CHECK(vm.heap.isMarked(old->get(vm, vm.ident("x")).asCell()));
}

// 老对象存入老对象、新对象存入任何对象都不需要记录
TEST(gen_barrier_filters_uninteresting_stores) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    MarkedArgumentBuffer roots(vm.heap);
    roots.append(JSValue::cell(JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()))));
    roots.append(JSValue::cell(JSString::create(vm, "old")));
    vm.heap.collect(CollectionScope::Full);
    JSObject* young = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()));
    roots.append(JSValue::cell(young));
    young->put(vm, vm.ident("a"), JSValue::cell(JSString::create(vm, "y")));
    CHECK(!vm.heap.isRemembered(young));
    vm.heap.writeBarrier(asObject(roots[0]), roots[1]);
    CHECK(!vm.heap.isRemembered(asObject(roots[0])));
}

// Eden GC 只回收新生代：老对象即使已不可达也要等 Full GC
TEST(gen_eden_reclaims_only_young) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    vm.heap.collect(CollectionScope::Full);
    size_t base = vm.heap.liveCellCount();
    {
        MarkedArgumentBuffer roots(vm.heap);
        for (int i = 0; i < 10; ++i) roots.append(JSValue::cell(JSString::create(vm, "o")));
        vm.heap.collect(CollectionScope::Full);
    }
    for (int i = 0; i < 20; ++i) JSString::create(vm, "garbage");
    size_t edenBefore = vm.heap.stats().edenCollections;
    vm.heap.collect(CollectionScope::Eden);
    CHECK_EQ(vm.heap.stats().edenCollections, edenBefore + 1);
    CHECK_EQ(vm.heap.liveCellCount(), base + 10);  // 20 个新垃圾被回收，10 个老对象仍在
    vm.heap.collect(CollectionScope::Full);
    CHECK_EQ(vm.heap.liveCellCount(), base);
}

// 自动 GC 默认走 Eden；关闭分代后全部是 Full
TEST(gen_policy_eden_vs_full) {
    std::string src = "var a = []; for (var i = 0; i < 2000; i++) { a.push({v: i}); } a.length";
    size_t eden = 0, full = 0;
    {
        VM vm;
        vm.heap.gcStressInterval = 50;
        CHECK_EQ(toString(vm, vm.evaluate(src)), std::string("2000"));
        eden = vm.heap.stats().edenCollections;
        CHECK(eden > 0);
    }
    {
        VM vm;
        vm.heap.generational = false;
        vm.heap.gcStressInterval = 50;
        CHECK_EQ(toString(vm, vm.evaluate(src)), std::string("2000"));
        full = vm.heap.stats().fullCollections;
        CHECK_EQ(vm.heap.stats().edenCollections, 0u);
        CHECK(full > 0);
    }
}

// 全部差分程序在“频繁 Eden GC + 校验器”下结果与 LLInt 一致，且没有漏掉的写屏障
TEST(gen_corpus_under_eden_stress_with_verifier) {
    for (const auto& src : JITCorpus::programs()) {
        std::string expected = JITCorpus::runLLIntOnly(src);
        VM vm;
        vm.options.baselineThreshold = 0;
        vm.options.dfgThreshold = 20;
        vm.options.ftlThreshold = 20;
        vm.heap.gcStressInterval = 11;
        vm.heap.verifyMarking = true;
        std::string got;
        try {
            got = toString(vm, vm.evaluate(src));
        } catch (const JSException&) {
            got = "throw " + toString(vm, vm.exception);
        }
        CHECK_EQ(got, expected);
        CHECK_EQ(vm.heap.verifierViolations, 0u);
    }
}

// 校验器本身能发现漏掉的写屏障：绕过屏障直接写入
TEST(gen_verifier_detects_missing_barrier) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    MarkedArgumentBuffer roots(vm.heap);
    JSObject* o = JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null()));
    roots.append(JSValue::cell(o));
    o->put(vm, vm.ident("x"), JSValue::undefined());
    vm.heap.collect(CollectionScope::Full);
    bool saved = vm.heap.generational;
    vm.heap.generational = false;  // 临时关闭：屏障不记录
    o->put(vm, vm.ident("x"), JSValue::cell(JSString::create(vm, "lost")));
    vm.heap.generational = saved;
    vm.heap.verifyMarking = true;
    vm.heap.collect(CollectionScope::Eden);
    CHECK(vm.heap.verifierViolations > 0);
}
