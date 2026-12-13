// DFG/FTL 图执行器 + OSR exit + compileDFG（对应 JSC 的 dfg/DFGSpeculativeJIT*.cpp、DFGOSRExit*.cpp、DFGPlan.cpp）。
#include "dfg/DFGJITCode.h"

#include <cmath>
#include <cstdint>
#include <string>

#include "bytecode/CodeBlock.h"
#include "bytecode/InlineCache.h"
#include "dfg/DFGPlan.h"
#include "heap/Heap.h"
#include "interpreter/Interpreter.h"
#include "runtime/CommonSlowPaths.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

using DFG::BasicBlock;
using DFG::Graph;
using DFG::NodeOp;
using DFG::SpecMode;

namespace {

bool fitsInt32(int64_t r) { return r >= INT32_MIN && r <= INT32_MAX; }

}  // namespace

JSValue OptimizedJITCode::execute(VM& vm, JSValue* fp, int bytecodeOffset) {
    Interpreter& interp = *vm.interpreter;
    CodeBlock* cb = graph.codeBlock;
    int block = 0;
    if (bytecodeOffset == 0) {
        // 函数入口：完成 op_enter 的工作
        JSValue* low = fp - cb->numCalleeLocals();
        if (low < interp.registerFileBegin()) throwError(vm, "RangeError", "Maximum call stack size exceeded");
        for (JSValue* p = low; p < fp; ++p) *p = JSValue::undefined();
        interp.setStackPointer(low);
        cb->callCount++;
        // DFG → FTL：编译好的 FTL 代码从下一次调用起生效
        interp.checkTierUp(cb, vm.options.entryWeight);
    } else {
        // OSR entry：帧里已经是低层算好的状态，直接从对应的循环头块开始
        block = graph.blockForBytecode(bytecodeOffset);
        interp.setStackPointer(fp - cb->numCalleeLocals());
    }

    const size_t count = graph.nodes.size();
    MarkedArgumentBuffer buffer(vm.heap);
    buffer.values().assign(count * 2, JSValue::undefined());
    JSValue* val = buffer.data();
    JSValue* shadow = val + count;  // Phi 的“影子”槽：Upsilon 写，Phi 读
    int current = -1;
    int exitAt = -1;

    try {
        for (;;) {
            const BasicBlock& b = graph.blocks[block];
            int next = -1;
            for (int i : b.nodes) {
                current = i;
                const DFG::Node& n = graph.nodes[i];
                auto V = [&](size_t k) { return val[n.children[k]]; };
                JSValue& out = val[i];
#define EXIT_IF(cond)    \
    if (cond) {          \
        exitAt = i;      \
        goto osrExit;    \
    }
                switch (n.op) {
                case NodeOp::JSConstant: out = n.constant; break;
                case NodeOp::GetLocal: out = fp[n.operand]; break;
                case NodeOp::SetLocal: fp[n.operand] = V(0); break;
                case NodeOp::Phi: out = shadow[i]; break;
                case NodeOp::Upsilon: shadow[n.phi] = V(0); break;
                case NodeOp::ArithAdd:
                case NodeOp::ArithSub:
                case NodeOp::ArithMul:
                case NodeOp::ArithDiv:
                case NodeOp::ArithMod: {
                    JSValue a = V(0), c = V(1);
                    if (n.mode == SpecMode::Int32) {
                        EXIT_IF(!a.isInt32() || !c.isInt32());
                        int64_t x = a.asInt32(), y = c.asInt32(), r = 0;
                        switch (n.op) {
                        case NodeOp::ArithAdd: r = x + y; break;
                        case NodeOp::ArithSub: r = x - y; break;
                        case NodeOp::ArithMul:
                            r = x * y;
                            EXIT_IF(r == 0 && (x < 0 || y < 0));  // -0
                            break;
                        default:  // Mod
                            EXIT_IF(y == 0);  // 除零得 NaN：交给低层
                            r = x % y;
                            EXIT_IF(r == 0 && x < 0);  // 结果是 -0
                            break;
                        }
                        EXIT_IF(!fitsInt32(r));  // 溢出：推测失败
                        out = JSValue::int32(static_cast<int32_t>(r));
                    } else if (n.mode == SpecMode::Double) {
                        EXIT_IF(!a.isNumber() || !c.isNumber());
                        double x = a.asNumber(), y = c.asNumber(), r;
                        switch (n.op) {
                        case NodeOp::ArithAdd: r = x + y; break;
                        case NodeOp::ArithSub: r = x - y; break;
                        case NodeOp::ArithMul: r = x * y; break;
                        case NodeOp::ArithDiv: r = x / y; break;
                        default: r = std::fmod(x, y); break;
                        }
                        out = JSValue::number(r);
                    } else {
                        switch (n.op) {
                        case NodeOp::ArithAdd: out = slow::add(vm, a, c); break;
                        case NodeOp::ArithSub: out = slow::sub(vm, a, c); break;
                        case NodeOp::ArithMul: out = slow::mul(vm, a, c); break;
                        case NodeOp::ArithDiv: out = slow::div(vm, a, c); break;
                        default: out = slow::mod(vm, a, c); break;
                        }
                    }
                    break;
                }
                case NodeOp::ArithNegate: out = slow::negate(vm, V(0)); break;
                case NodeOp::ArithInc: out = slow::inc(vm, V(0)); break;
                case NodeOp::ArithDec: out = slow::dec(vm, V(0)); break;
                case NodeOp::BitOp: out = slow::bitop(vm, static_cast<slow::BitOp>(n.imm), V(0), V(1)); break;
                case NodeOp::BitNot: out = JSValue::int32(~toInt32(toNumber(vm, V(0)))); break;
                case NodeOp::LogicalNot: out = JSValue::boolean(!toBoolean(V(0))); break;
                case NodeOp::ToNumber: out = slow::toNumberValue(vm, V(0)); break;
                case NodeOp::TypeOf: out = jsString(vm, typeofString(V(0))); break;
                case NodeOp::Compare:
                    out = JSValue::boolean(slow::compare(vm, static_cast<CompareOp>(n.imm), V(0), V(1)));
                    break;
                case NodeOp::CompareEq: out = JSValue::boolean(looseEquals(vm, V(0), V(1)) != (n.imm != 0)); break;
                case NodeOp::CompareStrictEq: out = JSValue::boolean(strictEquals(V(0), V(1)) != (n.imm != 0)); break;
                case NodeOp::CheckStructure: {
                    JSValue o = V(0);
                    EXIT_IF(!isObject(o) || asObject(o)->structure() != n.structure);
                    break;
                }
                case NodeOp::GetByOffset: out = asObject(V(0))->getDirect(n.imm); break;
                case NodeOp::PutByOffset: asObject(V(0))->putDirect(vm, n.imm, V(1)); break;
                case NodeOp::GetById:
                    out = getByIdWithCache(vm, cb->metadata(n.metadata), V(0), cb->identifier(n.imm));
                    break;
                case NodeOp::PutById:
                    putByIdWithCache(vm, cb->metadata(n.metadata), V(0), cb->identifier(n.imm), V(1));
                    break;
                case NodeOp::GetByVal: {
                    JSValue base = V(0), key = V(1);
                    if (n.mode == SpecMode::Int32) {
                        EXIT_IF(!isArray(base) || !key.isInt32() || key.asInt32() < 0);
                        if (asObject(base)->getIndex(static_cast<uint32_t>(key.asInt32()), out)) break;
                    }
                    out = getByVal(vm, base, key);
                    break;
                }
                case NodeOp::PutByVal: putByVal(vm, V(0), V(1), V(2)); break;
                case NodeOp::DeleteById: out = JSValue::boolean(deleteById(vm, V(0), cb->identifier(n.imm))); break;
                case NodeOp::DeleteByVal: out = JSValue::boolean(deleteByVal(vm, V(0), V(1))); break;
                case NodeOp::InstanceOf: out = JSValue::boolean(jsInstanceOf(vm, V(0), V(1))); break;
                case NodeOp::In: out = JSValue::boolean(jsIn(vm, V(0), V(1))); break;
                case NodeOp::NewObject: out = JSValue::cell(constructEmptyObject(vm)); break;
                case NodeOp::NewArray: {
                    JSArray* a = JSArray::create(vm, 0);
                    for (size_t k = 0; k < n.children.size(); ++k) a->putIndex(vm, static_cast<uint32_t>(k), V(k));
                    out = JSValue::cell(a);
                    break;
                }
                case NodeOp::NewFunction:
                    out = JSValue::cell(JSFunction::create(vm, cb->functionDecl(n.imm), V(0)));
                    break;
                case NodeOp::GetScope: {
                    JSValue callee = fp[CallFrameSlot::callee];
                    out = isFunction(callee) ? asFunction(callee)->scope() : JSValue::undefined();
                    break;
                }
                case NodeOp::CreateLexicalEnvironment:
                    out = JSValue::cell(JSLexicalEnvironment::create(vm, V(0), n.imm));
                    break;
                case NodeOp::ResolveScope: {
                    JSValue s = V(0);
                    for (int k = 0; k < n.imm; ++k) s = static_cast<JSLexicalEnvironment*>(s.asCell())->parent();
                    out = s;
                    break;
                }
                case NodeOp::GetClosureVar: out = static_cast<JSLexicalEnvironment*>(V(0).asCell())->slot(n.imm); break;
                case NodeOp::PutClosureVar: {
                    auto* env = static_cast<JSLexicalEnvironment*>(V(0).asCell());
                    env->slot(n.imm) = V(1);
                    vm.heap.writeBarrier(env, V(1));
                    break;
                }
                case NodeOp::GetGlobal: {
                    Identifier name = cb->identifier(n.imm);
                    JSValue v = vm.globalObject->get(vm, name);
                    if (v.isEmpty()) {
                        if (n.imm2) throwError(vm, "ReferenceError", name.string() + " is not defined");
                        v = JSValue::undefined();
                    }
                    out = v;
                    break;
                }
                case NodeOp::PutGlobal: vm.globalObject->put(vm, cb->identifier(n.imm), V(0)); break;
                case NodeOp::Call: out = interp.callFromJIT(fp, cb, V(0), n.imm, n.operand, n.imm2 != 0); break;
                case NodeOp::LoopHint: interp.checkTierUp(cb, vm.options.loopWeight); break;
                case NodeOp::Jump: next = b.successors[0]; break;
                case NodeOp::Branch: next = toBoolean(V(0)) ? b.successors[0] : b.successors[1]; break;
                case NodeOp::Return: return V(0);
                case NodeOp::Throw: throwException(vm, V(0));
                }
#undef EXIT_IF
            }
            block = next;
        }
    } catch (const JSException&) {
        // 优化代码不处理异常（含 catch 的函数不会被编译）：记录行号后让异常飞出本帧
        if (current >= 0) annotateExceptionLine(vm, cb, graph.nodes[current].bytecodeOffset);
        throw;
    }

osrExit: {
    // OSR exit：把优化代码的状态还原成 Baseline 能理解的帧，然后在起源字节码处继续
    const DFG::Node& n = graph.nodes[exitAt];
    for (const auto& e : n.exitState) fp[e.first] = val[e.second];
    cb->osrExitCount++;
    vm.logTierUp("osr-exit: " + cb->name() + " at bc#" + std::to_string(n.bytecodeOffset) + " (" +
                 DFG::nodeOpName(n.op) + ")");
    if (cb->optimizedCode() == this && cb->osrExitCount > static_cast<unsigned>(vm.options.maxOSRExits)) {
        vm.logTierUp(std::string("jettison: ") + cb->name() + " " + jitTypeName(type()));
        cb->jettisonOptimizedCode();  // 本对象被挪进墓地，仍然有效
    }
    interp.setStackPointer(fp - cb->numCalleeLocals());
    return cb->baselineCode()->execute(vm, fp, n.bytecodeOffset);
}
}

bool OptimizedJITCode::canEnterAt(int bytecodeOffset) const {
    if (bytecodeOffset == 0) return true;
    // SSA 形式的图里局部变量不在帧上，无法从中途进入（FTL 只能从函数入口进入）
    return !graph.ssa && graph.blockForBytecode(bytecodeOffset) >= 0;
}

std::string OptimizedJITCode::dump() const {
    return std::string(jitTypeName(type())) + " code for " + graph.codeBlock->name() + " (" +
           std::to_string(graph.blocks.size()) + " blocks)\n" +
           graph.dump();
}

std::unique_ptr<JITCode> compileDFG(VM& vm, CodeBlock* cb) {
    DeferGC defer(vm.heap);
    auto code = std::make_unique<OptimizedJITCode>(JITType::DFGJIT);
    Graph& g = code->graph;
    g.codeBlock = cb;
    if (!parseBytecode(g)) return nullptr;
    constantFolding(vm, g);
    localCSE(g);
    deadCodeElimination(g);
    return code;
}

}  // namespace JSC
