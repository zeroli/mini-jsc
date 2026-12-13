// JITCode：某一层编译器产出的可执行代码（对应 JSC 的 jit/JITCode.h）。
//
// 真正的 JSC 里 JITCode 持有一段机器码；本项目为了可移植、可调试，各层“机器码”分别是：
//   Baseline：预解码的指令数组 + 每条指令的处理函数指针（≈ 模板 JIT 生成的代码序列）
//   DFG/FTL ：优化后的 IR 节点序列，由一个紧凑的执行器直接运行（≈ 寄存器分配后的机器码）
// 但调用约定与 JSC 一致：所有层共享同一个调用帧布局，因此可以在任意层之间来回切换（OSR）。
#pragma once
#include <string>

#include "runtime/JSValue.h"

namespace JSC {

class VM;
class SlotVisitor;
enum class JITType : uint8_t;

class JITCode {
public:
    explicit JITCode(JITType t) : m_type(t) {}
    virtual ~JITCode() = default;
    JITType type() const { return m_type; }

    // 在已经建好的调用帧 fp 上执行。bytecodeOffset 为 0 表示从函数入口开始，
    // 否则是 OSR entry：从某个循环头（loop_hint）中途进入，帧里已经有低层算出的局部变量。
    // 本帧里没有被捕获的 JS 异常以 JSException 抛出（此时本帧已经“死亡”）。
    virtual JSValue execute(VM& vm, JSValue* fp, int bytecodeOffset) = 0;
    virtual bool canEnterAt(int bytecodeOffset) const { return bytecodeOffset == 0; }
    // 编译产物里引用的 GC 对象（常量、Structure ...）
    virtual void visitChildren(SlotVisitor&) {}
    // 反汇编/IR 转储（mjsc --dump-jit）
    virtual std::string dump() const { return {}; }

private:
    JITType m_type;
};

}  // namespace JSC
