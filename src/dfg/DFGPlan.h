// 优化编译的入口与各个编译阶段（对应 JSC 的 dfg/DFGPlan.cpp、DFGByteCodeParser.cpp 以及 dfg/DFG*Phase.cpp）。
//
// DFG 流水线（第 17 步）：
//   字节码 + 剖析信息 --ByteCodeParser--> CPS 图 --常量折叠--> --局部 CSE--> --DCE--> 可执行图
// FTL 流水线（第 18 步）在此基础上继续：
//   --SSA 转换--> --GVN--> --LICM--> --DCE--> 可执行图（无 OSR entry，OSR exit 需按 exitState 恢复帧）
#pragma once
#include <memory>

namespace JSC {

class VM;
class CodeBlock;
class JITCode;

namespace DFG {

struct Graph;

// 把字节码翻译成 CPS 形式的图；遇到不支持的结构（异常处理器）返回 false
bool parseBytecode(Graph& g);
void constantFolding(VM& vm, Graph& g);
void localCSE(Graph& g);
void deadCodeElimination(Graph& g);

// FTL 阶段（第 18 步）
bool convertToSSA(Graph& g);
void globalValueNumbering(Graph& g);
void loopInvariantCodeMotion(Graph& g);

}  // namespace DFG

// 编译失败返回 nullptr（调用者会记住失败，不再重试）
std::unique_ptr<JITCode> compileDFG(VM& vm, CodeBlock* cb);
std::unique_ptr<JITCode> compileFTL(VM& vm, CodeBlock* cb);

}  // namespace JSC
