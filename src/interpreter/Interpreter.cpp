#include "interpreter/Interpreter.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "bytecode/CodeBlock.h"
#include "bytecode/InlineCache.h"
#include "dfg/DFGPlan.h"
#include "jit/JIT.h"
#include "runtime/ErrorConstructors.h"
#include "runtime/JSFunction.h"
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
// C++ 递归深度保护（≈ JSC 的 VM::softStackLimit 检查）
struct NativeDepthGuard {
    int& depth;
    NativeDepthGuard(VM& vm, int& d) : depth(d) {
        if (++depth > Interpreter::kMaxNativeCallDepth) {
            --depth;
            throwError(vm, "RangeError", "Maximum call stack size exceeded");
        }
    }
    ~NativeDepthGuard() { --depth; }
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
    return executeFrame(fp);
}

JSValue Interpreter::callFunction(JSValue callee, JSValue thisValue, const JSValue* args, int argc) {
    if (!isFunction(callee)) throwError(m_vm, "TypeError", toString(m_vm, callee) + " is not a function");
    JSFunction* f = asFunction(callee);
    if (f->isNative()) return f->native()(m_vm, thisValue, args, argc);
    CodeBlock* cb;
    {
        // args 可能指向 GC 看不到的 C++ 堆内存（如 std::vector），在它们被拷进寄存器文件之前禁止 GC
        DeferGC defer(m_vm.heap);
        cb = f->executable()->codeBlock(m_vm);
    }
    SpRestore restore{m_sp, m_sp};
    int slots = std::max(argc + 1, cb->numParameters());
    JSValue* fp = m_sp - (CallFrameHeaderSize + slots);
    if (fp - cb->numCalleeLocals() < begin()) throwError(m_vm, "RangeError", "Maximum call stack size exceeded");
    fp[CallFrameSlot::callerFrame] = JSValue::int32(static_cast<int32_t>(m_sp - begin()));
    fp[CallFrameSlot::returnPC] = JSValue::int32(-1);
    fp[CallFrameSlot::codeBlock] = JSValue::cell(cb);
    fp[CallFrameSlot::callee] = callee;
    fp[CallFrameSlot::argumentCount] = JSValue::int32(argc + 1);
    fp[CallFrameSlot::thisArgument] = thisValue;
    for (int i = 0; i < slots - 1; ++i)
        fp[CallFrameSlot::firstArgument + i] = i < argc ? args[i] : JSValue::undefined();
    m_sp = fp;
    NativeDepthGuard guard(m_vm, m_nativeDepth);
    return executeFrame(fp);
}

CodeBlock* codeBlockOfFrame(JSValue* fp) { return static_cast<CodeBlock*>(fp[CallFrameSlot::codeBlock].asCell()); }

void annotateExceptionLine(VM& vm, CodeBlock* cb, int bytecodeOffset) {
    // Error 对象第一次被抛出时记下源码行号（JSC 记录的是完整的调用栈 stack 属性）
    if (!isErrorInstance(vm, vm.exception)) return;
    JSObject* e = asObject(vm.exception);
    JSValue existing;
    if (!e->getOwn(vm.ident("line"), existing))
        e->put(vm, vm.ident("line"), JSValue::int32(cb->lineForPC(bytecodeOffset)), DontEnum);
}

bool Interpreter::checkTierUp(CodeBlock* cb, int weight) {
    const Options& o = m_vm.options;
    if (cb->jitType() == JITType::InterpreterThunk) {
        if (!o.useJIT || !cb->addToCounter(weight, o.baselineThreshold)) return false;
        cb->resetCounter();
        cb->setBaselineCode(compileBaseline(m_vm, cb));
        m_vm.logTierUp("tier-up: " + cb->name() + " LLInt -> Baseline");
        return true;
    }
    if (cb->jitType() == JITType::BaselineJIT) {
        // Baseline → DFG：剖析信息已经足够多；被作废太多次的函数不再优化（≈ JSC 的 shouldOptimizeNow）
        if (!o.useDFG || cb->dfgCompileFailed || cb->jettisonCount >= 3) return false;
        if (!cb->addToCounter(weight, o.dfgThreshold)) return false;
        cb->resetCounter();
        auto code = compileDFG(m_vm, cb);
        if (!code) {
            cb->dfgCompileFailed = true;
            m_vm.logTierUp("dfg-compile-failed: " + cb->name());
            return false;
        }
        cb->setOptimizedCode(std::move(code));
        m_vm.logTierUp("tier-up: " + cb->name() + " Baseline -> DFG");
        return true;
    }
    if (cb->jitType() == JITType::DFGJIT) {
        // DFG → FTL：新代码只能从函数入口进入（SSA 图没有 OSR entry），所以从下一次调用起生效
        if (!o.useFTL || cb->ftlCompileFailed) return false;
        if (!cb->addToCounter(weight, o.ftlThreshold)) return false;
        cb->resetCounter();
        auto code = compileFTL(m_vm, cb);
        if (!code) {
            cb->ftlCompileFailed = true;
            m_vm.logTierUp("ftl-compile-failed: " + cb->name());
            return false;
        }
        cb->setOptimizedCode(std::move(code));
        m_vm.logTierUp("tier-up: " + cb->name() + " DFG -> FTL");
        return true;
    }
    return false;
}

JSValue Interpreter::executeFrame(JSValue* fp) {
    CodeBlock* cb = codeBlockOfFrame(fp);
    if (JITCode* code = cb->bestJITCode()) return code->execute(m_vm, fp, 0);
    return run(fp);
}

JSValue* Interpreter::arityFixup(JSValue* newFp, int argc, CodeBlock* calleeCB) {
    int missing = calleeCB->numParameters() - argc;
    if (missing <= 0) return newFp;
    if (newFp - missing - calleeCB->numCalleeLocals() < begin())
        throwError(m_vm, "RangeError", "Maximum call stack size exceeded");
    for (int i = 0; i < CallFrameHeaderSize + argc; ++i) newFp[i - missing] = newFp[i];
    newFp -= missing;
    for (int i = argc; i < calleeCB->numParameters(); ++i) newFp[CallFrameSlot::thisArgument + i] = JSValue::undefined();
    return newFp;
}

JSValue Interpreter::callFromJIT(JSValue* fp, CodeBlock* cb, JSValue calleeV, int argc, int frameOffset, bool isConstruct) {
    VM& vm = m_vm;
    JSValue* newFp = fp + frameOffset;
    if (!isFunction(calleeV))
        throwError(vm, "TypeError", toString(vm, calleeV) + (isConstruct ? " is not a constructor" : " is not a function"));
    JSFunction* f = asFunction(calleeV);
    if (isConstruct) newFp[CallFrameSlot::thisArgument] = JSValue::cell(createThisForConstruct(vm, calleeV));
    if (f->isNative()) {
        JSValue r = f->native()(vm, newFp[CallFrameSlot::thisArgument], newFp + CallFrameSlot::firstArgument, argc - 1);
        if (isConstruct && !isObject(r)) r = newFp[CallFrameSlot::thisArgument];
        return r;
    }
    CodeBlock* calleeCB = f->executable()->codeBlock(vm);
    newFp = arityFixup(newFp, argc, calleeCB);
    newFp[CallFrameSlot::callerFrame] = JSValue::int32(static_cast<int32_t>(fp - begin()));
    newFp[CallFrameSlot::returnPC] = JSValue::int32(-1);  // 被调者是入口帧：返回时直接回到这里的 C++
    newFp[CallFrameSlot::codeBlock] = JSValue::cell(calleeCB);
    newFp[CallFrameSlot::callee] = calleeV;
    newFp[CallFrameSlot::argumentCount] = JSValue::int32(argc);
    JSValue r;
    {
        NativeDepthGuard guard(vm, m_nativeDepth);
        r = executeFrame(newFp);
    }
    m_sp = fp - cb->numCalleeLocals();
    if (isConstruct && !isObject(r)) r = newFp[CallFrameSlot::thisArgument];
    return r;
}

// ---- 指令分派辅助宏 ----
#define OPERAND(i) ins[pc + (i)]
#define GET(i) (isConstantRegister(OPERAND(i)) ? cb->constant(OPERAND(i)) : fp[OPERAND(i)])
#define REG(i) fp[OPERAND(i)]
#define NEXT(op)                                         \
    pc += opcodeInfo(OpcodeID::op_##op).length;          \
    break
#define PROFILE_ARITH(m, a, b)                                  \
    do {                                                         \
        Metadata& md_ = cb->metadata(OPERAND(m));                \
        md_.lhsType |= speculationFromValue(a);                  \
        md_.rhsType |= speculationFromValue(b);                  \
        md_.resultType |= speculationFromValue(REG(1));          \
    } while (0)
#define PROFILE_RESULT(m) cb->metadata(OPERAND(m)).resultType |= speculationFromValue(REG(1))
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
    JSValue result;
    // OSR entry 进入的 JIT 代码抛出了未捕获异常：本帧已死，展开时应直接从调用者开始找处理器
    bool frameIsDead = false;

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
                    cb->callCount++;
                    // 刚升级到 JIT：从函数开头切换到 JIT 代码执行本帧（重新执行 enter 无副作用）
                    if (checkTierUp(cb, vm.options.entryWeight) && cb->bestJITCode()->canEnterAt(0)) {
                        try {
                            result = cb->bestJITCode()->execute(vm, fp, 0);
                        } catch (const JSException&) {
                            frameIsDead = true;
                            throw;
                        }
                        goto doReturn;
                    }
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
                    PROFILE_ARITH(4, a, b);
                    NEXT(add);
                }
                case OpcodeID::op_sub: {
                    JSValue a = GET(2), b = GET(3);
                    int32_t r;
                    if (a.isInt32() && b.isInt32() && !__builtin_sub_overflow(a.asInt32(), b.asInt32(), &r))
                        REG(1) = JSValue::int32(r);
                    else
                        REG(1) = JSValue::number(toNumber(vm, a) - toNumber(vm, b));
                    PROFILE_ARITH(4, a, b);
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
                    PROFILE_ARITH(4, a, b);
                    NEXT(mul);
                }
                case OpcodeID::op_div: {
                    JSValue a = GET(2), b = GET(3);
                    REG(1) = JSValue::number(toNumber(vm, a) / toNumber(vm, b));
                    PROFILE_ARITH(4, a, b);
                    NEXT(div);
                }
                case OpcodeID::op_mod: {
                    JSValue a = GET(2), b = GET(3);
                    if (a.isInt32() && b.isInt32() && a.asInt32() > 0 && b.asInt32() > 0)
                        REG(1) = JSValue::int32(a.asInt32() % b.asInt32());
                    else
                        REG(1) = JSValue::number(std::fmod(toNumber(vm, a), toNumber(vm, b)));
                    PROFILE_ARITH(4, a, b);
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
                case OpcodeID::op_loop_hint:
                    // OSR entry：长时间运行的循环直接在循环头切换到 JIT 代码，不必等函数下次被调用
                    if (checkTierUp(cb, vm.options.loopWeight) && cb->bestJITCode()->canEnterAt(pc)) {
                        vm.logTierUp("osr-entry: " + cb->name() + " at bc#" + std::to_string(pc));
                        try {
                            result = cb->bestJITCode()->execute(vm, fp, pc);
                        } catch (const JSException&) {
                            frameIsDead = true;
                            throw;
                        }
                        goto doReturn;
                    }
                    NEXT(loop_hint);
                case OpcodeID::op_end:
                case OpcodeID::op_ret: {
                    result = GET(1);
                doReturn:
                    // 入口帧：返回到 C++ 调用者
                    if (fp[CallFrameSlot::returnPC].asInt32() == -1) return result;
                    // 普通帧：弹出本帧，回到调用者的 call 指令，把结果写进它的 dst
                    JSValue thisV = fp[CallFrameSlot::thisArgument];
                    pc = fp[CallFrameSlot::returnPC].asInt32();
                    fp = begin() + fp[CallFrameSlot::callerFrame].asInt32();
                    cb = codeBlockOf(fp);
                    ins = cb->instructions();
                    m_sp = fp - cb->numCalleeLocals();
                    // new F()：构造函数没有返回对象时，结果是新建的 this
                    if (static_cast<OpcodeID>(ins[pc]) == OpcodeID::op_construct && !isObject(result)) result = thisV;
                    REG(1) = result;
                    PROFILE_RESULT(5);
                    NEXT(call);
                }

                // ---------------- 函数调用与闭包（第 11 步）、构造（第 12 步）----------------
                case OpcodeID::op_call:
                case OpcodeID::op_construct: {
                    bool isConstruct = static_cast<OpcodeID>(ins[pc]) == OpcodeID::op_construct;
                    JSValue calleeV = GET(2);
                    int argc = OPERAND(3);  // 含 this
                    JSValue* newFp = fp + OPERAND(4);
                    if (!isFunction(calleeV))
                        throwError(vm, "TypeError", toString(vm, calleeV) + (isConstruct ? " is not a constructor" : " is not a function"));
                    JSFunction* f = asFunction(calleeV);
                    // 被调者已有 JIT 代码：交给 callFromJIT（在 C++ 栈上递归执行，返回后回到这里）
                    if (!f->isNative() && f->executable()->codeBlock(vm)->bestJITCode()) {
                        REG(1) = callFromJIT(fp, cb, calleeV, argc, OPERAND(4), isConstruct);
                        PROFILE_RESULT(5);
                        NEXT(call);
                    }
                    if (isConstruct) newFp[CallFrameSlot::thisArgument] = JSValue::cell(createThisForConstruct(vm, calleeV));
                    if (f->isNative()) {
                        JSValue r = f->native()(vm, newFp[CallFrameSlot::thisArgument],
                                                newFp + CallFrameSlot::firstArgument, argc - 1);
                        if (isConstruct && !isObject(r)) r = newFp[CallFrameSlot::thisArgument];
                        REG(1) = r;
                        PROFILE_RESULT(5);
                        NEXT(call);
                    }
                    CodeBlock* calleeCB = f->executable()->codeBlock(vm);
                    newFp = arityFixup(newFp, argc, calleeCB);
                    newFp[CallFrameSlot::callerFrame] = JSValue::int32(static_cast<int32_t>(fp - begin()));
                    newFp[CallFrameSlot::returnPC] = JSValue::int32(pc);
                    newFp[CallFrameSlot::codeBlock] = JSValue::cell(calleeCB);
                    newFp[CallFrameSlot::callee] = calleeV;
                    newFp[CallFrameSlot::argumentCount] = JSValue::int32(argc);
                    // 不递归 C++：只切换 fp/cb/pc，继续同一个分派循环
                    fp = newFp;
                    cb = calleeCB;
                    ins = cb->instructions();
                    pc = 0;
                    break;
                }
                case OpcodeID::op_new_func:
                    REG(1) = JSValue::cell(JSFunction::create(vm, cb->functionDecl(OPERAND(3)), GET(2)));
                    NEXT(new_func);
                case OpcodeID::op_get_scope: {
                    JSValue c = fp[CallFrameSlot::callee];
                    REG(1) = isFunction(c) ? asFunction(c)->scope() : JSValue::undefined();
                    NEXT(get_scope);
                }
                case OpcodeID::op_create_lexical_environment:
                    REG(1) = JSValue::cell(JSLexicalEnvironment::create(vm, GET(2), OPERAND(3)));
                    NEXT(create_lexical_environment);
                case OpcodeID::op_resolve_scope: {
                    JSValue s = GET(2);
                    for (int i = 0; i < OPERAND(3); ++i) s = static_cast<JSLexicalEnvironment*>(s.asCell())->parent();
                    REG(1) = s;
                    NEXT(resolve_scope);
                }
                case OpcodeID::op_get_closure_var:
                    REG(1) = static_cast<JSLexicalEnvironment*>(GET(2).asCell())->slot(OPERAND(3));
                    PROFILE_RESULT(4);
                    NEXT(get_closure_var);
                case OpcodeID::op_put_closure_var: {
                    auto* env = static_cast<JSLexicalEnvironment*>(GET(1).asCell());
                    JSValue v = GET(3);
                    env->slot(OPERAND(2)) = v;
                    vm.heap.writeBarrier(env, v);
                    NEXT(put_closure_var);
                }

                // ---------------- 对象与属性访问（第 10 步加入内联缓存）----------------
                case OpcodeID::op_new_object:
                    REG(1) = JSValue::cell(constructEmptyObject(vm));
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
                    PROFILE_RESULT(4);
                    NEXT(get_by_id);
                case OpcodeID::op_put_by_id:
                    putByIdWithCache(vm, cb->metadata(OPERAND(4)), GET(1), cb->identifier(OPERAND(2)), GET(3));
                    NEXT(put_by_id);
                case OpcodeID::op_get_by_val: {
                    JSValue base = GET(2), key = GET(3);
                    REG(1) = getByVal(vm, base, key);
                    PROFILE_ARITH(4, base, key);
                    NEXT(get_by_val);
                }
                case OpcodeID::op_put_by_val: {
                    JSValue base = GET(1), key = GET(2);
                    Metadata& md = cb->metadata(OPERAND(4));
                    md.lhsType |= speculationFromValue(base);
                    md.rhsType |= speculationFromValue(key);
                    putByVal(vm, base, key, GET(3));
                    NEXT(put_by_val);
                }
                case OpcodeID::op_del_by_id:
                    REG(1) = JSValue::boolean(deleteById(vm, GET(2), cb->identifier(OPERAND(3))));
                    NEXT(del_by_id);
                case OpcodeID::op_del_by_val:
                    REG(1) = JSValue::boolean(deleteByVal(vm, GET(2), GET(3)));
                    NEXT(del_by_val);
                case OpcodeID::op_instanceof: REG(1) = JSValue::boolean(jsInstanceOf(vm, GET(2), GET(3))); NEXT(instanceof);
                case OpcodeID::op_in_: REG(1) = JSValue::boolean(jsIn(vm, GET(2), GET(3))); NEXT(in_);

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
                    PROFILE_RESULT(3);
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
            if (frameIsDead) {
                // JIT 代码已经在本帧内处理过（或确认没有）异常处理器：直接弹出本帧
                frameIsDead = false;
                if (fp[CallFrameSlot::returnPC].asInt32() == -1) throw;
                pc = fp[CallFrameSlot::returnPC].asInt32();
                fp = begin() + fp[CallFrameSlot::callerFrame].asInt32();
                cb = codeBlockOf(fp);
                ins = cb->instructions();
            }
            annotateExceptionLine(vm, cb, pc);
            // 逐帧展开：在当前帧找覆盖 pc 的处理器；找不到就弹出本帧，到调用者的 call 指令处继续找，
            // 直到入口帧（再交给 C++ 调用者）
            for (;;) {
                int target = cb->handlerFor(pc);
                if (target >= 0) {
                    pc = target;
                    m_sp = fp - cb->numCalleeLocals();
                    break;
                }
                if (fp[CallFrameSlot::returnPC].asInt32() == -1) throw;
                pc = fp[CallFrameSlot::returnPC].asInt32();
                fp = begin() + fp[CallFrameSlot::callerFrame].asInt32();
                cb = codeBlockOf(fp);
                ins = cb->instructions();
            }
        }
    }
}

}  // namespace JSC
