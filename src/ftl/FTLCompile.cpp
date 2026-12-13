// FTL（Faster Than Light）优化编译器：SSA 转换 + GVN + LICM（对应 JSC 的 dfg/DFGSSAConversionPhase.cpp、
// DFGGlobalValueNumberingPhase.cpp、DFGLICMPhase.cpp、ftl/FTLCompile.cpp）。
//
// JSC 的 FTL 复用 DFG 的前端，把图转成 SSA 后做更重的全局优化，最后交给 B3 后端生成机器码。
// 本项目同样复用 DFG 的解析与局部优化，然后：
//   1. SSA 转换：GetLocal/SetLocal 消失，局部变量的值直接在节点之间流动；
//      合并点用 Phi，前驱块末尾用 Upsilon 把值“送”给 Phi（JSC 的 SSA 也用 Phi/Upsilon 这一表示）；
//   2. GVN：沿支配树在整个函数范围内合并相同的纯计算；
//   3. LICM：把循环里与循环无关的纯计算外提到循环前置块（preheader）；
//   4. DCE。
// 因为帧不再是最新的，可能 OSR exit 的节点要带上 exitState（寄存器 → 节点），退出时据此恢复帧
// （≈ JSC 的 OSRExitDescriptor 与 ValueRecovery）。
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "bytecode/CodeBlock.h"
#include "bytecode/Opcodes.h"
#include "dfg/DFGGraph.h"
#include "dfg/DFGJITCode.h"
#include "dfg/DFGPlan.h"
#include "heap/Heap.h"
#include "runtime/VM.h"

namespace JSC {
namespace DFG {

namespace {

std::vector<int> reversePostOrder(const Graph& g) {
    std::vector<int> post;
    std::vector<char> seen(g.blocks.size(), 0);
    std::vector<std::pair<int, size_t>> stack{{0, 0}};
    seen[0] = 1;
    while (!stack.empty()) {
        auto& [b, next] = stack.back();
        const auto& succ = g.blocks[b].successors;
        if (next < succ.size()) {
            int s = succ[next++];
            if (!seen[s]) {
                seen[s] = 1;
                stack.push_back({s, 0});
            }
        } else {
            post.push_back(b);
            stack.pop_back();
        }
    }
    std::reverse(post.begin(), post.end());
    return post;
}

// 支配树：Cooper-Harvey-Kennedy 迭代算法。返回每个块的直接支配者（入口块为自身，不可达为 -1）
std::vector<int> computeDominators(const Graph& g, const std::vector<int>& rpo) {
    std::vector<int> order(g.blocks.size(), -1);
    for (size_t i = 0; i < rpo.size(); ++i) order[rpo[i]] = static_cast<int>(i);
    std::vector<int> idom(g.blocks.size(), -1);
    idom[rpo[0]] = rpo[0];
    auto intersect = [&](int a, int b) {
        while (a != b) {
            while (order[a] > order[b]) a = idom[a];
            while (order[b] > order[a]) b = idom[b];
        }
        return a;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 1; i < rpo.size(); ++i) {
            int b = rpo[i], newIdom = -1;
            for (int p : g.blocks[b].predecessors) {
                if (idom[p] < 0) continue;
                newIdom = newIdom < 0 ? p : intersect(p, newIdom);
            }
            if (newIdom != idom[b]) {
                idom[b] = newIdom;
                changed = true;
            }
        }
    }
    return idom;
}

bool dominates(const std::vector<int>& idom, int a, int b) {
    for (;;) {
        if (a == b) return true;
        if (idom[b] == b || idom[b] < 0) return false;
        b = idom[b];
    }
}

std::vector<int64_t> pureKey(const Node& n) {
    std::vector<int64_t> key{static_cast<int64_t>(n.op), static_cast<int64_t>(n.mode), n.imm, n.imm2,
                             static_cast<int64_t>(n.constant.bits())};
    key.insert(key.end(), n.children.begin(), n.children.end());
    return key;
}

Node makeNode(NodeOp op, int origin) {
    Node n;
    n.op = op;
    n.bytecodeOffset = origin;
    return n;
}

}  // namespace

bool convertToSSA(Graph& g) {
    g.computePredecessors();
    std::vector<int> rpo = reversePostOrder(g);
    std::vector<char> reachable(g.blocks.size(), 0);
    for (int b : rpo) reachable[b] = 1;
    for (auto& b : g.blocks)
        if (!reachable[b.index]) {
            b.nodes.clear();
            b.successors.clear();
        }
    g.computePredecessors();
    // 入口块不能是循环头：否则入口处的值也需要 Phi（JSC 会另外插入一个新的入口块）
    if (!g.blocks[0].predecessors.empty()) return false;

    // 收集需要 SSA 化的变量（寄存器）
    std::set<int32_t> varSet;
    for (int b : rpo)
        for (int i : g.blocks[b].nodes) {
            const Node& n = g.nodes[i];
            if (n.op == NodeOp::GetLocal || n.op == NodeOp::SetLocal) varSet.insert(n.operand);
            if (n.op == NodeOp::Call)
                for (int k = 0; k < n.imm; ++k) varSet.insert(n.operand + CallFrameSlot::thisArgument + k);
        }
    std::vector<int32_t> vars(varSet.begin(), varSet.end());
    std::map<int32_t, size_t> varIndex;
    for (size_t k = 0; k < vars.size(); ++k) varIndex[vars[k]] = k;

    std::vector<int> replacement;
    auto replace = [&](int from, int to) {
        if (replacement.size() < g.nodes.size()) replacement.resize(g.nodes.size(), -1);
        replacement[from] = to;
    };
    std::vector<std::vector<int>> phis(g.blocks.size());
    std::vector<std::vector<int>> tail(g.blocks.size());
    std::vector<char> processed(g.blocks.size(), 0);

    for (int bi : rpo) {
        std::vector<int> defs(vars.size(), -1);
        std::vector<int> out;
        const int origin = g.blocks[bi].bytecodeBegin;
        const auto preds = g.blocks[bi].predecessors;
        if (bi == 0) {
            // 函数入口：执行器已经完成 enter，帧里是参数和 undefined
            for (size_t k = 0; k < vars.size(); ++k) {
                Node n = makeNode(NodeOp::GetLocal, 0);
                n.operand = vars[k];
                defs[k] = g.addNode(std::move(n));
                out.push_back(defs[k]);
            }
        } else if (preds.size() == 1 && processed[preds[0]]) {
            defs = tail[preds[0]];
        } else {
            for (size_t k = 0; k < vars.size(); ++k) {
                defs[k] = g.addNode(makeNode(NodeOp::Phi, origin));
                phis[bi].push_back(defs[k]);
                out.push_back(defs[k]);
                g.stats.phisCreated++;
            }
        }
        const std::vector<int> original = g.blocks[bi].nodes;
        for (int ni : original) {
            NodeOp op = g.nodes[ni].op;
            if (op == NodeOp::GetLocal) {
                replace(ni, defs[varIndex[g.nodes[ni].operand]]);
                g.nodes[ni].dead = true;
                continue;
            }
            if (op == NodeOp::SetLocal) {
                defs[varIndex[g.nodes[ni].operand]] = g.nodes[ni].children[0];
                g.nodes[ni].dead = true;
                continue;
            }
            if (g.nodes[ni].canExit()) {
                for (size_t k = 0; k < vars.size(); ++k) g.nodes[ni].exitState.push_back({vars[k], defs[k]});
            }
            if (op == NodeOp::Call) {
                // 被调用者从帧上读 this 和参数：调用前把它们写回帧，调用后重新读出（被调用者可能改过）
                const int32_t frame = g.nodes[ni].operand, argc = g.nodes[ni].imm, bc = g.nodes[ni].bytecodeOffset;
                for (int k = 0; k < argc; ++k) {
                    int32_t r = frame + CallFrameSlot::thisArgument + k;
                    Node s = makeNode(NodeOp::SetLocal, bc);
                    s.operand = r;
                    s.children = {defs[varIndex[r]]};
                    out.push_back(g.addNode(std::move(s)));
                }
                out.push_back(ni);
                for (int k = 0; k < argc; ++k) {
                    int32_t r = frame + CallFrameSlot::thisArgument + k;
                    Node l = makeNode(NodeOp::GetLocal, bc);
                    l.operand = r;
                    defs[varIndex[r]] = g.addNode(std::move(l));
                    out.push_back(defs[varIndex[r]]);
                }
                continue;
            }
            out.push_back(ni);
        }
        g.blocks[bi].nodes = std::move(out);
        tail[bi] = defs;
        processed[bi] = 1;
    }

    // 在每个前驱的终结节点之前插入 Upsilon
    for (int bi : rpo) {
        if (phis[bi].empty()) continue;
        for (int p : g.blocks[bi].predecessors) {
            auto& nodes = g.blocks[p].nodes;
            int origin = g.nodes[nodes.back()].bytecodeOffset;
            std::vector<int> ups;
            for (size_t k = 0; k < vars.size(); ++k) {
                Node u = makeNode(NodeOp::Upsilon, origin);
                u.children = {tail[p][k]};
                u.phi = phis[bi][k];
                ups.push_back(g.addNode(std::move(u)));
            }
            nodes.insert(nodes.end() - 1, ups.begin(), ups.end());
        }
    }
    for (int bi : rpo) {
        g.blocks[bi].tailState.clear();
        for (size_t k = 0; k < vars.size(); ++k) g.blocks[bi].tailState.push_back({vars[k], tail[bi][k]});
    }
    replacement.resize(g.nodes.size(), -1);
    g.applyReplacements(replacement);
    g.compact();

    // 平凡 Phi 消除：所有输入（除自己外）都是同一个值的 Phi 就是那个值
    for (bool changed = true; changed;) {
        changed = false;
        std::map<int, std::vector<int>> upsilonsOf;
        for (int bi : rpo)
            for (int i : g.blocks[bi].nodes)
                if (g.nodes[i].op == NodeOp::Upsilon) upsilonsOf[g.nodes[i].phi].push_back(i);
        std::vector<int> repl(g.nodes.size(), -1);
        for (int bi : rpo)
            for (int i : g.blocks[bi].nodes) {
                if (g.nodes[i].op != NodeOp::Phi) continue;
                int same = -1;
                bool trivial = true;
                for (int u : upsilonsOf[i]) {
                    int v = g.nodes[u].children[0];
                    if (v == i || v == same) continue;
                    if (same >= 0) {
                        trivial = false;
                        break;
                    }
                    same = v;
                }
                if (!trivial || same < 0) continue;
                repl[i] = same;
                g.nodes[i].dead = true;
                for (int u : upsilonsOf[i]) g.nodes[u].dead = true;
                g.stats.phisCreated--;
                changed = true;
                break;  // 一次只消一个，避免同一轮里互相引用的 Phi 出现环
            }
        if (changed) {
            g.applyReplacements(repl);
            g.compact();
        }
    }
    g.ssa = true;
    return true;
}

// 全局值编号：按支配树先序遍历，维护“作用域化”的哈希表 —— 支配者里算过的纯值可以直接复用
void globalValueNumbering(Graph& g) {
    g.computePredecessors();
    std::vector<int> rpo = reversePostOrder(g);
    std::vector<int> idom = computeDominators(g, rpo);
    std::vector<std::vector<int>> domChildren(g.blocks.size());
    for (int b : rpo)
        if (b != rpo[0] && idom[b] >= 0) domChildren[idom[b]].push_back(b);

    std::vector<int> replacement(g.nodes.size(), -1);
    auto resolve = [&](int n) {
        while (replacement[n] >= 0) n = replacement[n];
        return n;
    };
    std::map<std::vector<int64_t>, int> table;
    // 显式栈模拟递归：进入块时登记，离开块时撤销本块的登记
    struct Frame {
        int block;
        size_t child;
        std::vector<std::vector<int64_t>> added;
    };
    std::vector<Frame> stack;
    stack.push_back({rpo[0], 0, {}});
    bool entering = true;
    while (!stack.empty()) {
        Frame& f = stack.back();
        if (entering) {
            for (int i : g.blocks[f.block].nodes) {
                Node& n = g.nodes[i];
                for (int& c : n.children) c = resolve(c);
                if (!n.isPure()) continue;
                auto key = pureKey(n);
                auto it = table.find(key);
                if (it != table.end()) {
                    replacement[i] = it->second;
                    n.dead = true;
                    g.stats.gvnEliminated++;
                } else {
                    table.emplace(key, i);
                    f.added.push_back(std::move(key));
                }
            }
        }
        if (f.child < domChildren[f.block].size()) {
            int c = domChildren[f.block][f.child++];
            stack.push_back({c, 0, {}});
            entering = true;
        } else {
            for (auto& k : f.added) table.erase(k);
            stack.pop_back();
            entering = false;
        }
    }
    g.applyReplacements(replacement);
    g.compact();
}

// 循环不变量外提：对每个自然循环，把“输入都在循环外定义”的纯节点移到前置块。
// 推测性节点（Int32 加法等）外提后如果在前置块里 exit，就从循环头的字节码重新开始执行，
// exitState 取前置块末尾的变量值。
void loopInvariantCodeMotion(Graph& g) {
    g.computePredecessors();
    std::vector<int> rpo = reversePostOrder(g);
    std::vector<int> idom = computeDominators(g, rpo);

    // 找自然循环：回边 B → H（H 支配 B），循环体 = 能不经过 H 到达 B 的块
    std::map<int, std::set<int>> loops;
    for (int b : rpo)
        for (int h : g.blocks[b].successors) {
            if (!dominates(idom, h, b)) continue;
            std::set<int>& body = loops[h];
            body.insert(h);
            std::vector<int> work{b};
            while (!work.empty()) {
                int x = work.back();
                work.pop_back();
                if (!body.insert(x).second) continue;
                for (int p : g.blocks[x].predecessors) work.push_back(p);
            }
        }
    // 由内向外处理（循环体小的先处理），这样内层外提出来的节点还能继续被外层外提
    std::vector<int> headers;
    for (auto& [h, body] : loops) headers.push_back(h);
    std::sort(headers.begin(), headers.end(), [&](int a, int b) { return loops[a].size() < loops[b].size(); });

    std::vector<int> blockOf(g.nodes.size(), -1);
    for (const auto& b : g.blocks)
        for (int i : b.nodes) blockOf[i] = b.index;

    for (int h : headers) {
        std::set<int>& body = loops[h];
        std::vector<int> outside;
        for (int p : g.blocks[h].predecessors)
            if (!body.count(p)) outside.push_back(p);
        if (outside.size() != 1) continue;
        int pred = outside[0];
        int pre = pred;
        if (g.blocks[pred].successors.size() != 1) {
            // 前驱还有别的去向：插入一个新的前置块 pred → pre → h
            BasicBlock nb;
            nb.index = static_cast<int>(g.blocks.size());
            nb.bytecodeBegin = -1;
            nb.successors = {h};
            nb.tailState = g.blocks[pred].tailState;
            int jump = g.addNode(makeNode(NodeOp::Jump, g.blocks[h].bytecodeBegin));
            nb.nodes = {jump};
            blockOf.resize(g.nodes.size(), -1);
            blockOf[jump] = nb.index;
            for (int& s : g.blocks[pred].successors)
                if (s == h) s = nb.index;
            pre = nb.index;
            g.blocks.push_back(std::move(nb));
            for (auto& [oh, obody] : loops)
                if (obody.count(pred)) obody.insert(pre);
            g.computePredecessors();
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (int b : rpo) {
                if (!body.count(b)) continue;
                auto& nodes = g.blocks[b].nodes;
                for (size_t k = 0; k < nodes.size();) {
                    int i = nodes[k];
                    Node& n = g.nodes[i];
                    bool invariant = n.isPure();
                    for (int c : n.children) invariant = invariant && !body.count(blockOf[c]);
                    if (!invariant) {
                        ++k;
                        continue;
                    }
                    nodes.erase(nodes.begin() + static_cast<long>(k));
                    auto& preNodes = g.blocks[pre].nodes;
                    preNodes.insert(preNodes.end() - 1, i);
                    blockOf[i] = pre;
                    if (n.canExit()) {
                        n.exitState = g.blocks[pre].tailState;
                        n.bytecodeOffset = g.blocks[h].bytecodeBegin;
                    }
                    if (n.op != NodeOp::JSConstant) g.stats.licmHoisted++;
                    changed = true;
                }
            }
        }
    }
    g.computePredecessors();
}

}  // namespace DFG

std::unique_ptr<JITCode> compileFTL(VM& vm, CodeBlock* cb) {
    DeferGC defer(vm.heap);
    auto code = std::make_unique<OptimizedJITCode>(JITType::FTLJIT);
    DFG::Graph& g = code->graph;
    g.codeBlock = cb;
    if (!DFG::parseBytecode(g)) return nullptr;
    DFG::constantFolding(vm, g);
    DFG::localCSE(g);
    DFG::deadCodeElimination(g);
    if (!DFG::convertToSSA(g)) return nullptr;
    DFG::globalValueNumbering(g);
    DFG::loopInvariantCodeMotion(g);
    DFG::deadCodeElimination(g);
    return code;
}

}  // namespace JSC
