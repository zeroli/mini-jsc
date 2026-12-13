#include "parser/Lexer.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace JSC {

static const std::unordered_map<std::string, Tok>& keywords() {
    static const std::unordered_map<std::string, Tok> k = {
        {"var", Tok::Var}, {"let", Tok::Let}, {"const", Tok::Const}, {"function", Tok::Function},
        {"return", Tok::Return}, {"if", Tok::If}, {"else", Tok::Else}, {"while", Tok::While},
        {"do", Tok::Do}, {"for", Tok::For}, {"break", Tok::Break}, {"continue", Tok::Continue},
        {"true", Tok::True}, {"false", Tok::False}, {"null", Tok::Null},
        {"undefined", Tok::Undefined}, {"this", Tok::This}, {"new", Tok::New},
        {"typeof", Tok::Typeof}, {"delete", Tok::Delete}, {"instanceof", Tok::Instanceof}, {"in", Tok::In},
        {"throw", Tok::Throw}, {"try", Tok::Try},
        {"catch", Tok::Catch}, {"finally", Tok::Finally},
    };
    return k;
}

void Lexer::skipWhitespaceAndComments(bool& nl) {
    for (;;) {
        char c = peek();
        if (c == '\n') { nl = true; ++m_line; ++m_pos; }
        else if (c == ' ' || c == '\t' || c == '\r') ++m_pos;
        else if (c == '/' && peek(1) == '/') { while (peek() && peek() != '\n') ++m_pos; }
        else if (c == '/' && peek(1) == '*') {
            m_pos += 2;
            while (peek() && !(peek() == '*' && peek(1) == '/')) {
                if (peek() == '\n') { nl = true; ++m_line; }
                ++m_pos;
            }
            if (!peek()) throw SyntaxError("unterminated comment");
            m_pos += 2;
        } else return;
    }
}

Token Lexer::next() {
    Token t;
    skipWhitespaceAndComments(t.newlineBefore);
    t.line = m_line;
    char c = peek();
    if (!c) return t;
    if (std::isdigit((unsigned char)c) || (c == '.' && std::isdigit((unsigned char)peek(1)))) {
        const char* start = m_src.c_str() + m_pos;
        char* end;
        if (c == '0' && (peek(1) == 'x' || peek(1) == 'X'))
            t.number = (double)std::strtoull(start + 2, &end, 16);
        else
            t.number = std::strtod(start, &end);
        m_pos += end - start;
        t.type = Tok::Number;
        return t;
    }
    if (std::isalpha((unsigned char)c) || c == '_' || c == '$') {
        size_t s = m_pos;
        while (std::isalnum((unsigned char)peek()) || peek() == '_' || peek() == '$') ++m_pos;
        t.text = m_src.substr(s, m_pos - s);
        auto it = keywords().find(t.text);
        t.type = it != keywords().end() ? it->second : Tok::Identifier;
        return t;
    }
    if (c == '"' || c == '\'') {
        ++m_pos;
        while (peek() != c) {
            char ch = peek();
            if (!ch || ch == '\n') throw SyntaxError("unterminated string");
            ++m_pos;
            if (ch == '\\') {
                char e = peek();
                ++m_pos;
                switch (e) {
                case 'n': ch = '\n'; break;
                case 't': ch = '\t'; break;
                case 'r': ch = '\r'; break;
                case '0': ch = '\0'; break;
                default: ch = e;
                }
            }
            t.text += ch;
        }
        ++m_pos;
        t.type = Tok::String;
        return t;
    }
    // 运算符：最长匹配（长的排在前面）
    struct Op { const char* s; Tok t; };
    static const Op ops[] = {
        {">>>", Tok::UShr}, {"===", Tok::StrictEq}, {"!==", Tok::StrictNotEq},
        {"==", Tok::Eq}, {"!=", Tok::NotEq}, {"<=", Tok::LessEq}, {">=", Tok::GreaterEq},
        {"&&", Tok::AndAnd}, {"||", Tok::OrOr}, {"++", Tok::PlusPlus}, {"--", Tok::MinusMinus},
        {"+=", Tok::PlusAssign}, {"-=", Tok::MinusAssign}, {"*=", Tok::StarAssign},
        {"/=", Tok::SlashAssign}, {"%=", Tok::PercentAssign}, {"<<", Tok::Shl}, {">>", Tok::Shr},
        {"(", Tok::LParen}, {")", Tok::RParen}, {"{", Tok::LBrace}, {"}", Tok::RBrace},
        {"[", Tok::LBracket}, {"]", Tok::RBracket}, {",", Tok::Comma}, {";", Tok::Semicolon},
        {":", Tok::Colon}, {".", Tok::Dot}, {"?", Tok::Question}, {"+", Tok::Plus},
        {"-", Tok::Minus}, {"*", Tok::Star}, {"/", Tok::Slash}, {"%", Tok::Percent},
        {"=", Tok::Assign}, {"<", Tok::Less}, {">", Tok::Greater}, {"!", Tok::Not},
        {"&", Tok::BitAnd}, {"|", Tok::BitOr}, {"^", Tok::BitXor}, {"~", Tok::BitNot},
    };
    for (auto& op : ops) {
        size_t n = std::strlen(op.s);
        if (m_src.compare(m_pos, n, op.s) == 0) {
            m_pos += n;
            t.type = op.t;
            t.text = op.s;
            return t;
        }
    }
    throw SyntaxError(std::string("unexpected character '") + c + "' at line " + std::to_string(m_line));
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> out;
    for (;;) {
        out.push_back(next());
        if (out.back().type == Tok::End) return out;
    }
}

}  // namespace JSC
