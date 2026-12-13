// 第 20 步：shell 依赖的 Heap::forEachLiveCell —— 枚举存活 CodeBlock 及其层级。
#include <string>

#include "TestHarness.h"
#include "bytecode/CodeBlock.h"
#include "runtime/VM.h"

using namespace JSC;

TEST(shell_enumerates_code_blocks_with_tiers) {
    VM vm;
    vm.options.baselineThreshold = 0;
    vm.options.dfgThreshold = 50;
    vm.options.ftlThreshold = 50;
    vm.evaluate("function hot(a) { return a + 1; } function cold() { return 0; }"
                "for (var i = 0; i < 5000; i++) hot(i); cold();");
    JITType hot = JITType::InterpreterThunk, cold = JITType::FTLJIT;
    bool sawProgram = false;
    vm.heap.forEachLiveCell([&](JSCell* c) {
        if (c->classInfo() != &CodeBlock::s_info) return;
        auto* cb = static_cast<CodeBlock*>(c);
        if (cb->name() == "hot") hot = cb->jitType();
        if (cb->name() == "cold") cold = cb->jitType();
        if (cb->name() == "<program>") sawProgram = true;
    });
    CHECK(sawProgram);
    CHECK(hot == JITType::FTLJIT);
    CHECK(cold != JITType::FTLJIT && cold != JITType::DFGJIT);
}
