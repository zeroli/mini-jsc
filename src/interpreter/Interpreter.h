// Interpreter：LLInt（Low Level Interpreter）的 C++ 版本（对应 JSC 的 llint/LowLevelInterpreter.asm
// 与 interpreter/Interpreter.cpp）。
//
// 真正的 JSC LLInt 用 offlineasm 写成，直接操作机器栈；这里用一个 switch 分派循环模拟，
// 但保留其关键设计：
//   - 寄存器文件（register file）是一块连续的 JSValue 数组，调用帧在其中向低地址增长；
//   - fp[r] 直接寻址：r<0 是局部，r>=0 是帧头/this/参数（见 Opcodes.h 的 VirtualRegister）；
//   - JS→JS 调用（第 11 步）不递归 C++ 栈：只切换 fp/pc；
//   - 快速路径内联在循环里，慢路径调用 runtime/Operations 中的函数。
#pragma once
#include <vector>

#include "runtime/JSValue.h"

namespace JSC {

class VM;
class CodeBlock;

class Interpreter {
public:
    explicit Interpreter(VM& vm);
    ~Interpreter();
    Interpreter(const Interpreter&) = delete;
    Interpreter& operator=(const Interpreter&) = delete;

    // 以 this=undefined 执行一个程序级 CodeBlock，返回完成值。
    // JS 异常以 JSException 抛出，异常值在 vm.exception 中。
    JSValue executeProgram(CodeBlock* cb);
    // 从 C++ 调用函数（原生或 JS）：在 m_sp 之下建一个入口帧再进入 run()
    JSValue callFunction(JSValue callee, JSValue thisValue, const JSValue* args, int argc);

    static constexpr size_t kRegisterFileSlots = 1 << 20;  // 8MB
    // 当前使用中的最低槽位（GC 从这里扫描到寄存器文件顶部）
    const JSValue* stackPointer() const { return m_sp; }
    size_t usedSlots() const { return static_cast<size_t>(end() - m_sp); }

private:
    JSValue run(JSValue* fp);
    // 执行计数器累加并在达到阈值时触发分层编译（第 15 步）
    void checkTierUp(CodeBlock* cb, int weight);
    JSValue* begin() { return m_registers.data(); }
    const JSValue* end() const { return m_registers.data() + m_registers.size(); }
    JSValue* end() { return m_registers.data() + m_registers.size(); }

    VM& m_vm;
    std::vector<JSValue> m_registers;
    JSValue* m_sp;
    size_t m_rootId;
};

}  // namespace JSC
