// 第 18 步：FTL 优化编译器（SSA、GVN、LICM、带值恢复的 OSR exit）。
#include <string>

#include "JITCorpus.h"
#include "TestHarness.h"
#include "bytecode/CodeBlock.h"
#include "dfg/DFGJITCode.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"

using namespace JSC;

// 很快升到 FTL：Baseline 立刻编译，DFG 与 FTL 的阈值都很低
static void forceFTLEarly(VM& vm) {
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 1;
    vm.options.ftlThreshold = 1;
}
// 剖析一段时间后再逐层升级
static void forceFTLProfiled(VM& vm) {
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 100;
    vm.options.ftlThreshold = 100;
}

static CodeBlock* codeBlockOf(VM& vm, const char* name) {
    return asFunction(vm.globalObject->get(vm, vm.ident(name)))->executable()->codeBlock(vm);
}
static OptimizedJITCode* ftlCodeOf(VM& vm, const char* name) {
    CodeBlock* cb = codeBlockOf(vm, name);
    if (cb->jitType() != JITType::FTLJIT) return nullptr;
    return static_cast<OptimizedJITCode*>(cb->optimizedCode());
}
static bool logContains(VM& vm, const std::string& prefix) {
    for (auto& s : vm.tierUpLog)
        if (s.rfind(prefix, 0) == 0) return true;
    return false;
}

TEST(ftl_matches_llint_on_corpus) {
    for (const auto& src : JITCorpus::programs()) {
        std::string expected = JITCorpus::runLLIntOnly(src);
        for (auto cfg : {forceFTLEarly, forceFTLProfiled}) {
            std::string actual = JITCorpus::runWith(src, cfg);
            if (expected != actual) std::printf("    program: %s\n", src.c_str());
            CHECK_EQ(actual, expected);
        }
    }
}

TEST(ftl_tier_up_ssa_form) {
    VM vm;
    forceFTLProfiled(vm);
    vm.options.logTierUp = true;
    vm.evaluate("function sum(n) { var s = 0; for (var i = 0; i < n; i++) s = s + i; return s; }"
                "var r = 0; for (var k = 0; k < 40; k++) r = sum(100);");
    OptimizedJITCode* code = ftlCodeOf(vm, "sum");
    CHECK(code != nullptr);
    CHECK(logContains(vm, "tier-up: sum DFG -> FTL"));
    CHECK(code->graph.ssa);
    CHECK(!code->canEnterAt(4));  // FTL 没有 OSR entry
    // SSA 后不再有 SetLocal（没有调用），循环变量 s、i 通过 Phi 流动
    CHECK_EQ(code->graph.countLive(DFG::NodeOp::SetLocal), 0);
    CHECK(code->graph.countLive(DFG::NodeOp::Phi) >= 2);
    CHECK(code->graph.stats.phisCreated >= 2);
    CHECK_EQ(toString(vm, vm.evaluate("sum(1000)")), std::string("499500"));
}

TEST(ftl_licm_hoists_invariant) {
    VM vm;
    forceFTLProfiled(vm);
    // a * b 与循环无关：应被外提到循环前置块
    vm.evaluate("function f(a, b, n) { var s = 0; for (var i = 0; i < n; i++) s = s + a * b; return s; }"
                "var r = 0; for (var k = 0; k < 40; k++) r = f(3, 4, 50);");
    OptimizedJITCode* code = ftlCodeOf(vm, "f");
    CHECK(code != nullptr);
    CHECK(code->graph.stats.licmHoisted >= 1);
    CHECK_EQ(toString(vm, vm.evaluate("f(3, 4, 10) + f(2, 5, 0)")), std::string("120"));
}

TEST(ftl_gvn_across_blocks) {
    VM vm;
    forceFTLProfiled(vm);
    // x * y 在入口块算过，分支里再算一次：GVN 沿支配树合并
    vm.evaluate("function g(x, y, c) { var t = x * y; if (c) return x * y + t; return t; }"
                "var r = 0; for (var k = 0; k < 60; k++) r = g(k, 2, k % 2);");
    OptimizedJITCode* code = ftlCodeOf(vm, "g");
    CHECK(code != nullptr);
    CHECK(code->graph.stats.gvnEliminated >= 1);
    CHECK_EQ(toString(vm, vm.evaluate("g(5, 6, 1) + g(5, 6, 0)")), std::string("90"));
}

TEST(ftl_osr_exit_restores_ssa_values) {
    VM vm;
    forceFTLProfiled(vm);
    vm.options.logTierUp = true;
    // 循环中途 int32 溢出：FTL 必须把 s、i 等 SSA 值写回帧，Baseline 才能从这里继续
    vm.evaluate("function acc(n, step) { var s = 0; for (var i = 0; i < n; i++) s = s + step; return s; }"
                "var r = 0; for (var k = 0; k < 40; k++) r = acc(50, 2);");
    CodeBlock* cb = codeBlockOf(vm, "acc");
    CHECK(cb->jitType() == JITType::FTLJIT);
    CHECK_EQ(toString(vm, vm.evaluate("acc(3, 1073741824)")), std::string("3221225472"));
    CHECK(logContains(vm, "osr-exit: acc"));
    CHECK_EQ(toString(vm, vm.evaluate("acc(4, 1)")), std::string("4"));
}

TEST(ftl_calls_and_closures) {
    std::string src = "function inner(a, b) { return a + b; }"
                      "function outer(n) { var s = 0; for (var i = 0; i < n; i++) { s = inner(s, i); } return s; }"
                      "function mk() { var c = 0; return function(v) { c += v; return c; }; }"
                      "var k = mk(); var t = 0; for (var j = 0; j < 200; j++) { t = outer(20) + k(1); } t;";
    CHECK_EQ(JITCorpus::runWith(src, forceFTLProfiled), JITCorpus::runLLIntOnly(src));
}

TEST(ftl_gc_stress) {
    std::string src = "function mkp(i) { return {v: [i, {w: i}]}; } function get(n) { var s = 0;"
                      "for (var i = 0; i < n; i++) { var p = mkp(i); s += p.v[1].w; } return s; }"
                      "var r = 0; for (var k = 0; k < 30; k++) r = get(300); r;";
    CHECK_EQ(JITCorpus::runWith(src, [](VM& vm) { forceFTLProfiled(vm); vm.heap.gcStressInterval = 17; }),
             std::string("44850"));
}
