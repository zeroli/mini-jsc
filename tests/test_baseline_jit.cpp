// 第 16 步：Baseline JIT。
#include <string>

#include "JITCorpus.h"
#include "TestHarness.h"
#include "bytecode/CodeBlock.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"

using namespace JSC;

static void forceBaseline(VM& vm) {
    vm.options.baselineThreshold = 0;  // 第一次进入就编译
    vm.options.useDFG = false;
    vm.options.useFTL = false;
}

TEST(baseline_matches_llint_on_corpus) {
    for (const auto& src : JITCorpus::programs()) {
        std::string expected = JITCorpus::runLLIntOnly(src);
        CHECK(expected.rfind("throw SyntaxError", 0) != 0);
        std::string actual = JITCorpus::runWith(src, forceBaseline);
        if (expected != actual) std::printf("    program: %s\n", src.c_str());
        CHECK_EQ(actual, expected);
    }
}

TEST(baseline_tier_up_and_dump) {
    VM vm;
    vm.options.logTierUp = true;
    vm.options.baselineThreshold = 60;
    vm.options.useDFG = false;
    vm.evaluate("function f(a) { return a + 1; } for (var i = 0; i < 10; i++) f(i);");
    CodeBlock* cb = asFunction(vm.globalObject->get(vm, vm.ident("f")))->executable()->codeBlock(vm);
    CHECK(cb->jitType() == JITType::BaselineJIT);
    CHECK(cb->baselineCode() != nullptr);
    CHECK(cb->baselineCode()->dump().find("bc#0 enter") != std::string::npos);
    bool found = false;
    for (auto& s : vm.tierUpLog) found |= s == "tier-up: f LLInt -> Baseline";
    CHECK(found);
}

TEST(baseline_osr_entry_from_loop) {
    VM vm;
    vm.options.logTierUp = true;
    vm.options.baselineThreshold = 100;
    vm.options.useDFG = false;
    // 只调用一次的函数：靠循环回边计数在循环中途切换到 Baseline
    CHECK_EQ(toString(vm, vm.evaluate("function once() { var s = 0; for (var i = 0; i < 1000; i++) s += i; return s; } once();")),
             std::string("499500"));
    bool osr = false;
    for (auto& s : vm.tierUpLog) osr |= s.find("osr-entry: once") == 0;
    CHECK(osr);
}

TEST(baseline_stack_overflow_is_range_error) {
    CHECK_EQ(JITCorpus::runWith("function r(n) { return r(n + 1) + 1; } r(0);", forceBaseline),
             std::string("throw RangeError: Maximum call stack size exceeded"));
    CHECK_EQ(JITCorpus::runWith("function r(n) { return n == 0 ? 0 : r(n - 1) + 1; } r(1000);", forceBaseline),
             std::string("1000"));
}

TEST(baseline_gc_stress) {
    std::string src = "function P(i) { this.v = [i, {w: i}]; } var s = 0;"
                      "for (var i = 0; i < 300; i++) { var p = new P(i); s += p.v[1].w; } s;";
    CHECK_EQ(JITCorpus::runWith(src, [](VM& vm) { forceBaseline(vm); vm.heap.gcStressInterval = 13; }),
             std::string("44850"));
}
