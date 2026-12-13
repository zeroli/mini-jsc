// 字节码指令集（对应 JSC 的 bytecode/BytecodeList.rb）。
//
// 每条指令 = 操作码 + 若干 int32 操作数，格式由一个字符串描述：
//   r  寄存器（VirtualRegister）：<0 局部变量/临时；>=0 帧头/this/参数；>=2^30 常量
//   j  相对跳转偏移（相对于本指令起始位置）
//   i  标识符表下标      f  函数表下标
//   n  立即数整数        m  Metadata 下标（内联缓存/剖析信息）
#pragma once
#include <cstdint>

namespace JSC {

#define FOR_EACH_OPCODE(V)                                                 \
    V(enter, "")              /* 函数入口：局部变量初始化为 undefined */    \
    V(mov, "rr")              /* dst, src */                               \
    V(add, "rrrm")            /* dst, lhs, rhs, arithProfile */            \
    V(sub, "rrrm")                                                         \
    V(mul, "rrrm")                                                         \
    V(div, "rrrm")                                                         \
    V(mod, "rrrm")                                                         \
    V(bitand, "rrr")                                                       \
    V(bitor, "rrr")                                                        \
    V(bitxor, "rrr")                                                       \
    V(lshift, "rrr")                                                       \
    V(rshift, "rrr")                                                       \
    V(urshift, "rrr")                                                      \
    V(negate, "rr")                                                        \
    V(bitnot, "rr")                                                        \
    V(not_, "rr")                                                          \
    V(to_number, "rr")                                                     \
    V(typeof_, "rr")                                                       \
    V(inc, "r")                                                            \
    V(dec, "r")                                                            \
    V(eq, "rrr")                                                           \
    V(neq, "rrr")                                                          \
    V(stricteq, "rrr")                                                     \
    V(nstricteq, "rrr")                                                    \
    V(less, "rrr")                                                         \
    V(lesseq, "rrr")                                                       \
    V(greater, "rrr")                                                      \
    V(greatereq, "rrr")                                                    \
    V(jmp, "j")                                                            \
    V(jtrue, "rj")                                                         \
    V(jfalse, "rj")                                                        \
    V(loop_hint, "")          /* 循环回边：分层编译计数、OSR entry 点 */     \
    V(ret, "r")                                                            \
    V(new_object, "r")                                                     \
    V(new_array, "rrn")       /* dst, 第一个元素寄存器, 元素个数 */          \
    V(get_by_id, "rrim")      /* dst, base, 属性名, IC */                   \
    V(put_by_id, "rirm")      /* base, 属性名, value, IC */                 \
    V(get_by_val, "rrrm")     /* dst, base, key, profile */                 \
    V(put_by_val, "rrrm")     /* base, key, value, profile */               \
    V(del_by_id, "rri")                                                    \
    V(del_by_val, "rrr")                                                   \
    V(instanceof, "rrr")                                                   \
    V(in_, "rrr")                                                          \
    V(get_global, "rim")      /* dst, 名字, IC；不存在则抛 ReferenceError */  \
    V(try_get_global, "rim")  /* 同上，但不存在时得到 undefined（typeof 用）*/\
    V(put_global, "irm")      /* 名字, value, IC */                         \
    V(new_func, "rrf")        /* dst, 捕获的作用域, 函数下标 */              \
    V(call, "rrnrm")          /* dst, callee, argc(含this), 新帧寄存器, 剖析 */ \
    V(construct, "rrnrm")     /* 同 call；this 由 construct 按 callee.prototype 创建 */ \
    V(get_scope, "r")         /* dst = 当前函数的闭包作用域 */               \
    V(create_lexical_environment, "rrn") /* dst, 父作用域, 槽位数 */          \
    V(resolve_scope, "rrn")   /* dst, 起始作用域, 向外跳的层数 */             \
    V(get_closure_var, "rrnm") /* dst, scope, 槽位, profile */              \
    V(put_closure_var, "rnr") /* scope, 槽位, value */                      \
    V(throw_, "r")                                                         \
    V(catch_, "r")            /* 异常处理入口：dst = 当前异常 */             \
    V(end, "r")               /* 程序结束，返回完成值 */

enum class OpcodeID : int32_t {
#define V(name, fmt) op_##name,
    FOR_EACH_OPCODE(V)
#undef V
    NumOpcodes
};

struct OpcodeInfo {
    const char* name;
    const char* format;
    int length;  // 含操作码本身
};

const OpcodeInfo& opcodeInfo(OpcodeID op);

// VirtualRegister 编码（与 JSC 相同）
constexpr int32_t FirstConstantRegisterIndex = 0x40000000;
// 调用帧头（CallFrameSlot），从 fp 向高地址：
//   0 callerFrame | 1 returnPC | 2 codeBlock | 3 callee | 4 argumentCountIncludingThis
//   5 this | 6.. 参数
namespace CallFrameSlot {
constexpr int callerFrame = 0;
constexpr int returnPC = 1;
constexpr int codeBlock = 2;
constexpr int callee = 3;
constexpr int argumentCount = 4;
constexpr int thisArgument = 5;
constexpr int firstArgument = 6;
}  // namespace CallFrameSlot
constexpr int CallFrameHeaderSize = 5;

inline int32_t virtualRegisterForLocal(int i) { return -1 - i; }
inline int32_t virtualRegisterForArgument(int i) { return CallFrameSlot::thisArgument + i; }  // 0 = this
inline bool isConstantRegister(int32_t r) { return r >= FirstConstantRegisterIndex; }

}  // namespace JSC
