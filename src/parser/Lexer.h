// 词法分析器：把源码切分成 Token（对应 JSC 的 parser/Lexer.h）。
#pragma once
#include <stdexcept>
#include <string>
#include <vector>

namespace JSC {

enum class Tok {
    End, Number, String, Identifier,
    // 关键字
    Var, Let, Const, Function, Return, If, Else, While, Do, For, Break, Continue,
    True, False, Null, Undefined, This, New, Typeof, Delete, Instanceof, In, Throw, Try, Catch, Finally,
    // 标点与运算符
    LParen, RParen, LBrace, RBrace, LBracket, RBracket, Comma, Semicolon, Colon, Dot, Question,
    Plus, Minus, Star, Slash, Percent, PlusPlus, MinusMinus,
    Assign, PlusAssign, MinusAssign, StarAssign, SlashAssign, PercentAssign,
    Eq, NotEq, StrictEq, StrictNotEq, Less, LessEq, Greater, GreaterEq,
    AndAnd, OrOr, Not, BitAnd, BitOr, BitXor, BitNot, Shl, Shr, UShr,
};

struct Token {
    Tok type = Tok::End;
    std::string text;      // 标识符名 / 字符串内容
    double number = 0;
    int line = 1;
    bool newlineBefore = false;  // 用于自动分号插入（ASI）
};

struct SyntaxError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Lexer {
public:
    explicit Lexer(std::string src) : m_src(std::move(src)) {}
    Token next();
    // 一次性切分全部 token（末尾带 End）
    std::vector<Token> tokenize();

private:
    void skipWhitespaceAndComments(bool& sawNewline);
    char peek(size_t o = 0) const { return m_pos + o < m_src.size() ? m_src[m_pos + o] : '\0'; }
    std::string m_src;
    size_t m_pos = 0;
    int m_line = 1;
};

}  // namespace JSC
