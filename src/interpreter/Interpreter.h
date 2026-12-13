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

    // ---- 供 JIT 代码使用的入口（第 16 步）----
    // 执行一个已建好帧头的入口帧：有 JIT 代码就跑最高层的代码，否则进 LLInt
    JSValue executeFrame(JSValue* fp);
    // JIT 代码执行 call/construct 指令：在 fp + frameOffset 处建帧并调用（会递归 C++ 栈，
    // 与 JSC 的 JIT 代码使用机器栈一样，受 kMaxNativeCallDepth 限制）
    JSValue callFromJIT(JSValue* fp, CodeBlock* cb, JSValue callee, int argc, int frameOffset, bool isConstruct);
    void setStackPointer(JSValue* sp) { m_sp = sp; }
    JSValue* registerFileBegin() { return begin(); }
    // 分层编译：执行计数器累加，必要时编译下一层。返回 true 表示 cb 现在有了更高层的代码
    bool checkTierUp(CodeBlock* cb, int weight);
    static constexpr int kMaxNativeCallDepth = 3000;

private:
    JSValue run(JSValue* fp);
    // 参数不足时把新帧整体下移、补 undefined（arity fixup），返回调整后的帧指针
    JSValue* arityFixup(JSValue* newFp, int argc, CodeBlock* calleeCB);
    JSValue* begin() { return m_registers.data(); }
    const JSValue* end() const { return m_registers.data() + m_registers.size(); }
    JSValue* end() { return m_registers.data() + m_registers.size(); }

    VM& m_vm;
    std::vector<JSValue> m_registers;
    JSValue* m_sp;
    size_t m_rootId;
    int m_nativeDepth = 0;
};

// 异常第一次经过某帧时，为 Error 对象记录源码行号（各层共用）
void annotateExceptionLine(VM& vm, CodeBlock* cb, int bytecodeOffset);
CodeBlock* codeBlockOfFrame(JSValue* fp);

}  // namespace JSC
