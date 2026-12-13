// Baseline JIT 的实现。
//
// JSC 的 Baseline JIT 是“模板 JIT”：对每条字节码按固定模板吐出一段机器码，不做跨指令优化；
// 相比 LLInt，它省掉了取指/解码/分派的开销，并把常量、跳转目标在编译期直接“焊”进代码。
//
// 本项目的对应物：
//   - 编译 = 一次线性扫描，把每条字节码翻译成一个 BaselineInstruction：
//       处理函数指针（≈ 该指令的机器码模板）+ 已解码的操作数 + 预解析的常量指针 + 已链接的跳转目标下标；
//   - 执行 = 一个极简的循环：i = code[i].handler(ctx, code[i], i)，没有 switch，也不再解析操作数格式。
//   - 与 LLInt 共享帧布局：既可以从函数入口进入，也可以在循环头（loop_hint）OSR entry。
//   - 与 LLInt 一样收集剖析信息（JSC 的 Baseline 也负责 value profiling），供 DFG 使用。
#include "jit/JIT.h"

#include <string>
#include <vector>

#include "bytecode/CodeBlock.h"
#include "bytecode/InlineCache.h"
#include "interpreter/Interpreter.h"
#include "runtime/CommonSlowPaths.h"
#include "runtime/JSFunction.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

namespace {

struct BaselineInstruction;

struct BaselineContext {
    VM& vm;
    Interpreter& interp;
    CodeBlock* cb;
    JSValue* fp;
    JSValue result;
    bool frameIsDead = false;
};

constexpr int kReturn = -1;
using Handler = int (*)(BaselineContext&, const BaselineInstruction&, int self);

struct BaselineInstruction {
    Handler handler = nullptr;
    int bytecodeOffset = 0;
    int32_t op[6] = {};             // op[i] 对应字节码第 i 个操作数（op[0] 是操作码）
    const JSValue* k[6] = {};       // 常量操作数：预先解析成指向 CodeBlock 常量表的指针
    int target = -1;                // 跳转指令：已链接的目标指令下标
};

#define H(name) static int h_##name(BaselineContext& c, const BaselineInstruction& in, int self)
#define OP(i) in.op[i]
#define GET(i) (in.k[i] ? *in.k[i] : c.fp[in.op[i]])
#define REG(i) c.fp[in.op[i]]
#define MD(i) c.cb->metadata(in.op[i])
#define NEXT return self + 1
#define PROFILE_RESULT(m) MD(m).resultType |= speculationFromValue(REG(1))
#define PROFILE_ARITH(m, a, b)                       \
    do {                                             \
        Metadata& md_ = MD(m);                       \
        md_.lhsType |= speculationFromValue(a);      \
        md_.rhsType |= speculationFromValue(b);      \
        md_.resultType |= speculationFromValue(REG(1)); \
    } while (0)

// 从本帧切换到更高层（DFG/FTL）的代码执行剩余部分（OSR entry）
static int osrEnterOptimized(BaselineContext& c, int bytecodeOffset) {
    try {
        c.result = c.cb->optimizedCode()->execute(c.vm, c.fp, bytecodeOffset);
    } catch (const JSException&) {
        c.frameIsDead = true;
        throw;
    }
    return kReturn;
}

H(enter) {
    JSValue* low = c.fp - c.cb->numCalleeLocals();
    if (low < c.interp.registerFileBegin()) throwError(c.vm, "RangeError", "Maximum call stack size exceeded");
    for (JSValue* p = low; p < c.fp; ++p) *p = JSValue::undefined();
    c.interp.setStackPointer(low);
    c.cb->callCount++;
    if (c.interp.checkTierUp(c.cb, c.vm.options.entryWeight) && c.cb->optimizedCode() &&
        c.cb->optimizedCode()->canEnterAt(0))
        return osrEnterOptimized(c, 0);
    NEXT;
}
H(loop_hint) {
    if (c.interp.checkTierUp(c.cb, c.vm.options.loopWeight) && c.cb->optimizedCode() &&
        c.cb->optimizedCode()->canEnterAt(in.bytecodeOffset)) {
        c.vm.logTierUp("osr-entry: " + c.cb->name() + " at bc#" + std::to_string(in.bytecodeOffset));
        return osrEnterOptimized(c, in.bytecodeOffset);
    }
    NEXT;
}
H(mov) { REG(1) = GET(2); NEXT; }

#define ARITH(name)                                  \
    H(name) {                                        \
        JSValue a = GET(2), b = GET(3);              \
        REG(1) = slow::name(c.vm, a, b);             \
        PROFILE_ARITH(4, a, b);                      \
        NEXT;                                        \
    }
ARITH(add)
ARITH(sub)
ARITH(mul)
ARITH(div)
ARITH(mod)
#undef ARITH

#define BITOP(name, kind) \
    H(name) { REG(1) = slow::bitop(c.vm, slow::BitOp::kind, GET(2), GET(3)); NEXT; }
BITOP(bitand, And)
BITOP(bitor, Or)
BITOP(bitxor, Xor)
BITOP(lshift, LShift)
BITOP(rshift, RShift)
BITOP(urshift, URShift)
#undef BITOP

H(negate) { REG(1) = slow::negate(c.vm, GET(2)); NEXT; }
H(bitnot) { REG(1) = JSValue::int32(~toInt32(toNumber(c.vm, GET(2)))); NEXT; }
H(not_) { REG(1) = JSValue::boolean(!toBoolean(GET(2))); NEXT; }
H(to_number) { REG(1) = slow::toNumberValue(c.vm, GET(2)); NEXT; }
H(typeof_) { REG(1) = jsString(c.vm, typeofString(GET(2))); NEXT; }
H(inc) { REG(1) = slow::inc(c.vm, REG(1)); NEXT; }
H(dec) { REG(1) = slow::dec(c.vm, REG(1)); NEXT; }
H(eq) { REG(1) = JSValue::boolean(looseEquals(c.vm, GET(2), GET(3))); NEXT; }
H(neq) { REG(1) = JSValue::boolean(!looseEquals(c.vm, GET(2), GET(3))); NEXT; }
H(stricteq) { REG(1) = JSValue::boolean(strictEquals(GET(2), GET(3))); NEXT; }
H(nstricteq) { REG(1) = JSValue::boolean(!strictEquals(GET(2), GET(3))); NEXT; }
#define CMP(name, kind) \
    H(name) { REG(1) = JSValue::boolean(slow::compare(c.vm, CompareOp::kind, GET(2), GET(3))); NEXT; }
CMP(less, Less)
CMP(lesseq, LessEq)
CMP(greater, Greater)
CMP(greatereq, GreaterEq)
#undef CMP

H(jmp) { return in.target; }
H(jtrue) { return toBoolean(GET(1)) ? in.target : self + 1; }
H(jfalse) { return !toBoolean(GET(1)) ? in.target : self + 1; }
H(ret) {
    c.result = GET(1);
    return kReturn;
}
H(end) {
    c.result = GET(1);
    return kReturn;
}

H(new_object) { REG(1) = JSValue::cell(constructEmptyObject(c.vm)); NEXT; }
H(new_array) {
    JSArray* a = JSArray::create(c.vm, 0);
    for (int i = 0; i < OP(3); ++i) a->putIndex(c.vm, static_cast<uint32_t>(i), c.fp[OP(2) + i]);
    REG(1) = JSValue::cell(a);
    NEXT;
}
H(get_by_id) {
    REG(1) = getByIdWithCache(c.vm, MD(4), GET(2), c.cb->identifier(OP(3)));
    PROFILE_RESULT(4);
    NEXT;
}
H(put_by_id) {
    putByIdWithCache(c.vm, MD(4), GET(1), c.cb->identifier(OP(2)), GET(3));
    NEXT;
}
H(get_by_val) {
    JSValue base = GET(2), key = GET(3);
    REG(1) = getByVal(c.vm, base, key);
    PROFILE_ARITH(4, base, key);
    NEXT;
}
H(put_by_val) {
    JSValue base = GET(1), key = GET(2);
    MD(4).lhsType |= speculationFromValue(base);
    MD(4).rhsType |= speculationFromValue(key);
    putByVal(c.vm, base, key, GET(3));
    NEXT;
}
H(del_by_id) { REG(1) = JSValue::boolean(deleteById(c.vm, GET(2), c.cb->identifier(OP(3)))); NEXT; }
H(del_by_val) { REG(1) = JSValue::boolean(deleteByVal(c.vm, GET(2), GET(3))); NEXT; }
H(instanceof) { REG(1) = JSValue::boolean(jsInstanceOf(c.vm, GET(2), GET(3))); NEXT; }
H(in_) { REG(1) = JSValue::boolean(jsIn(c.vm, GET(2), GET(3))); NEXT; }

static int getGlobal(BaselineContext& c, const BaselineInstruction& in, int self, bool throwIfMissing) {
    Identifier name = c.cb->identifier(OP(2));
    JSValue v = c.vm.globalObject->get(c.vm, name);
    if (v.isEmpty()) {
        if (throwIfMissing) throwError(c.vm, "ReferenceError", name.string() + " is not defined");
        v = JSValue::undefined();
    }
    REG(1) = v;
    PROFILE_RESULT(3);
    NEXT;
}
H(get_global) { return getGlobal(c, in, self, true); }
H(try_get_global) { return getGlobal(c, in, self, false); }
H(put_global) {
    c.vm.globalObject->put(c.vm, c.cb->identifier(OP(1)), GET(2));
    NEXT;
}

H(new_func) {
    REG(1) = JSValue::cell(JSFunction::create(c.vm, c.cb->functionDecl(OP(3)), GET(2)));
    NEXT;
}
H(call) {
    REG(1) = c.interp.callFromJIT(c.fp, c.cb, GET(2), OP(3), OP(4), false);
    PROFILE_RESULT(5);
    NEXT;
}
H(construct) {
    REG(1) = c.interp.callFromJIT(c.fp, c.cb, GET(2), OP(3), OP(4), true);
    PROFILE_RESULT(5);
    NEXT;
}
H(get_scope) {
    JSValue callee = c.fp[CallFrameSlot::callee];
    REG(1) = isFunction(callee) ? asFunction(callee)->scope() : JSValue::undefined();
    NEXT;
}
H(create_lexical_environment) {
    REG(1) = JSValue::cell(JSLexicalEnvironment::create(c.vm, GET(2), OP(3)));
    NEXT;
}
H(resolve_scope) {
    JSValue s = GET(2);
    for (int i = 0; i < OP(3); ++i) s = static_cast<JSLexicalEnvironment*>(s.asCell())->parent();
    REG(1) = s;
    NEXT;
}
H(get_closure_var) {
    REG(1) = static_cast<JSLexicalEnvironment*>(GET(2).asCell())->slot(OP(3));
    PROFILE_RESULT(4);
    NEXT;
}
H(put_closure_var) {
    auto* env = static_cast<JSLexicalEnvironment*>(GET(1).asCell());
    JSValue v = GET(3);
    env->slot(OP(2)) = v;
    c.vm.heap.writeBarrier(env, v);
    NEXT;
}
H(throw_) {
    throwException(c.vm, GET(1));
    return self;
}
H(catch_) {
    REG(1) = c.vm.exception;
    c.vm.exception = JSValue::empty();
    NEXT;
}

#undef H

Handler handlerFor(OpcodeID op) {
    switch (op) {
#define V(name, fmt) \
    case OpcodeID::op_##name: return h_##name;
        FOR_EACH_OPCODE(V)
#undef V
    default: return nullptr;
    }
}

class BaselineJITCode final : public JITCode {
public:
    BaselineJITCode() : JITCode(JITType::BaselineJIT) {}

    std::vector<BaselineInstruction> code;
    std::vector<int> indexForBytecode;  // 字节码偏移 → 指令下标（OSR entry 与异常处理器跳转用）
    CodeBlock* owner = nullptr;

    JSValue execute(VM& vm, JSValue* fp, int bytecodeOffset) override {
        BaselineContext c{vm, *vm.interpreter, owner, fp, JSValue::undefined()};
        int i = indexForBytecode[bytecodeOffset];
        for (;;) {
            try {
                while (i != kReturn) i = code[i].handler(c, code[i], i);
                return c.result;
            } catch (const JSException&) {
                if (c.frameIsDead) throw;
                // 与 LLInt 相同：只在本帧里找处理器，找不到就让异常飞出本帧（调用者会继续展开）
                int bc = code[i].bytecodeOffset;
                annotateExceptionLine(vm, owner, bc);
                int target = owner->handlerFor(bc);
                if (target < 0) throw;
                i = indexForBytecode[target];
                vm.interpreter->setStackPointer(fp - owner->numCalleeLocals());
            }
        }
    }

    bool canEnterAt(int bytecodeOffset) const override {
        if (bytecodeOffset == 0) return true;
        int i = indexForBytecode[bytecodeOffset];
        return i >= 0 && code[i].handler == h_loop_hint;
    }

    std::string dump() const override {
        std::string out = "Baseline code for " + owner->name() + " (" + std::to_string(code.size()) + " instructions)\n";
        const int32_t* ins = owner->instructions();
        for (size_t i = 0; i < code.size(); ++i) {
            const auto& bi = code[i];
            out += "  [" + std::to_string(i) + "] bc#" + std::to_string(bi.bytecodeOffset) + " " +
                   opcodeInfo(static_cast<OpcodeID>(ins[bi.bytecodeOffset])).name;
            if (bi.target >= 0) out += " -> [" + std::to_string(bi.target) + "]";
            out += "\n";
        }
        return out;
    }
};

}  // namespace

std::unique_ptr<JITCode> compileBaseline(VM& vm, CodeBlock* cb) {
    auto jit = std::make_unique<BaselineJITCode>();
    jit->owner = cb;
    const auto& ins = cb->unlinked().instructions;
    jit->indexForBytecode.assign(ins.size() + 1, -1);
    std::vector<int> jumpBytecodeTarget;
    // 第一遍：逐条翻译（≈ JIT::privateCompileMainPass）
    for (size_t pc = 0; pc < ins.size();) {
        OpcodeID op = static_cast<OpcodeID>(ins[pc]);
        const OpcodeInfo& info = opcodeInfo(op);
        BaselineInstruction bi;
        bi.handler = handlerFor(op);
        bi.bytecodeOffset = static_cast<int>(pc);
        int jumpTo = -1;
        for (int i = 0; info.format[i]; ++i) {
            int32_t v = ins[pc + 1 + i];
            bi.op[i + 1] = v;
            if (info.format[i] == 'r' && isConstantRegister(v)) bi.k[i + 1] = cb->constantPtr(v);
            if (info.format[i] == 'j') jumpTo = static_cast<int>(pc) + v;
        }
        jit->indexForBytecode[pc] = static_cast<int>(jit->code.size());
        jit->code.push_back(bi);
        jumpBytecodeTarget.push_back(jumpTo);
        pc += info.length;
    }
    // 第二遍：链接跳转（≈ JIT::privateCompileLinkPass）
    for (size_t i = 0; i < jit->code.size(); ++i)
        if (jumpBytecodeTarget[i] >= 0) jit->code[i].target = jit->indexForBytecode[jumpBytecodeTarget[i]];
    (void)vm;
    return jit;
}

}  // namespace JSC
