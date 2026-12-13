// Baseline JIT（对应 JSC 的 jit/JIT.h、JITOpcodes.cpp、JITArithmetic.cpp ...）。
#pragma once
#include <memory>

#include "jit/JITCode.h"

namespace JSC {

class VM;
class CodeBlock;

// 把 cb 的字节码编译成 Baseline 代码。所有字节码都能编译，不做任何推测。
std::unique_ptr<JITCode> compileBaseline(VM& vm, CodeBlock* cb);

}  // namespace JSC
