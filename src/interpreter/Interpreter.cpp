#include "interpreter/Interpreter.h"

#include <cmath>
#include <string>

#include "bytecode/CodeBlock.h"
#include "bytecode/InlineCache.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

Interpreter::Interpreter(VM& vm) : m_vm(vm), m_registers(kRegisterFileSlots) {
    m_sp = end();
    // 寄存器文件是 GC 根：活跃帧里的每个槽都是合法 JSValue（op_enter 会把局部清成 undefined），
    // 帧头里的 callerFrame/returnPC/argumentCount 都编码成 int32，不会被误当作指针。
    m_rootId = vm.heap.addRootMarker([this](SlotVisitor& v) {
        for (const JSValue* p = m_sp; p < end(); ++p) v.append(*p);
    });
}

Interpreter::~Interpreter() { m_vm.heap.removeRootMarker(m_rootId); }

namespace {
struct SpRestore {
    JSValue*& sp;
    JSValue* saved;
    ~SpRestore() { sp = saved; }
};
}  // namespace

JSValue Interpreter::executeProgram(CodeBlock* cb) {
    SpRestore restore{m_sp, m_sp};
    JSValue* fp = m_sp - (CallFrameHeaderSize + cb->numParameters());
    if (fp - cb->numCalleeLocals() < begin()) throwError(m_vm, "RangeError", "Maximum call stack size exceeded");
    fp[CallFrameSlot::callerFrame] = JSValue::int32(static_cast<int32_t>(m_sp - begin()));
    fp[CallFrameSlot::returnPC] = JSValue::int32(-1);  // -1 = 入口帧：ret/end 从 run() 返回
    fp[CallFrameSlot::codeBlock] = JSValue::cell(cb);
    fp[CallFrameSlot::callee] = JSValue::undefined();
    fp[CallFrameSlot::argumentCount] = JSValue::int32(1);
    fp[CallFrameSlot::thisArgument] = JSValue::undefined();
    m_sp = fp;
    return run(fp);
}

// ---- 指令分派辅助宏 ----
#define OPERAND(i) ins[pc + (i)]
#define GET(i) (isConstantRegister(OPERAND(i)) ? cb->constant(OPERAND(i)) : fp[OPERAND(i)])
#define REG(i) fp[OPERAND(i)]
#define NEXT(op)                                         \
    pc += opcodeInfo(OpcodeID::op_##op).length;          \
    break
#define JUMP(i)                    \
    pc += OPERAND(i);              \
    break

static inline CodeBlock* codeBlockOf(JSValue* fp) {
    return static_cast<CodeBlock*>(fp[CallFrameSlot::codeBlock].asCell());
}

JSValue Interpreter::run(JSValue* fp) {
    VM& vm = m_vm;
    CodeBlock* cb = codeBlockOf(fp);
    const int32_t* ins = cb->instructions();
    int pc = 0;

    for (;;) {
        try {
            for (;;) {
                switch (static_cast<OpcodeID>(ins[pc])) {
                case OpcodeID::op_enter: {
                    // 局部变量与临时寄存器全部初始化为 undefined：既符合语义，也保证 GC 扫描到的都是合法值
                    JSValue* low = fp - cb->numCalleeLocals();
                    if (low < begin()) throwError(vm, "RangeError", "Maximum call stack size exceeded");
                    for (JSValue* p = low; p < fp; ++p) *p = JSValue::undefined();
                    m_sp = low;
                    NEXT(enter);
                }
                case OpcodeID::op_mov: REG(1) = GET(2); NEXT(mov);

                // ---------------- 算术：int32 快速路径 + 慢路径 ----------------
                case OpcodeID::op_add: {
                    JSValue a = GET(2), b = GET(3);
                    int32_t r;
                    if (a.isInt32() && b.isInt32() && !__builtin_add_overflow(a.asInt32(), b.asInt32(), &r))
                        REG(1) = JSValue::int32(r);
                    else if (a.isNumber() && b.isNumber())
                        REG(1) = JSValue::number(a.asNumber() + b.asNumber());
                    else
                        REG(1) = jsAdd(vm, a, b);
                    NEXT(add);
                }
                case OpcodeID::op_sub: {
                    JSValue a = GET(2), b = GET(3);
                    int32_t r;
                    if (a.isInt32() && b.isInt32() && !__builtin_sub_overflow(a.asInt32(), b.asInt32(), &r))
                        REG(1) = JSValue::int32(r);
                    else
                        REG(1) = JSValue::number(toNumber(vm, a) - toNumber(vm, b));
                    NEXT(sub);
                }
                case OpcodeID::op_mul: {
                    JSValue a = GET(2), b = GET(3);
                    int32_t r;
                    // 结果为 0 时可能应是 -0（如 -1*0），交给 double 路径
                    if (a.isInt32() && b.isInt32() && !__builtin_mul_overflow(a.asInt32(), b.asInt32(), &r) && r != 0)
                        REG(1) = JSValue::int32(r);
                    else
                        REG(1) = JSValue::number(toNumber(vm, a) * toNumber(vm, b));
                    NEXT(mul);
                }
                case OpcodeID::op_div:
                    REG(1) = JSValue::number(toNumber(vm, GET(2)) / toNumber(vm, GET(3)));
                    NEXT(div);
                case OpcodeID::op_mod: {
                    JSValue a = GET(2), b = GET(3);
                    if (a.isInt32() && b.isInt32() && a.asInt32() > 0 && b.asInt32() > 0)
                        REG(1) = JSValue::int32(a.asInt32() % b.asInt32());
                    else
                        REG(1) = JSValue::number(std::fmod(toNumber(vm, a), toNumber(vm, b)));
                    NEXT(mod);
                }
#define BITOP(name, expr)                                          \
    case OpcodeID::op_##name: {                                    \
        int32_t x = toInt32(toNumber(vm, GET(2)));                 \
        int32_t y = toInt32(toNumber(vm, GET(3)));                 \
        REG(1) = expr;                                             \
        NEXT(name);                                                \
    }
                BITOP(bitand, JSValue::int32(x & y))
                BITOP(bitor, JSValue::int32(x | y))
                BITOP(bitxor, JSValue::int32(x ^ y))
                BITOP(lshift, JSValue::int32(static_cast<int32_t>(static_cast<uint32_t>(x) << (y & 31))))
                BITOP(rshift, JSValue::int32(x >> (y & 31)))
                BITOP(urshift, JSValue::number(static_cast<double>(static_cast<uint32_t>(x) >> (y & 31))))
#undef BITOP
                case OpcodeID::op_negate: {
                    JSValue a = GET(2);
                    if (a.isInt32() && a.asInt32() != 0 && a.asInt32() != INT32_MIN)
                        REG(1) = JSValue::int32(-a.asInt32());
                    else
                        REG(1) = JSValue::number(-toNumber(vm, a));
                    NEXT(negate);
                }
                case OpcodeID::op_bitnot: REG(1) = JSValue::int32(~toInt32(toNumber(vm, GET(2)))); NEXT(bitnot);
                case OpcodeID::op_not_: REG(1) = JSValue::boolean(!toBoolean(GET(2))); NEXT(not_);
                case OpcodeID::op_to_number: {
                    JSValue a = GET(2);
                    REG(1) = a.isNumber() ? a : JSValue::number(toNumber(vm, a));
                    NEXT(to_number);
                }
                case OpcodeID::op_typeof_: REG(1) = jsString(vm, typeofString(GET(2))); NEXT(typeof_);
                case OpcodeID::op_inc: {
                    JSValue& r = REG(1);
                    if (r.isInt32() && r.asInt32() != INT32_MAX) r = JSValue::int32(r.asInt32() + 1);
                    else r = JSValue::number(toNumber(vm, r) + 1);
                    NEXT(inc);
                }
                case OpcodeID::op_dec: {
                    JSValue& r = REG(1);
                    if (r.isInt32() && r.asInt32() != INT32_MIN) r = JSValue::int32(r.asInt32() - 1);
                    else r = JSValue::number(toNumber(vm, r) - 1);
                    NEXT(dec);
                }

                // ---------------- 比较 ----------------
                case OpcodeID::op_eq: REG(1) = JSValue::boolean(looseEquals(vm, GET(2), GET(3))); NEXT(eq);
                case OpcodeID::op_neq: REG(1) = JSValue::boolean(!looseEquals(vm, GET(2), GET(3))); NEXT(neq);
                case OpcodeID::op_stricteq: REG(1) = JSValue::boolean(strictEquals(GET(2), GET(3))); NEXT(stricteq);
                case OpcodeID::op_nstricteq: REG(1) = JSValue::boolean(!strictEquals(GET(2), GET(3))); NEXT(nstricteq);
#define CMP(name, cop, kind)                                                     \
    case OpcodeID::op_##name: {                                                  \
        JSValue a = GET(2), b = GET(3);                                          \
        if (a.isInt32() && b.isInt32())                                          \
            REG(1) = JSValue::boolean(a.asInt32() cop b.asInt32());              \
        else                                                                     \
            REG(1) = JSValue::boolean(jsCompare(vm, a, b, CompareOp::kind));     \
        NEXT(name);                                                              \
    }
                CMP(less, <, Less)
                CMP(lesseq, <=, LessEq)
                CMP(greater, >, Greater)
                CMP(greatereq, >=, GreaterEq)
#undef CMP

                // ---------------- 控制流 ----------------
                case OpcodeID::op_jmp: JUMP(1);
                case OpcodeID::op_jtrue:
                    if (toBoolean(GET(1))) { JUMP(2); }
                    NEXT(jtrue);
                case OpcodeID::op_jfalse:
                    if (!toBoolean(GET(1))) { JUMP(2); }
                    NEXT(jfalse);
                case OpcodeID::op_loop_hint: NEXT(loop_hint);  // 第 15 步：在这里计数并触发分层编译
                case OpcodeID::op_end:
                case OpcodeID::op_ret: {
                    JSValue result = GET(1);
                    // 入口帧：返回到 C++ 调用者（第 11 步加入 JS→JS 调用后，非入口帧在这里弹栈）
                    if (fp[CallFrameSlot::returnPC].asInt32() == -1) return result;
                    throwError(vm, "InternalError", "return to JS caller not supported yet");
                }

                // ---------------- 对象与属性访问（第 10 步加入内联缓存）----------------
                case OpcodeID::op_new_object:
                    // 第 14 步之前还没有 Object.prototype，用原型为 null 的初始 Structure
                    REG(1) = JSValue::cell(JSObject::create(vm, vm.emptyStructureForPrototype(JSValue::null())));
                    NEXT(new_object);
                case OpcodeID::op_new_array: {
                    int count = OPERAND(3);
                    JSArray* a = JSArray::create(vm, 0);
                    for (int i = 0; i < count; ++i) a->putIndex(vm, static_cast<uint32_t>(i), fp[OPERAND(2) + i]);
                    REG(1) = JSValue::cell(a);
                    NEXT(new_array);
                }
                case OpcodeID::op_get_by_id:
                    REG(1) = getByIdWithCache(vm, cb->metadata(OPERAND(4)), GET(2), cb->identifier(OPERAND(3)));
                    NEXT(get_by_id);
                case OpcodeID::op_put_by_id:
                    putByIdWithCache(vm, cb->metadata(OPERAND(4)), GET(1), cb->identifier(OPERAND(2)), GET(3));
                    NEXT(put_by_id);
                case OpcodeID::op_get_by_val: REG(1) = getByVal(vm, GET(2), GET(3)); NEXT(get_by_val);
                case OpcodeID::op_put_by_val: putByVal(vm, GET(1), GET(2), GET(3)); NEXT(put_by_val);
                case OpcodeID::op_del_by_id:
                    REG(1) = JSValue::boolean(deleteById(vm, GET(2), cb->identifier(OPERAND(3))));
                    NEXT(del_by_id);
                case OpcodeID::op_del_by_val:
                    REG(1) = JSValue::boolean(deleteByVal(vm, GET(2), GET(3)));
                    NEXT(del_by_val);

                // ---------------- 全局变量 ----------------
                case OpcodeID::op_get_global:
                case OpcodeID::op_try_get_global: {
                    Identifier name = cb->identifier(OPERAND(2));
                    JSValue v = vm.globalObject->get(vm, name);
                    if (v.isEmpty()) {
                        if (static_cast<OpcodeID>(ins[pc]) == OpcodeID::op_get_global)
                            throwError(vm, "ReferenceError", name.string() + " is not defined");
                        v = JSValue::undefined();
                    }
                    REG(1) = v;
                    NEXT(get_global);
                }
                case OpcodeID::op_put_global:
                    vm.globalObject->put(vm, cb->identifier(OPERAND(1)), GET(2));
                    NEXT(put_global);

                // ---------------- 异常 ----------------
                case OpcodeID::op_throw_: throwException(vm, GET(1));
                case OpcodeID::op_catch_:
                    REG(1) = vm.exception;
                    vm.exception = JSValue::empty();
                    NEXT(catch_);

                default:
                    throwError(vm, "InternalError",
                               std::string("opcode not implemented yet: ") + opcodeInfo(static_cast<OpcodeID>(ins[pc])).name);
                }
            }
        } catch (const JSException&) {
            // 在当前帧的异常处理表中查找覆盖 pc 的处理器（第 11 步起还会逐帧向外展开）
            int target = cb->handlerFor(pc);
            if (target < 0) throw;
            pc = target;
            m_sp = fp - cb->numCalleeLocals();
        }
    }
}

}  // namespace JSC
