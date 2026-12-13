#include <cstdio>
#include <cstring>

#include "bytecode/UnlinkedCodeBlock.h"
#include "runtime/JSValue.h"

namespace JSC {

static const OpcodeInfo s_opcodeInfo[] = {
#define V(name, fmt) {#name, fmt, 1 + static_cast<int>(sizeof(fmt) - 1)},
    FOR_EACH_OPCODE(V)
#undef V
};

const OpcodeInfo& opcodeInfo(OpcodeID op) { return s_opcodeInfo[static_cast<int>(op)]; }

int UnlinkedCodeBlock::lineForOffset(int offset) const {
    int line = 0;
    for (auto& e : lineTable) {
        if (e.first > offset) break;
        line = e.second;
    }
    return line;
}

std::string registerName(int32_t r) {
    if (isConstantRegister(r)) return "k" + std::to_string(r - FirstConstantRegisterIndex);
    if (r < 0) return "loc" + std::to_string(-1 - r);
    if (r == CallFrameSlot::thisArgument) return "this";
    if (r >= CallFrameSlot::firstArgument) return "arg" + std::to_string(r - CallFrameSlot::firstArgument);
    return "hdr" + std::to_string(r);
}

static std::string constantText(const ConstantValue& c) {
    switch (c.kind) {
    case ConstantValue::Undefined: return "undefined";
    case ConstantValue::Null: return "null";
    case ConstantValue::True: return "true";
    case ConstantValue::False: return "false";
    case ConstantValue::Number: return numberToString(c.number);
    case ConstantValue::String: return "\"" + c.string + "\"";
    }
    return "?";
}

// 反汇编，格式类似 JSC 的 --dumpBytecodes：
//   [   0] enter
//   [   1] add loc0, arg0, k0(1)
std::string dumpBytecode(const UnlinkedCodeBlock& cb) {
    std::string out = cb.name + ": " + std::to_string(cb.instructions.size()) + " words, " +
                      std::to_string(cb.numParameters) + " params, " + std::to_string(cb.numCalleeLocals) +
                      " locals, " + std::to_string(cb.numMetadata) + " metadata\n";
    const auto& ins = cb.instructions;
    for (size_t pc = 0; pc < ins.size();) {
        auto op = static_cast<OpcodeID>(ins[pc]);
        const OpcodeInfo& info = opcodeInfo(op);
        char head[32];
        std::snprintf(head, sizeof head, "[%4d] ", static_cast<int>(pc));
        std::string line = std::string(head) + info.name;
        while (!line.empty() && line.back() == '_') line.pop_back();
        for (int i = 0; info.format[i]; ++i) {
            int32_t v = ins[pc + 1 + i];
            line += i ? ", " : " ";
            switch (info.format[i]) {
            case 'r':
                line += registerName(v);
                if (isConstantRegister(v)) line += "(" + constantText(cb.constants[v - FirstConstantRegisterIndex]) + ")";
                break;
            case 'j': line += "->" + std::to_string(static_cast<int>(pc) + v); break;
            case 'i': line += "id" + std::to_string(v) + "(" + cb.identifiers[v] + ")"; break;
            case 'f': line += "f" + std::to_string(v) + "(" + cb.functions[v]->name + ")"; break;
            case 'm': line += "md" + std::to_string(v); break;
            default: line += std::to_string(v);
            }
        }
        out += line + "\n";
        pc += info.length;
    }
    for (auto& h : cb.handlers)
        out += "  handler [" + std::to_string(h.start) + ", " + std::to_string(h.end) + ") -> " +
               std::to_string(h.target) + "\n";
    return out;
}

}  // namespace JSC
