// AST 节点定义（对应 JSC 的 parser/Nodes.h）。
// 每个节点有 kind 字段，便于 switch 分派；具体子类通过 static_cast 访问。
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "parser/Lexer.h"

namespace JSC {

struct FunctionNode;

enum class NodeKind {
    // 表达式
    Number, String, Boolean, Null, Undefined, This, Identifier, ArrayLit, ObjectLit, Function,
    Unary, Update, Binary, Logical, Conditional, Assign, Member, Index, Call, New, Comma,
    // 语句
    VarDecl, ExprStmt, Block, If, While, DoWhile, For, Break, Continue, Return, Throw, Try,
    FunctionDecl, Empty,
};

struct Node {
    explicit Node(NodeKind k, int l = 0) : kind(k), line(l) {}
    virtual ~Node() = default;
    NodeKind kind;
    int line;
};
using NodePtr = std::unique_ptr<Node>;
using NodeList = std::vector<NodePtr>;

struct NumberNode : Node { double value; NumberNode(double v) : Node(NodeKind::Number), value(v) {} };
struct StringNode : Node { std::string value; StringNode(std::string v) : Node(NodeKind::String), value(std::move(v)) {} };
struct BooleanNode : Node { bool value; BooleanNode(bool v) : Node(NodeKind::Boolean), value(v) {} };
struct IdentifierNode : Node { std::string name; IdentifierNode(std::string n) : Node(NodeKind::Identifier), name(std::move(n)) {} };
struct ArrayNode : Node { NodeList elements; ArrayNode() : Node(NodeKind::ArrayLit) {} };
struct ObjectNode : Node {
    std::vector<std::pair<std::string, NodePtr>> props;
    ObjectNode() : Node(NodeKind::ObjectLit) {}
};
struct FunctionExprNode : Node {
    std::shared_ptr<FunctionNode> func;
    FunctionExprNode(std::shared_ptr<FunctionNode> f, NodeKind k = NodeKind::Function) : Node(k), func(std::move(f)) {}
};
struct UnaryNode : Node { Tok op; NodePtr expr; UnaryNode(Tok o, NodePtr e) : Node(NodeKind::Unary), op(o), expr(std::move(e)) {} };
struct UpdateNode : Node {
    bool prefix, increment;
    NodePtr target;
    UpdateNode(bool p, bool inc, NodePtr t) : Node(NodeKind::Update), prefix(p), increment(inc), target(std::move(t)) {}
};
struct BinaryNode : Node {
    Tok op;
    NodePtr lhs, rhs;
    BinaryNode(NodeKind k, Tok o, NodePtr l, NodePtr r) : Node(k), op(o), lhs(std::move(l)), rhs(std::move(r)) {}
};
struct ConditionalNode : Node {
    NodePtr test, then, otherwise;
    ConditionalNode(NodePtr a, NodePtr b, NodePtr c) : Node(NodeKind::Conditional), test(std::move(a)), then(std::move(b)), otherwise(std::move(c)) {}
};
// op 为 Tok::Assign 或复合赋值（PlusAssign 等）
struct AssignNode : Node {
    Tok op;
    NodePtr target, value;
    AssignNode(Tok o, NodePtr t, NodePtr v) : Node(NodeKind::Assign), op(o), target(std::move(t)), value(std::move(v)) {}
};
struct MemberNode : Node {
    NodePtr object;
    std::string name;
    MemberNode(NodePtr o, std::string n) : Node(NodeKind::Member), object(std::move(o)), name(std::move(n)) {}
};
struct IndexNode : Node {
    NodePtr object, index;
    IndexNode(NodePtr o, NodePtr i) : Node(NodeKind::Index), object(std::move(o)), index(std::move(i)) {}
};
struct CallNode : Node {
    NodePtr callee;
    NodeList args;
    CallNode(NodeKind k, NodePtr c) : Node(k), callee(std::move(c)) {}
};
struct CommaNode : Node { NodeList exprs; CommaNode() : Node(NodeKind::Comma) {} };

struct VarDeclNode : Node {
    std::vector<std::pair<std::string, NodePtr>> decls;  // init 可为空
    VarDeclNode() : Node(NodeKind::VarDecl) {}
};
struct ExprStmtNode : Node { NodePtr expr; ExprStmtNode(NodePtr e) : Node(NodeKind::ExprStmt), expr(std::move(e)) {} };
struct BlockNode : Node { NodeList body; BlockNode() : Node(NodeKind::Block) {} };
struct IfNode : Node {
    NodePtr test, then, otherwise;
    IfNode() : Node(NodeKind::If) {}
};
struct LoopNode : Node {  // While / DoWhile / For
    NodePtr init, test, update, body;
    LoopNode(NodeKind k) : Node(k) {}
};
struct JumpNode : Node { JumpNode(NodeKind k) : Node(k) {} };  // Break / Continue / Empty
struct ReturnNode : Node { NodePtr value; ReturnNode(NodeKind k, NodePtr v) : Node(k), value(std::move(v)) {} };  // Return / Throw
struct TryNode : Node {
    NodePtr block, catchBlock, finallyBlock;
    std::string catchName;
    TryNode() : Node(NodeKind::Try) {}
};

// 函数（以及顶层 Program）。Parser 在这里收集“提升”信息：
//   vars      ：函数作用域内所有 var/let/const 声明的名字（不含参数）
//   functions ：函数声明（需要在函数入口处提前初始化）
struct FunctionNode {
    std::string name;
    std::vector<std::string> params;
    NodeList body;
    std::vector<std::string> vars;
    std::vector<std::shared_ptr<FunctionNode>> functions;
    bool isProgram = false;
    int line = 0;
    // 闭包分析结果（第 11 步，由 analyzeClosures 填写）：被内层函数引用的本函数变量/参数，
    // 它们存放在堆上的 JSLexicalEnvironment 中，而不是寄存器里
    std::vector<std::string> captured;
    std::vector<std::string> freeVars;   // 自由变量（外层作用域或全局中的名字）
    bool hasInnerFunctions = false;      // 体内有函数声明/表达式（需要把当前作用域交给它们）
};

// 自底向上计算每个函数的自由变量，求出各函数需要放进作用域对象的“被捕获变量”
// （对应 JSC parser 中 Scope::collectFreeVariables / 捕获变量分析）
void analyzeClosures(FunctionNode& program);

// 把 AST 打印成 S 表达式，用于测试和 --dump-ast
std::string dumpAST(const Node* n);
std::string dumpAST(const FunctionNode& f);

}  // namespace JSC
