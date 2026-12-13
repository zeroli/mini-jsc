#include "parser/Parser.h"

#include <algorithm>

#include "runtime/JSValue.h"

namespace JSC {

Parser::Parser(const std::string& src) : m_toks(Lexer(src).tokenize()) {}

void Parser::fail(const std::string& msg) {
    throw SyntaxError("SyntaxError: " + msg + " (line " + std::to_string(cur().line) + ")");
}

Token Parser::expect(Tok t, const char* what) {
    if (!at(t)) fail(std::string("expected ") + what);
    return m_toks[m_i++];
}

// 自动分号插入：遇到 ';' 吃掉；遇到 '}'、文件结束或前面有换行，视为有分号
void Parser::consumeSemicolon() {
    if (eat(Tok::Semicolon)) return;
    if (at(Tok::RBrace) || at(Tok::End) || cur().newlineBefore) return;
    fail("expected ';'");
}

std::shared_ptr<FunctionNode> Parser::parseProgram() {
    auto prog = std::make_shared<FunctionNode>();
    prog->isProgram = true;
    prog->name = "<program>";
    m_func = prog.get();
    while (!at(Tok::End)) prog->body.push_back(statement());
    return prog;
}

static void addVar(FunctionNode* f, const std::string& n) {
    if (std::find(f->vars.begin(), f->vars.end(), n) == f->vars.end() &&
        std::find(f->params.begin(), f->params.end(), n) == f->params.end())
        f->vars.push_back(n);
}

NodePtr Parser::block() {
    expect(Tok::LBrace, "'{'");
    auto b = std::make_unique<BlockNode>();
    while (!at(Tok::RBrace)) {
        if (at(Tok::End)) fail("unexpected end of input");
        b->body.push_back(statement());
    }
    ++m_i;
    return b;
}

NodePtr Parser::varDeclaration(bool requireSemicolon) {
    ++m_i;  // var / let / const
    auto d = std::make_unique<VarDeclNode>();
    d->line = cur().line;
    do {
        std::string name = expect(Tok::Identifier, "identifier").text;
        addVar(m_func, name);
        NodePtr init;
        if (eat(Tok::Assign)) init = assignment();
        d->decls.emplace_back(name, std::move(init));
    } while (eat(Tok::Comma));
    if (requireSemicolon) consumeSemicolon();
    return d;
}

std::shared_ptr<FunctionNode> Parser::functionRest(std::string name) {
    auto f = std::make_shared<FunctionNode>();
    f->name = std::move(name);
    f->line = cur().line;
    expect(Tok::LParen, "'('");
    if (!at(Tok::RParen)) {
        do f->params.push_back(expect(Tok::Identifier, "parameter name").text);
        while (eat(Tok::Comma));
    }
    expect(Tok::RParen, "')'");
    FunctionNode* saved = m_func;
    m_func = f.get();
    expect(Tok::LBrace, "'{'");
    while (!at(Tok::RBrace)) {
        if (at(Tok::End)) fail("unexpected end of input");
        f->body.push_back(statement());
    }
    ++m_i;
    m_func = saved;
    return f;
}

NodePtr Parser::statement() {
    int line = cur().line;
    NodePtr s;
    switch (cur().type) {
    case Tok::LBrace: s = block(); break;
    case Tok::Semicolon: ++m_i; s = std::make_unique<JumpNode>(NodeKind::Empty); break;
    case Tok::Var: case Tok::Let: case Tok::Const: s = varDeclaration(true); break;
    case Tok::Function: {
        ++m_i;
        std::string name = expect(Tok::Identifier, "function name").text;
        auto f = functionRest(name);
        addVar(m_func, name);
        m_func->functions.push_back(f);
        s = std::make_unique<FunctionExprNode>(f, NodeKind::FunctionDecl);
        break;
    }
    case Tok::If: {
        ++m_i;
        auto n = std::make_unique<IfNode>();
        expect(Tok::LParen, "'('");
        n->test = expression();
        expect(Tok::RParen, "')'");
        n->then = statement();
        if (eat(Tok::Else)) n->otherwise = statement();
        s = std::move(n);
        break;
    }
    case Tok::While: {
        ++m_i;
        auto n = std::make_unique<LoopNode>(NodeKind::While);
        expect(Tok::LParen, "'('");
        n->test = expression();
        expect(Tok::RParen, "')'");
        n->body = statement();
        s = std::move(n);
        break;
    }
    case Tok::Do: {
        ++m_i;
        auto n = std::make_unique<LoopNode>(NodeKind::DoWhile);
        n->body = statement();
        expect(Tok::While, "'while'");
        expect(Tok::LParen, "'('");
        n->test = expression();
        expect(Tok::RParen, "')'");
        eat(Tok::Semicolon);
        s = std::move(n);
        break;
    }
    case Tok::For: {
        ++m_i;
        auto n = std::make_unique<LoopNode>(NodeKind::For);
        expect(Tok::LParen, "'('");
        if (at(Tok::Var) || at(Tok::Let) || at(Tok::Const)) n->init = varDeclaration(false);
        else if (!at(Tok::Semicolon)) n->init = std::make_unique<ExprStmtNode>(expression());
        expect(Tok::Semicolon, "';'");
        if (!at(Tok::Semicolon)) n->test = expression();
        expect(Tok::Semicolon, "';'");
        if (!at(Tok::RParen)) n->update = expression();
        expect(Tok::RParen, "')'");
        n->body = statement();
        s = std::move(n);
        break;
    }
    case Tok::Break: case Tok::Continue:
        s = std::make_unique<JumpNode>(at(Tok::Break) ? NodeKind::Break : NodeKind::Continue);
        ++m_i;
        consumeSemicolon();
        break;
    case Tok::Return: case Tok::Throw: {
        bool isThrow = at(Tok::Throw);
        ++m_i;
        NodePtr v;
        if (!at(Tok::Semicolon) && !at(Tok::RBrace) && !at(Tok::End) && !cur().newlineBefore)
            v = expression();
        else if (isThrow) fail("throw requires an expression");
        consumeSemicolon();
        s = std::make_unique<ReturnNode>(isThrow ? NodeKind::Throw : NodeKind::Return, std::move(v));
        break;
    }
    case Tok::Try: {
        ++m_i;
        auto n = std::make_unique<TryNode>();
        n->block = block();
        if (eat(Tok::Catch)) {
            expect(Tok::LParen, "'('");
            n->catchName = expect(Tok::Identifier, "identifier").text;
            addVar(m_func, n->catchName);
            expect(Tok::RParen, "')'");
            n->catchBlock = block();
        }
        if (eat(Tok::Finally)) n->finallyBlock = block();
        if (!n->catchBlock && !n->finallyBlock) fail("try without catch or finally");
        s = std::move(n);
        break;
    }
    default:
        s = std::make_unique<ExprStmtNode>(expression());
        consumeSemicolon();
    }
    s->line = line;
    return s;
}

NodePtr Parser::expression() {
    NodePtr e = assignment();
    if (!at(Tok::Comma)) return e;
    auto c = std::make_unique<CommaNode>();
    c->exprs.push_back(std::move(e));
    while (eat(Tok::Comma)) c->exprs.push_back(assignment());
    return c;
}

static bool isAssignOp(Tok t) {
    return t == Tok::Assign || t == Tok::PlusAssign || t == Tok::MinusAssign ||
           t == Tok::StarAssign || t == Tok::SlashAssign || t == Tok::PercentAssign;
}

static bool isLValue(const Node* n) {
    return n->kind == NodeKind::Identifier || n->kind == NodeKind::Member || n->kind == NodeKind::Index;
}

NodePtr Parser::assignment() {
    int line = cur().line;
    NodePtr lhs = conditional();
    if (isAssignOp(cur().type)) {
        Tok op = cur().type;
        if (!isLValue(lhs.get())) fail("invalid assignment target");
        ++m_i;
        auto a = std::make_unique<AssignNode>(op, std::move(lhs), assignment());
        a->line = line;
        return a;
    }
    return lhs;
}

NodePtr Parser::conditional() {
    NodePtr t = binary(0);
    if (!eat(Tok::Question)) return t;
    NodePtr a = assignment();
    expect(Tok::Colon, "':'");
    NodePtr b = assignment();
    return std::make_unique<ConditionalNode>(std::move(t), std::move(a), std::move(b));
}

// 二元运算符优先级（越大越紧）；-1 表示不是二元运算符
static int precedence(Tok t) {
    switch (t) {
    case Tok::OrOr: return 1;
    case Tok::AndAnd: return 2;
    case Tok::BitOr: return 3;
    case Tok::BitXor: return 4;
    case Tok::BitAnd: return 5;
    case Tok::Eq: case Tok::NotEq: case Tok::StrictEq: case Tok::StrictNotEq: return 6;
    case Tok::Less: case Tok::LessEq: case Tok::Greater: case Tok::GreaterEq:
    case Tok::Instanceof: case Tok::In: return 7;
    case Tok::Shl: case Tok::Shr: case Tok::UShr: return 8;
    case Tok::Plus: case Tok::Minus: return 9;
    case Tok::Star: case Tok::Slash: case Tok::Percent: return 10;
    default: return -1;
    }
}

NodePtr Parser::binary(int minPrec) {
    NodePtr lhs = unary();
    for (;;) {
        Tok op = cur().type;
        int p = precedence(op);
        if (p < 0 || p < minPrec) return lhs;
        int line = cur().line;
        ++m_i;
        NodePtr rhs = binary(p + 1);  // 左结合
        NodeKind k = (op == Tok::AndAnd || op == Tok::OrOr) ? NodeKind::Logical : NodeKind::Binary;
        lhs = std::make_unique<BinaryNode>(k, op, std::move(lhs), std::move(rhs));
        lhs->line = line;
    }
}

NodePtr Parser::unary() {
    Tok t = cur().type;
    int line = cur().line;
    if (t == Tok::Not || t == Tok::Minus || t == Tok::Plus || t == Tok::BitNot || t == Tok::Typeof || t == Tok::Delete) {
        ++m_i;
        auto u = std::make_unique<UnaryNode>(t, unary());
        u->line = line;
        return u;
    }
    if (t == Tok::PlusPlus || t == Tok::MinusMinus) {
        ++m_i;
        NodePtr target = unary();
        if (!isLValue(target.get())) fail("invalid update target");
        auto u = std::make_unique<UpdateNode>(true, t == Tok::PlusPlus, std::move(target));
        u->line = line;
        return u;
    }
    return postfix();
}

NodePtr Parser::postfix() {
    NodePtr e = callOrMember(primary(), true);
    if ((at(Tok::PlusPlus) || at(Tok::MinusMinus)) && !cur().newlineBefore) {
        if (!isLValue(e.get())) fail("invalid update target");
        bool inc = at(Tok::PlusPlus);
        ++m_i;
        return std::make_unique<UpdateNode>(false, inc, std::move(e));
    }
    return e;
}

NodePtr Parser::callOrMember(NodePtr e, bool allowCall) {
    for (;;) {
        int line = cur().line;
        if (eat(Tok::Dot)) {
            const Token& n = cur();
            // 允许关键字作为属性名，如 a.catch / a.new
            bool isKeyword = n.type >= Tok::Var && n.type <= Tok::Finally;
            if (n.type != Tok::Identifier && !isKeyword) fail("expected property name");
            ++m_i;
            e = std::make_unique<MemberNode>(std::move(e), n.text);
        } else if (eat(Tok::LBracket)) {
            NodePtr idx = expression();
            expect(Tok::RBracket, "']'");
            e = std::make_unique<IndexNode>(std::move(e), std::move(idx));
        } else if (allowCall && eat(Tok::LParen)) {
            auto c = std::make_unique<CallNode>(NodeKind::Call, std::move(e));
            if (!at(Tok::RParen)) {
                do c->args.push_back(assignment());
                while (eat(Tok::Comma));
            }
            expect(Tok::RParen, "')'");
            e = std::move(c);
        } else {
            return e;
        }
        e->line = line;
    }
}

NodePtr Parser::primary() {
    Token t = cur();
    ++m_i;
    NodePtr n;
    switch (t.type) {
    case Tok::Number: n = std::make_unique<NumberNode>(t.number); break;
    case Tok::String: n = std::make_unique<StringNode>(t.text); break;
    case Tok::True: case Tok::False: n = std::make_unique<BooleanNode>(t.type == Tok::True); break;
    case Tok::Null: n = std::make_unique<Node>(NodeKind::Null); break;
    case Tok::Undefined: n = std::make_unique<Node>(NodeKind::Undefined); break;
    case Tok::This: n = std::make_unique<Node>(NodeKind::This); break;
    case Tok::Identifier: n = std::make_unique<IdentifierNode>(t.text); break;
    case Tok::LParen:
        n = expression();
        expect(Tok::RParen, "')'");
        break;
    case Tok::LBracket: {
        auto a = std::make_unique<ArrayNode>();
        while (!at(Tok::RBracket)) {
            a->elements.push_back(assignment());
            if (!eat(Tok::Comma)) break;
        }
        expect(Tok::RBracket, "']'");
        n = std::move(a);
        break;
    }
    case Tok::LBrace: {
        auto o = std::make_unique<ObjectNode>();
        while (!at(Tok::RBrace)) {
            Token k = cur();
            ++m_i;
            std::string key;
            if (k.type == Tok::Number) key = numberToString(k.number);
            else if (!k.text.empty()) key = k.text;
            else fail("expected property key");
            expect(Tok::Colon, "':'");
            o->props.emplace_back(key, assignment());
            if (!eat(Tok::Comma)) break;
        }
        expect(Tok::RBrace, "'}'");
        n = std::move(o);
        break;
    }
    case Tok::Function: {
        std::string name;
        if (at(Tok::Identifier)) name = m_toks[m_i++].text;
        n = std::make_unique<FunctionExprNode>(functionRest(name));
        break;
    }
    case Tok::New: {
        // new Callee(args)：callee 部分只允许成员访问，不允许调用
        NodePtr callee = callOrMember(primary(), false);
        auto c = std::make_unique<CallNode>(NodeKind::New, std::move(callee));
        if (eat(Tok::LParen)) {
            if (!at(Tok::RParen)) {
                do c->args.push_back(assignment());
                while (eat(Tok::Comma));
            }
            expect(Tok::RParen, "')'");
        }
        n = std::move(c);
        break;
    }
    default:
        --m_i;
        fail("unexpected token '" + t.text + "'");
    }
    n->line = t.line;
    return n;
}

std::shared_ptr<FunctionNode> parse(const std::string& src) {
    auto program = Parser(src).parseProgram();
    analyzeClosures(*program);
    return program;
}

// ---------------------------------------------------------------- AST dump

static const char* opText(Tok t) {
    switch (t) {
    case Tok::Plus: return "+"; case Tok::Minus: return "-"; case Tok::Star: return "*";
    case Tok::Slash: return "/"; case Tok::Percent: return "%"; case Tok::Eq: return "==";
    case Tok::NotEq: return "!="; case Tok::StrictEq: return "==="; case Tok::StrictNotEq: return "!==";
    case Tok::Less: return "<"; case Tok::LessEq: return "<="; case Tok::Greater: return ">";
    case Tok::GreaterEq: return ">="; case Tok::AndAnd: return "&&"; case Tok::OrOr: return "||";
    case Tok::Not: return "!"; case Tok::BitAnd: return "&"; case Tok::BitOr: return "|";
    case Tok::BitXor: return "^"; case Tok::BitNot: return "~"; case Tok::Shl: return "<<";
    case Tok::Shr: return ">>"; case Tok::UShr: return ">>>"; case Tok::Typeof: return "typeof"; case Tok::Delete: return "delete";
    case Tok::Instanceof: return "instanceof"; case Tok::In: return "in";
    case Tok::Assign: return "="; case Tok::PlusAssign: return "+="; case Tok::MinusAssign: return "-=";
    case Tok::StarAssign: return "*="; case Tok::SlashAssign: return "/="; case Tok::PercentAssign: return "%=";
    default: return "?";
    }
}

static std::string list(const NodeList& l) {
    std::string s;
    for (auto& n : l) s += " " + dumpAST(n.get());
    return s;
}

std::string dumpAST(const FunctionNode& f) {
    std::string s = "(function " + f.name + " (";
    for (size_t i = 0; i < f.params.size(); ++i) s += (i ? " " : "") + f.params[i];
    return s + ")" + list(f.body) + ")";
}

std::string dumpAST(const Node* n) {
    if (!n) return "_";
    switch (n->kind) {
    case NodeKind::Number: return numberToString(static_cast<const NumberNode*>(n)->value);
    case NodeKind::String: return "\"" + static_cast<const StringNode*>(n)->value + "\"";
    case NodeKind::Boolean: return static_cast<const BooleanNode*>(n)->value ? "true" : "false";
    case NodeKind::Null: return "null";
    case NodeKind::Undefined: return "undefined";
    case NodeKind::This: return "this";
    case NodeKind::Identifier: return static_cast<const IdentifierNode*>(n)->name;
    case NodeKind::ArrayLit: return "(array" + list(static_cast<const ArrayNode*>(n)->elements) + ")";
    case NodeKind::ObjectLit: {
        std::string s = "(object";
        for (auto& p : static_cast<const ObjectNode*>(n)->props) s += " (" + p.first + " " + dumpAST(p.second.get()) + ")";
        return s + ")";
    }
    case NodeKind::Function: case NodeKind::FunctionDecl:
        return dumpAST(*static_cast<const FunctionExprNode*>(n)->func);
    case NodeKind::Unary: {
        auto u = static_cast<const UnaryNode*>(n);
        return std::string("(") + opText(u->op) + " " + dumpAST(u->expr.get()) + ")";
    }
    case NodeKind::Update: {
        auto u = static_cast<const UpdateNode*>(n);
        return std::string("(") + (u->prefix ? "pre" : "post") + (u->increment ? "++ " : "-- ") + dumpAST(u->target.get()) + ")";
    }
    case NodeKind::Binary: case NodeKind::Logical: {
        auto b = static_cast<const BinaryNode*>(n);
        return std::string("(") + opText(b->op) + " " + dumpAST(b->lhs.get()) + " " + dumpAST(b->rhs.get()) + ")";
    }
    case NodeKind::Conditional: {
        auto c = static_cast<const ConditionalNode*>(n);
        return "(? " + dumpAST(c->test.get()) + " " + dumpAST(c->then.get()) + " " + dumpAST(c->otherwise.get()) + ")";
    }
    case NodeKind::Assign: {
        auto a = static_cast<const AssignNode*>(n);
        return std::string("(") + opText(a->op) + " " + dumpAST(a->target.get()) + " " + dumpAST(a->value.get()) + ")";
    }
    case NodeKind::Member: {
        auto m = static_cast<const MemberNode*>(n);
        return "(. " + dumpAST(m->object.get()) + " " + m->name + ")";
    }
    case NodeKind::Index: {
        auto m = static_cast<const IndexNode*>(n);
        return "([] " + dumpAST(m->object.get()) + " " + dumpAST(m->index.get()) + ")";
    }
    case NodeKind::Call: case NodeKind::New: {
        auto c = static_cast<const CallNode*>(n);
        return std::string(n->kind == NodeKind::Call ? "(call " : "(new ") + dumpAST(c->callee.get()) + list(c->args) + ")";
    }
    case NodeKind::Comma: return "(," + list(static_cast<const CommaNode*>(n)->exprs) + ")";
    case NodeKind::VarDecl: {
        std::string s = "(var";
        for (auto& d : static_cast<const VarDeclNode*>(n)->decls) s += " (" + d.first + " " + dumpAST(d.second.get()) + ")";
        return s + ")";
    }
    case NodeKind::ExprStmt: return dumpAST(static_cast<const ExprStmtNode*>(n)->expr.get());
    case NodeKind::Block: return "(block" + list(static_cast<const BlockNode*>(n)->body) + ")";
    case NodeKind::If: {
        auto i = static_cast<const IfNode*>(n);
        return "(if " + dumpAST(i->test.get()) + " " + dumpAST(i->then.get()) + " " + dumpAST(i->otherwise.get()) + ")";
    }
    case NodeKind::While: case NodeKind::DoWhile: case NodeKind::For: {
        auto l = static_cast<const LoopNode*>(n);
        const char* nm = n->kind == NodeKind::While ? "(while " : n->kind == NodeKind::DoWhile ? "(do " : "(for ";
        std::string s = nm;
        if (n->kind == NodeKind::For) s += dumpAST(l->init.get()) + " ";
        s += dumpAST(l->test.get());
        if (n->kind == NodeKind::For) s += " " + dumpAST(l->update.get());
        return s + " " + dumpAST(l->body.get()) + ")";
    }
    case NodeKind::Break: return "(break)";
    case NodeKind::Continue: return "(continue)";
    case NodeKind::Empty: return "(empty)";
    case NodeKind::Return: return "(return " + dumpAST(static_cast<const ReturnNode*>(n)->value.get()) + ")";
    case NodeKind::Throw: return "(throw " + dumpAST(static_cast<const ReturnNode*>(n)->value.get()) + ")";
    case NodeKind::Try: {
        auto t = static_cast<const TryNode*>(n);
        return "(try " + dumpAST(t->block.get()) + " " + (t->catchBlock ? t->catchName : "_") + " " +
               dumpAST(t->catchBlock.get()) + " " + dumpAST(t->finallyBlock.get()) + ")";
    }
    }
    return "?";
}

}  // namespace JSC
