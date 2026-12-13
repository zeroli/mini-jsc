// 递归下降语法分析器（对应 JSC 的 parser/Parser.h）。
// 表达式部分使用“优先级爬升”处理二元运算符。
#pragma once
#include "parser/Nodes.h"

namespace JSC {

class Parser {
public:
    explicit Parser(const std::string& src);
    // 解析整个程序，返回 isProgram=true 的 FunctionNode
    std::shared_ptr<FunctionNode> parseProgram();

private:
    NodePtr statement();
    NodePtr varDeclaration(bool requireSemicolon);
    NodePtr block();
    std::shared_ptr<FunctionNode> functionRest(std::string name);
    NodePtr expression();               // 逗号表达式
    NodePtr assignment();
    NodePtr conditional();
    NodePtr binary(int minPrec);
    NodePtr unary();
    NodePtr postfix();
    NodePtr callOrMember(NodePtr e, bool allowCall);
    NodePtr primary();
    void consumeSemicolon();

    const Token& cur() const { return m_toks[m_i]; }
    const Token& peekTok(size_t o = 1) const { return m_toks[std::min(m_i + o, m_toks.size() - 1)]; }
    bool at(Tok t) const { return cur().type == t; }
    bool eat(Tok t) { if (at(t)) { ++m_i; return true; } return false; }
    Token expect(Tok t, const char* what);
    [[noreturn]] void fail(const std::string& msg);

    std::vector<Token> m_toks;
    size_t m_i = 0;
    FunctionNode* m_func = nullptr;  // 当前所在函数，用于收集 var 声明
};

std::shared_ptr<FunctionNode> parse(const std::string& src);

}  // namespace JSC
