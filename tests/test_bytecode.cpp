// 字节码生成器测试：检查寄存器分配、跳转、调用帧布局、异常处理表。
#include <string>

#include "TestHarness.h"
#include "bytecode/BytecodeGenerator.h"
#include "parser/Parser.h"

using namespace JSC;

static std::shared_ptr<FunctionNode> g_keep;  // 保持 AST 存活（UnlinkedCodeBlock 引用其中的函数节点）

static std::shared_ptr<UnlinkedCodeBlock> compileProgram(const std::string& src) {
    g_keep = parse(src);
    return BytecodeGenerator::generate(*g_keep);
}

// 编译程序中第一个函数声明
static std::shared_ptr<UnlinkedCodeBlock> compileFirstFunction(const std::string& src) {
    g_keep = parse(src);
    return BytecodeGenerator::generate(*g_keep->functions.at(0));
}

static bool contains(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

static int countOf(const UnlinkedCodeBlock& cb, OpcodeID op) {
    int n = 0;
    for (size_t pc = 0; pc < cb.instructions.size(); pc += opcodeInfo(static_cast<OpcodeID>(cb.instructions[pc])).length)
        if (cb.instructions[pc] == static_cast<int32_t>(op)) ++n;
    return n;
}

TEST(bytecode_program_globals_and_completion) {
    auto cb = compileProgram("var x = 1 + 2; x;");
    std::string d = dumpBytecode(*cb);
    CHECK(cb->isProgram);
    CHECK(contains(d, "put_global id0(x)"));
    CHECK(contains(d, "get_global loc0, id0(x)"));  // 表达式语句写入完成值寄存器 loc0
    CHECK(contains(d, "end loc0"));
    CHECK_EQ(cb->constants.size(), static_cast<size_t>(2));  // 常量 1、2 去重存放
}

TEST(bytecode_params_and_locals) {
    auto cb = compileFirstFunction("function f(a, b) { var c = a + b; return c * 2; }");
    std::string d = dumpBytecode(*cb);
    CHECK_EQ(cb->numParameters, 3);  // this + a + b
    CHECK_EQ(cb->numVars, 1);
    CHECK(contains(d, "add loc0, arg0, arg1"));  // 直接写入变量 c 的寄存器
    CHECK(contains(d, "mul loc1, loc0, k0(2)"));
    CHECK(contains(d, "ret loc1"));
}

TEST(bytecode_loop_has_hint_and_backedge) {
    auto cb = compileFirstFunction("function f(a) { var s = 0; for (var i = 0; i < a; i++) { s += i; } return s; }");
    std::string d = dumpBytecode(*cb);
    CHECK_EQ(countOf(*cb, OpcodeID::op_loop_hint), 1);
    CHECK(contains(d, "[   7] loop_hint"));
    CHECK(contains(d, "jmp ->7"));        // 回边跳回循环头
    CHECK(contains(d, "jfalse loc2, ->27"));  // 条件不满足跳出循环
    CHECK(contains(d, "add loc0, loc0, loc1"));
}

TEST(bytecode_call_frame_layout) {
    auto cb = compileFirstFunction("function f(o) { return o.g(1, 2); }");
    std::string d = dumpBytecode(*cb);
    // 新帧基址 loc9：this = 基址+5 = loc4，参数 = loc3、loc2（参数直接算进被调用者帧）
    CHECK(contains(d, "mov loc4, arg0"));
    CHECK(contains(d, "get_by_id loc1, loc4, id0(g)"));
    CHECK(contains(d, "mov loc3, k0(1)"));
    CHECK(contains(d, "mov loc2, k1(2)"));
    CHECK(contains(d, "call loc0, loc1, 3, loc9"));
    CHECK_EQ(cb->numCalleeLocals, 10);
}

TEST(bytecode_try_catch_finally_handlers) {
    auto cb = compileFirstFunction("function f() { try { g(); } catch (e) { return e; } finally { h(); } }");
    // finally 被内联到：try 正常出口、catch 中 return 之前、catch 正常出口、异常路径
    CHECK_EQ(countOf(*cb, OpcodeID::op_catch_), 2);
    CHECK_EQ(countOf(*cb, OpcodeID::op_throw_), 1);
    CHECK_EQ(cb->handlers.size(), static_cast<size_t>(3));
    // 内层（catch）处理器排在前面，查找时取第一个匹配项
    CHECK_EQ(cb->handlers[0].start, 1);
    CHECK_EQ(cb->handlers[0].target, 29);
    CHECK_EQ(cb->handlers[1].target, 67);
    CHECK_EQ(cb->handlers[2].start, 29);
    // return 之前内联的 finally 不受 finally 处理器自身保护
    CHECK_EQ(cb->handlers[2].end, 37);
}

TEST(bytecode_logical_and_conditional_use_jumps) {
    auto cb = compileFirstFunction("function f(a, b) { return a && b ? 1 : 2; }");
    CHECK(countOf(*cb, OpcodeID::op_jfalse) >= 2);
    CHECK_EQ(countOf(*cb, OpcodeID::op_jmp), 1);
}

TEST(bytecode_function_decl_hoisting_and_typeof_global) {
    auto cb = compileProgram("var t = typeof zz; function g() {}");
    std::string d = dumpBytecode(*cb);
    CHECK(contains(d, "[   1] new_func"));  // 函数声明在入口处提升
    CHECK(contains(d, "try_get_global"));  // typeof 未声明的全局不抛 ReferenceError
}

TEST(bytecode_illegal_break_is_syntax_error) {
    bool threw = false;
    try {
        compileFirstFunction("function f() { break; }");
    } catch (const SyntaxError&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(bytecode_line_table) {
    auto cb = compileFirstFunction("function f(a) {\n  var b = a;\n  return b + 1;\n}");
    CHECK(cb->lineForOffset(0) == 1);
    int last = static_cast<int>(cb->instructions.size()) - 2;
    CHECK(cb->lineForOffset(last - 6) >= 2);
}

