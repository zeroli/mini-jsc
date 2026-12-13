// 第 17 步：DFG 优化编译器。
#include <string>

#include "JITCorpus.h"
#include "TestHarness.h"
#include "bytecode/CodeBlock.h"
#include "dfg/DFGJITCode.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"

using namespace JSC;

// 立刻升级：几乎没有剖析信息，节点大多是通用模式
static void forceDFGEarly(VM& vm) {
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 1;
    vm.options.useFTL = false;
}
// 先在 Baseline 里收集一段剖析信息再升级：推测模式、CheckStructure、OSR exit 都会出现
static void forceDFGProfiled(VM& vm) {
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 120;
    vm.options.useFTL = false;
}

static CodeBlock* codeBlockOf(VM& vm, const char* name) {
    return asFunction(vm.globalObject->get(vm, vm.ident(name)))->executable()->codeBlock(vm);
}
static bool logContains(VM& vm, const std::string& prefix) {
    for (auto& s : vm.tierUpLog)
        if (s.rfind(prefix, 0) == 0) return true;
    return false;
}

TEST(dfg_matches_llint_on_corpus) {
    for (const auto& src : JITCorpus::programs()) {
        std::string expected = JITCorpus::runLLIntOnly(src);
        for (auto cfg : {forceDFGEarly, forceDFGProfiled}) {
            std::string actual = JITCorpus::runWith(src, cfg);
            if (expected != actual) std::printf("    program: %s\n", src.c_str());
            CHECK_EQ(actual, expected);
        }
    }
}

TEST(dfg_tier_up_and_speculation) {
    VM vm;
    forceDFGProfiled(vm);
    vm.options.logTierUp = true;
    vm.evaluate("function f(a, b) { return a * b + 1; } var s = 0; for (var i = 0; i < 300; i++) s = f(i, 3);");
    CodeBlock* cb = codeBlockOf(vm, "f");
    CHECK(cb->jitType() == JITType::DFGJIT);
    CHECK(logContains(vm, "tier-up: f Baseline -> DFG"));
    std::string ir = cb->optimizedCode()->dump();
    CHECK(ir.find("ArithMul<Int32>") != std::string::npos);
    CHECK(ir.find("ArithAdd<Int32>") != std::string::npos);
    CHECK_EQ(toString(vm, vm.evaluate("s")), std::string("898"));
}

TEST(dfg_osr_exit_on_overflow_and_jettison) {
    VM vm;
    forceDFGProfiled(vm);
    vm.options.logTierUp = true;
    vm.options.maxOSRExits = 3;
    // 先只见过 int32，升级后传入会溢出的值：每次都 OSR exit，超过上限后代码被作废
    vm.evaluate("function f(a) { return a + 1; } for (var i = 0; i < 300; i++) f(i);");
    CodeBlock* cb = codeBlockOf(vm, "f");
    CHECK(cb->jitType() == JITType::DFGJIT);
    CHECK_EQ(toString(vm, vm.evaluate("var r = 0; for (var i = 0; i < 5; i++) r = f(2147483647); r;")),
             std::string("2147483648"));
    CHECK(logContains(vm, "osr-exit: f at bc#"));
    CHECK(logContains(vm, "jettison: f DFG"));
    CHECK(cb->jettisonCount >= 1u);
    // 重新收集剖析信息（这次见过 double 结果）后再次编译，不再是 Int32 模式
    vm.evaluate("for (var i = 0; i < 300; i++) f(i + 0.5);");
    CHECK(cb->jitType() == JITType::DFGJIT);
    CHECK(cb->optimizedCode()->dump().find("ArithAdd<Int32>") == std::string::npos);
}

TEST(dfg_check_structure_cse) {
    VM vm;
    forceDFGProfiled(vm);
    vm.evaluate("function len(p) { return p.x * p.x + p.y * p.y; } var s = 0;"
                "for (var i = 0; i < 300; i++) s += len({x: i, y: 2});");
    CodeBlock* cb = codeBlockOf(vm, "len");
    auto* code = static_cast<OptimizedJITCode*>(cb->optimizedCode());
    CHECK(code != nullptr);
    // 4 次属性读：去重后只剩 1 个 CheckStructure、2 个 GetByOffset
    CHECK_EQ(code->graph.countLive(DFG::NodeOp::CheckStructure), 1);
    CHECK_EQ(code->graph.countLive(DFG::NodeOp::GetByOffset), 2);
    CHECK(code->graph.stats.cseEliminated >= 4);
    // 形状不同：CheckStructure 失败 → OSR exit，结果依然正确
    CHECK_EQ(toString(vm, vm.evaluate("len({y: 4, x: 3})")), std::string("25"));
}

TEST(dfg_constant_folding_and_osr_entry) {
    VM vm;
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 200;
    vm.options.useFTL = false;
    vm.options.logTierUp = true;
    // 只调用一次的函数：在循环中途 OSR entry 进入 DFG 代码
    CHECK_EQ(toString(vm, vm.evaluate("function once() { var s = 0; for (var i = 0; i < 1000; i++) s = s + (2 * 3 + 1); return s; } once();")),
             std::string("7000"));
    CodeBlock* cb = codeBlockOf(vm, "once");
    auto* code = static_cast<OptimizedJITCode*>(cb->optimizedCode());
    CHECK(code != nullptr);
    CHECK(code->graph.stats.constantsFolded >= 2);
    CHECK(logContains(vm, "osr-entry: once"));
}

TEST(dfg_refuses_exception_handlers) {
    VM vm;
    forceDFGEarly(vm);
    vm.options.logTierUp = true;
    CHECK_EQ(toString(vm, vm.evaluate("function t(x) { try { if (x > 5) throw x; return x; } catch (e) { return -e; } }"
                                      "var s = 0; for (var i = 0; i < 10; i++) s += t(i); s;")),
             std::string("-15"));
    CHECK(codeBlockOf(vm, "t")->dfgCompileFailed);
    CHECK(logContains(vm, "dfg-compile-failed: t"));
}

TEST(dfg_gc_stress) {
    std::string src = "function P(i) { this.v = [i, {w: i}]; } function get(p) { return p.v[1].w; } var s = 0;"
                      "for (var i = 0; i < 300; i++) { var p = new P(i); s += get(p); } s;";
    CHECK_EQ(JITCorpus::runWith(src, [](VM& vm) { forceDFGProfiled(vm); vm.heap.gcStressInterval = 13; }),
             std::string("44850"));
}
