// 闭包变量分析：一个变量若被内层函数引用，就必须“逃逸”到堆上的作用域对象中，
// 因为内层函数（闭包）可能在外层函数返回后仍然存活。
//
//   function counter() {
//       var n = 0;                       // n 被内层函数引用 → captured
//       return function () { return ++n; };
//   }
//
// 算法：后序遍历函数树，free(f) = f 中引用但未在 f 中声明的名字（含内层函数的自由变量）；
// 对每个内层函数 g，free(g) ∩ declared(f) 即 f 中被捕获的变量。
#include <algorithm>
#include <set>

#include "parser/Nodes.h"

namespace JSC {

namespace {

struct Collector {
    std::set<std::string> refs;                      // 本函数体（不含内层函数）中引用的名字
    std::vector<std::shared_ptr<FunctionNode>> inner;

    void visit(const Node* n) {
        if (!n) return;
        switch (n->kind) {
        case NodeKind::Identifier: refs.insert(static_cast<const IdentifierNode*>(n)->name); break;
        case NodeKind::ArrayLit: for (auto& e : static_cast<const ArrayNode*>(n)->elements) visit(e.get()); break;
        case NodeKind::ObjectLit: for (auto& p : static_cast<const ObjectNode*>(n)->props) visit(p.second.get()); break;
        case NodeKind::Function: case NodeKind::FunctionDecl:
            inner.push_back(static_cast<const FunctionExprNode*>(n)->func);
            break;
        case NodeKind::Unary: visit(static_cast<const UnaryNode*>(n)->expr.get()); break;
        case NodeKind::Update: visit(static_cast<const UpdateNode*>(n)->target.get()); break;
        case NodeKind::Binary: case NodeKind::Logical: {
            auto b = static_cast<const BinaryNode*>(n);
            visit(b->lhs.get());
            visit(b->rhs.get());
            break;
        }
        case NodeKind::Conditional: {
            auto c = static_cast<const ConditionalNode*>(n);
            visit(c->test.get());
            visit(c->then.get());
            visit(c->otherwise.get());
            break;
        }
        case NodeKind::Assign: {
            auto a = static_cast<const AssignNode*>(n);
            visit(a->target.get());
            visit(a->value.get());
            break;
        }
        case NodeKind::Member: visit(static_cast<const MemberNode*>(n)->object.get()); break;
        case NodeKind::Index: {
            auto i = static_cast<const IndexNode*>(n);
            visit(i->object.get());
            visit(i->index.get());
            break;
        }
        case NodeKind::Call: case NodeKind::New: {
            auto c = static_cast<const CallNode*>(n);
            visit(c->callee.get());
            for (auto& a : c->args) visit(a.get());
            break;
        }
        case NodeKind::Comma: for (auto& e : static_cast<const CommaNode*>(n)->exprs) visit(e.get()); break;
        case NodeKind::VarDecl:
            for (auto& d : static_cast<const VarDeclNode*>(n)->decls) {
                refs.insert(d.first);
                visit(d.second.get());
            }
            break;
        case NodeKind::ExprStmt: visit(static_cast<const ExprStmtNode*>(n)->expr.get()); break;
        case NodeKind::Block: for (auto& s : static_cast<const BlockNode*>(n)->body) visit(s.get()); break;
        case NodeKind::If: {
            auto i = static_cast<const IfNode*>(n);
            visit(i->test.get());
            visit(i->then.get());
            visit(i->otherwise.get());
            break;
        }
        case NodeKind::While: case NodeKind::DoWhile: case NodeKind::For: {
            auto l = static_cast<const LoopNode*>(n);
            visit(l->init.get());
            visit(l->test.get());
            visit(l->update.get());
            visit(l->body.get());
            break;
        }
        case NodeKind::Return: case NodeKind::Throw: visit(static_cast<const ReturnNode*>(n)->value.get()); break;
        case NodeKind::Try: {
            auto t = static_cast<const TryNode*>(n);
            refs.insert(t->catchName);
            visit(t->block.get());
            visit(t->catchBlock.get());
            visit(t->finallyBlock.get());
            break;
        }
        default: break;
        }
    }
};

// 返回 f 的自由变量集合，并填写 f 以及其所有内层函数的 captured
std::set<std::string> analyze(FunctionNode& f) {
    Collector c;
    for (auto& s : f.body) c.visit(s.get());
    std::set<std::string> declared(f.params.begin(), f.params.end());
    declared.insert(f.vars.begin(), f.vars.end());

    std::set<std::string> free = c.refs;
    std::set<std::string> captured;
    for (auto& g : c.inner) {
        for (auto& name : analyze(*g)) {
            free.insert(name);
            if (declared.count(name)) captured.insert(name);
        }
    }
    f.captured.clear();
    // 顶层程序的变量是全局对象的属性，本来就在堆上，不需要作用域对象
    if (!f.isProgram) {
        for (auto& p : f.params)
            if (captured.count(p)) f.captured.push_back(p);
        for (auto& v : f.vars)
            if (captured.count(v)) f.captured.push_back(v);
    }
    for (auto& d : declared) free.erase(d);
    if (!f.name.empty() && !f.isProgram) free.erase(f.name);  // 函数自身的名字在函数内可见
    f.hasInnerFunctions = !c.inner.empty();
    f.freeVars.assign(free.begin(), free.end());
    return free;
}

}  // namespace

void analyzeClosures(FunctionNode& program) { analyze(program); }

}  // namespace JSC
