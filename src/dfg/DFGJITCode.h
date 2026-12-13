// DFG/FTL 共用的可执行代码：持有优化后的图，由一个紧凑的执行器运行
// （对应 JSC 的 dfg/DFGJITCode.h、ftl/FTLJITCode.h 以及 OSR exit 机制 dfg/DFGOSRExit*.cpp）。
//
// 执行模型：
//   - 每个节点的值放在 values[节点下标]（≈ 寄存器分配后的机器寄存器/溢出槽），
//     values 注册为 GC 根（MarkedArgumentBuffer），因为它在 C++ 堆上；
//   - 推测失败（类型不符、int32 溢出、structure 不同）时 OSR exit：
//       1. （FTL）按节点的 exitState 把 SSA 值写回调用帧；
//       2. 计数，超过 maxOSRExits 则作废（jettison）这份代码，等待用新剖析信息重新编译；
//       3. 从节点的起源字节码开始，交给 Baseline 代码继续执行同一帧。
#pragma once
#include "dfg/DFGGraph.h"
#include "jit/JITCode.h"

namespace JSC {

class OptimizedJITCode final : public JITCode {
public:
    explicit OptimizedJITCode(JITType t) : JITCode(t) {}

    DFG::Graph graph;

    JSValue execute(VM& vm, JSValue* fp, int bytecodeOffset) override;
    bool canEnterAt(int bytecodeOffset) const override;
    void visitChildren(SlotVisitor& v) override { graph.visitChildren(v); }
    std::string dump() const override;
};

}  // namespace JSC
