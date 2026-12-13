// 第 15 步：值剖析（ValueProfile/ArithProfile/ArrayProfile）与执行计数器。
#include <string>

#include "TestHarness.h"
#include "bytecode/CodeBlock.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

static CodeBlock* codeBlockOf(VM& vm, const char* fn) {
    JSValue f = vm.globalObject->get(vm, vm.ident(fn));
    return asFunction(f)->executable()->codeBlock(vm);
}

// 找到函数里第一条 opcode 为 op 的指令的 Metadata
static Metadata* findMetadata(CodeBlock* cb, OpcodeID op) {
    const auto& ins = cb->unlinked().instructions;
    for (size_t pc = 0; pc < ins.size();) {
        const OpcodeInfo& info = opcodeInfo(static_cast<OpcodeID>(ins[pc]));
        if (static_cast<OpcodeID>(ins[pc]) == op) {
            for (int i = 0; info.format[i]; ++i)
                if (info.format[i] == 'm') return &cb->metadata(ins[pc + 1 + i]);
        }
        pc += info.length;
    }
    return nullptr;
}

TEST(speculation_from_value) {
    VM vm;
    CHECK_EQ(speculationFromValue(JSValue::int32(1)), SpecInt32);
    CHECK_EQ(speculationFromValue(JSValue::number(1.5)), SpecDouble);
    CHECK_EQ(speculationFromValue(JSValue::undefined()), SpecOther);
    CHECK_EQ(speculationToString(SpecInt32 | SpecString), std::string("Int32|String"));
    CHECK(isSpeculated(SpecInt32, SpecNumber));
    CHECK(!isSpeculated(SpecNone, SpecNumber));
}

TEST(arith_profile_records_operand_types) {
    VM vm;
    vm.evaluate("function f(a, b) { return a + b; } f(1, 2); f(3, 4);");
    Metadata* md = findMetadata(codeBlockOf(vm, "f"), OpcodeID::op_add);
    CHECK(md != nullptr);
    CHECK_EQ(md->lhsType, SpecInt32);
    CHECK_EQ(md->resultType, SpecInt32);
    CHECK(!md->didOverflow());
    // int32 相加溢出 → 结果出现 Double，DFG 就不会再推测 int32 加法
    vm.evaluate("f(2147483647, 1);");
    CHECK(md->didOverflow());
    vm.evaluate("f('x', 1);");
    CHECK_EQ(md->lhsType, SpecInt32 | SpecString);
}

TEST(value_profile_records_results) {
    VM vm;
    vm.evaluate("function g(o) { return o.x; } g({x: 1}); g({x: 2.5});"
                "function h(a, i) { return a[i]; } h([1,2,3], 0);");
    CHECK_EQ(findMetadata(codeBlockOf(vm, "g"), OpcodeID::op_get_by_id)->resultType, SpecInt32 | SpecDouble);
    Metadata* md = findMetadata(codeBlockOf(vm, "h"), OpcodeID::op_get_by_val);
    CHECK_EQ(md->lhsType, SpecArray);
    CHECK_EQ(md->rhsType, SpecInt32);
    CHECK(codeBlockOf(vm, "h")->dumpProfile().find("get_by_val lhs=Array rhs=Int32 result=Int32") != std::string::npos);
}

TEST(call_result_profile) {
    VM vm;
    vm.evaluate("function one() { return 1; } function k() { return one(); } k();");
    CHECK_EQ(findMetadata(codeBlockOf(vm, "k"), OpcodeID::op_call)->resultType, SpecInt32);
}

TEST(execution_counter_triggers_tier_up) {
    VM vm;
    vm.options.logTierUp = true;
    vm.options.baselineThreshold = 100;
    // 入口权重 15：调用 7 次 = 105 ≥ 100
    vm.evaluate("function f() { return 1; } for (var i = 0; i < 6; i++) f();");
    CHECK_EQ(codeBlockOf(vm, "f")->callCount, 6u);
    bool found = false;
    for (auto& s : vm.tierUpLog) found |= s == "tier-up: f LLInt -> Baseline";
    CHECK(!found);
    vm.evaluate("f();");
    for (auto& s : vm.tierUpLog) found |= s == "tier-up: f LLInt -> Baseline";
    CHECK(found);
    // 循环回边也计数：一个长循环本身就能让函数升级
    vm.evaluate("function loop() { var s = 0; for (var j = 0; j < 200; j++) s += j; return s; } loop();");
    found = false;
    for (auto& s : vm.tierUpLog) found |= s == "tier-up: loop LLInt -> Baseline";
    CHECK(found);
}
