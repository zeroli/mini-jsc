// DFG 的优化阶段（对应 JSC 的 dfg/DFGConstantFoldingPhase.cpp、DFGCSEPhase.cpp、DFGDCEPhase.cpp）。
#include <map>
#include <vector>

#include "dfg/DFGGraph.h"
#include "dfg/DFGPlan.h"
#include "runtime/CommonSlowPaths.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {
namespace DFG {

namespace {

bool isNumberConstant(const Graph& g, int n) {
    return g.nodes[n].op == NodeOp::JSConstant && g.nodes[n].constant.isNumber();
}
bool isConstant(const Graph& g, int n) { return g.nodes[n].op == NodeOp::JSConstant; }

void makeConstant(Graph& g, Node& n, JSValue v) {
    n.op = NodeOp::JSConstant;
    n.mode = SpecMode::Generic;
    n.children.clear();
    n.constant = v;
    g.stats.constantsFolded++;
}

// 会不会让“已知的对象形状 / 已读出的属性值”失效（≈ JSC clobberize() 里的 write(Heap)）
bool clobbersHeap(const Node& n) {
    if (n.isPure()) return false;
    switch (n.op) {
    case NodeOp::GetLocal:
    case NodeOp::SetLocal:
    case NodeOp::Phi:
    case NodeOp::Upsilon:
    case NodeOp::CheckStructure:
    case NodeOp::GetByOffset:
    case NodeOp::GetScope:
    case NodeOp::ResolveScope:
    case NodeOp::GetClosureVar:
    case NodeOp::PutClosureVar:
    case NodeOp::NewObject:
    case NodeOp::NewArray:
    case NodeOp::NewFunction:
    case NodeOp::CreateLexicalEnvironment:
    case NodeOp::LoopHint:
    case NodeOp::Jump:
    case NodeOp::Branch:
    case NodeOp::Return:
        return false;
    default:
        return true;
    }
}

}  // namespace

// 常量折叠：输入全是数字常量的纯运算在编译期算出来；条件是常量的分支变成无条件跳转。
// 数字之间的运算不会调用用户代码，所以可以安全地借用 slow:: 里的语义实现。
void constantFolding(VM& vm, Graph& g) {
    for (auto& b : g.blocks) {
        for (int i : b.nodes) {
            Node& n = g.nodes[i];
            auto ch = [&](size_t k) { return g.nodes[n.children[k]].constant; };
            switch (n.op) {
            case NodeOp::ArithAdd:
            case NodeOp::ArithSub:
            case NodeOp::ArithMul:
            case NodeOp::ArithDiv:
            case NodeOp::ArithMod: {
                if (!isNumberConstant(g, n.children[0]) || !isNumberConstant(g, n.children[1])) break;
                JSValue a = ch(0), b2 = ch(1), r;
                switch (n.op) {
                case NodeOp::ArithAdd: r = slow::add(vm, a, b2); break;
                case NodeOp::ArithSub: r = slow::sub(vm, a, b2); break;
                case NodeOp::ArithMul: r = slow::mul(vm, a, b2); break;
                case NodeOp::ArithDiv: r = JSValue::number(a.asNumber() / b2.asNumber()); break;
                default: r = slow::mod(vm, a, b2); break;
                }
                makeConstant(g, n, r);
                break;
            }
            case NodeOp::ArithNegate:
                if (isNumberConstant(g, n.children[0])) makeConstant(g, n, JSValue::number(-ch(0).asNumber()));
                break;
            case NodeOp::Compare:
                if (isNumberConstant(g, n.children[0]) && isNumberConstant(g, n.children[1])) {
                    double a = ch(0).asNumber(), b2 = ch(1).asNumber();
                    bool r = false;
                    switch (static_cast<CompareOp>(n.imm)) {
                    case CompareOp::Less: r = a < b2; break;
                    case CompareOp::LessEq: r = a <= b2; break;
                    case CompareOp::Greater: r = a > b2; break;
                    default: r = a >= b2; break;
                    }
                    makeConstant(g, n, JSValue::boolean(r));
                }
                break;
            case NodeOp::CompareStrictEq:
                if (isConstant(g, n.children[0]) && isConstant(g, n.children[1]))
                    makeConstant(g, n, JSValue::boolean(strictEquals(ch(0), ch(1)) != (n.imm != 0)));
                break;
            case NodeOp::LogicalNot:
                if (isConstant(g, n.children[0])) makeConstant(g, n, JSValue::boolean(!toBoolean(ch(0))));
                break;
            case NodeOp::Branch:
                if (isConstant(g, n.children[0])) {
                    int target = toBoolean(ch(0)) ? b.successors[0] : b.successors[1];
                    n.op = NodeOp::Jump;
                    n.children.clear();
                    b.successors = {target};
                    g.stats.constantsFolded++;
                }
                break;
            default:
                break;
            }
        }
    }
    g.computePredecessors();
}

// 局部公共子表达式消除（块内）：
//   - 纯节点：操作、模式、立即数、子节点都相同 → 复用前一个；
//   - CheckStructure(o, S)：在没有“可能改变对象形状”的节点之前，同一个检查只需做一次；
//   - GetByOffset(o, off)：同理，在没有可能写堆的节点之前复用读出的值。
// 这正是 JSC DFG 最典型的收益：o.x + o.y 只检查一次 o 的 structure。
void localCSE(Graph& g) {
    std::vector<int> replacement(g.nodes.size(), -1);
    auto resolve = [&](int n) {
        while (replacement[n] >= 0) n = replacement[n];
        return n;
    };
    for (auto& b : g.blocks) {
        std::map<std::vector<int64_t>, int> pure;
        std::map<std::pair<int, Structure*>, int> checks;
        std::map<std::pair<int, int32_t>, int> loads;
        for (int i : b.nodes) {
            Node& n = g.nodes[i];
            for (int& c : n.children) c = resolve(c);
            if (n.isPure()) {
                std::vector<int64_t> key{static_cast<int64_t>(n.op), static_cast<int64_t>(n.mode), n.imm, n.imm2,
                                         static_cast<int64_t>(n.constant.bits())};
                key.insert(key.end(), n.children.begin(), n.children.end());
                auto it = pure.find(key);
                if (it != pure.end()) {
                    replacement[i] = it->second;
                    n.dead = true;
                    g.stats.cseEliminated++;
                } else {
                    pure.emplace(std::move(key), i);
                }
                continue;
            }
            if (n.op == NodeOp::CheckStructure) {
                auto key = std::make_pair(n.children[0], n.structure);
                if (checks.count(key)) {
                    n.dead = true;
                    g.stats.cseEliminated++;
                } else {
                    checks.emplace(key, i);
                }
                continue;
            }
            if (n.op == NodeOp::GetByOffset) {
                auto key = std::make_pair(n.children[0], n.imm);
                auto it = loads.find(key);
                if (it != loads.end()) {
                    replacement[i] = it->second;
                    n.dead = true;
                    g.stats.cseEliminated++;
                } else {
                    loads.emplace(key, i);
                }
                continue;
            }
            if (n.op == NodeOp::PutByOffset) {
                // 写某个槽位：别名分析很粗糙 —— 让所有已读的值失效，但对象形状不变
                loads.clear();
                loads.emplace(std::make_pair(n.children[0], n.imm), n.children[1]);
                continue;
            }
            if (clobbersHeap(n)) {
                checks.clear();
                loads.clear();
            }
        }
    }
    g.applyReplacements(replacement);
    g.compact();
}

// 死代码消除：从“有副作用的节点”出发标记所有被用到的节点，其余节点删掉（≈ JSC 的 DCEPhase）。
// SSA 下 Phi 被用到时，喂给它的所有 Upsilon 也随之存活；Phi 无人使用时，连同它的 Upsilon 一起删除。
void deadCodeElimination(Graph& g) {
    std::vector<std::vector<int>> upsilonsOf(g.nodes.size());
    for (const auto& b : g.blocks)
        for (int i : b.nodes)
            if (g.nodes[i].op == NodeOp::Upsilon) upsilonsOf[g.nodes[i].phi].push_back(i);
    std::vector<char> live(g.nodes.size(), 0);
    std::vector<int> work;
    for (const auto& b : g.blocks)
        for (int i : b.nodes)
            if (!g.nodes[i].isRemovable() && g.nodes[i].op != NodeOp::Upsilon) work.push_back(i);
    while (!work.empty()) {
        int i = work.back();
        work.pop_back();
        if (live[i]) continue;
        live[i] = 1;
        const Node& n = g.nodes[i];
        for (int c : n.children) work.push_back(c);
        for (const auto& e : n.exitState) work.push_back(e.second);
        if (n.op == NodeOp::Phi)
            for (int u : upsilonsOf[i]) work.push_back(u);
    }
    for (const auto& b : g.blocks)
        for (int i : b.nodes)
            if (!live[i]) {
                g.nodes[i].dead = true;
                g.stats.dceEliminated++;
            }
    g.compact();
}

}  // namespace DFG
}  // namespace JSC
