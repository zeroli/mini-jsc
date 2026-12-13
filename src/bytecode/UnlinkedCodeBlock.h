// UnlinkedCodeBlock：字节码生成器的输出（对应 JSC 的 bytecode/UnlinkedCodeBlock.h）。
// “未链接”指它与具体 VM/全局对象无关：常量只是字面量描述，属性名只是字符串。
// 运行前由 CodeBlock 把它“链接”成真正的 JSValue 常量、Identifier 和 Metadata。
#pragma once
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bytecode/Opcodes.h"
#include "parser/Nodes.h"

namespace JSC {

struct ConstantValue {
    enum Kind { Undefined, Null, True, False, Number, String } kind;
    double number = 0;
    std::string string;
    ConstantValue(Kind k, double n = 0, std::string s = {}) : kind(k), number(n), string(std::move(s)) {}
    bool operator==(const ConstantValue& o) const {
        if (kind != o.kind) return false;
        if (kind == Number) return number == o.number && std::signbit(number) == std::signbit(o.number);
        if (kind == String) return string == o.string;
        return true;
    }
};

// 异常处理表项：[start, end) 内抛出的异常跳到 target
struct HandlerInfo {
    int start, end, target;
};

struct UnlinkedCodeBlock {
    std::string name;
    bool isProgram = false;
    int numParameters = 1;      // 含 this
    int numVars = 0;            // 局部变量占用的寄存器数
    int numCalleeLocals = 0;    // 帧需要的局部寄存器总数（变量 + 临时）
    std::vector<int32_t> instructions;
    std::vector<ConstantValue> constants;
    std::vector<std::string> identifiers;
    std::vector<std::shared_ptr<FunctionNode>> functions;
    std::vector<HandlerInfo> handlers;
    std::vector<std::pair<int, int>> lineTable;  // (bytecodeOffset, line)
    int numMetadata = 0;
    std::vector<std::string> localNames;  // 调试/反汇编用：局部寄存器 i 对应的变量名

    // ---- 闭包（第 11 步）----
    // 本函数体内可见的闭包作用域链（由内向外）：每层是“变量名 → 槽位”。
    // 若本函数有自己的作用域对象，第 0 层就是它。内层函数以此作为外层作用域链。
    std::vector<std::map<std::string, int>> scopeChain;
    bool needsLexicalEnvironment = false;  // 有变量被内层函数捕获
    int numClosureVars = 0;
    int scopeRegister = 0;                 // 保存当前作用域的寄存器

    int lineForOffset(int offset) const;
};

std::string dumpBytecode(const UnlinkedCodeBlock& cb);
std::string registerName(int32_t r);

}  // namespace JSC
