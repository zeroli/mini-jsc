#include "dfg/DFGGraph.h"

#include <algorithm>
#include <cstdio>

#include "bytecode/CodeBlock.h"
#include "bytecode/Opcodes.h"
#include "heap/Heap.h"
#include "runtime/JSString.h"
#include "runtime/Operations.h"
#include "runtime/Structure.h"

namespace JSC {
namespace DFG {

const char* nodeOpName(NodeOp op) {
    switch (op) {
#define V(name) \
    case NodeOp::name: return #name;
        FOR_EACH_DFG_OP(V)
#undef V
    }
    return "?";
}

bool Node::isPure() const {
    switch (op) {
    case NodeOp::JSConstant:
    case NodeOp::LogicalNot:
    case NodeOp::CompareStrictEq:
        return true;
    case NodeOp::ArithAdd:
    case NodeOp::ArithSub:
    case NodeOp::ArithMul:
    case NodeOp::ArithDiv:
    case NodeOp::ArithMod:
    case NodeOp::ArithNegate:
        // 推测模式下输入只能是数字，不会调用用户的 valueOf
        return mode != SpecMode::Generic;
    default:
        return false;
    }
}

bool Node::isRemovable() const {
    if (isPure()) return true;
    switch (op) {
    case NodeOp::GetLocal:
    case NodeOp::Phi:
    case NodeOp::GetByOffset:
    case NodeOp::GetScope:
    case NodeOp::ResolveScope:
    case NodeOp::GetClosureVar:
    case NodeOp::TypeOf:
    case NodeOp::NewObject:
    case NodeOp::NewArray:
    case NodeOp::NewFunction:
    case NodeOp::CreateLexicalEnvironment:
        return true;
    default:
        return false;
    }
}

void Graph::computePredecessors() {
    for (auto& b : blocks) b.predecessors.clear();
    for (auto& b : blocks)
        for (int s : b.successors) {
            auto& preds = blocks[s].predecessors;
            if (std::find(preds.begin(), preds.end(), b.index) == preds.end()) preds.push_back(b.index);
        }
}

void Graph::compact() {
    for (auto& b : blocks)
        b.nodes.erase(std::remove_if(b.nodes.begin(), b.nodes.end(), [this](int n) { return nodes[n].dead; }),
                      b.nodes.end());
}

void Graph::applyReplacements(const std::vector<int>& replacement) {
    auto resolve = [&](int n) {
        while (replacement[n] >= 0) n = replacement[n];
        return n;
    };
    for (auto& n : nodes) {
        for (int& c : n.children) c = resolve(c);
        for (auto& e : n.exitState) e.second = resolve(e.second);
    }
    for (auto& b : blocks)
        for (auto& e : b.tailState) e.second = resolve(e.second);
}

int Graph::blockForBytecode(int bytecodeOffset) const {
    for (const auto& b : blocks)
        if (b.bytecodeBegin == bytecodeOffset) return b.index;
    return -1;
}

int Graph::countLive(NodeOp op) const {
    int n = 0;
    for (const auto& b : blocks)
        for (int i : b.nodes)
            if (nodes[i].op == op && !nodes[i].dead) ++n;
    return n;
}

static const char* modeName(SpecMode m) {
    switch (m) {
    case SpecMode::Int32: return "<Int32>";
    case SpecMode::Double: return "<Double>";
    default: return "";
    }
}

static std::string constantString(JSValue v) {
    if (v.isInt32()) return std::to_string(v.asInt32());
    if (v.isNumber()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", v.asNumber());
        return buf;
    }
    if (v.isUndefined()) return "undefined";
    if (v.isNull()) return "null";
    if (v.isBoolean()) return v.isTrue() ? "true" : "false";
    if (v.isCell() && v.asCell()->type() == JSType::String) return "\"" + asString(v)->value() + "\"";
    return "<cell>";
}

std::string Graph::dump() const {
    std::string out;
    for (const auto& b : blocks) {
        out += "Block #" + std::to_string(b.index) + " (bc#" + std::to_string(b.bytecodeBegin) + ") preds:";
        for (int p : b.predecessors) out += " #" + std::to_string(p);
        out += "\n";
        for (int i : b.nodes) {
            const Node& n = nodes[i];
            out += "  @" + std::to_string(i) + " = " + nodeOpName(n.op) + modeName(n.mode) + "(";
            for (size_t c = 0; c < n.children.size(); ++c) out += (c ? ", @" : "@") + std::to_string(n.children[c]);
            out += ")";
            if (n.op == NodeOp::GetLocal || n.op == NodeOp::SetLocal) out += " " + registerName(n.operand);
            if (n.op == NodeOp::JSConstant) out += " " + constantString(n.constant);
            if (n.op == NodeOp::GetByOffset || n.op == NodeOp::PutByOffset) out += " offset=" + std::to_string(n.imm);
            if (n.op == NodeOp::CheckStructure) out += " S" + std::to_string(n.structure->id());
            if (n.op == NodeOp::Upsilon) out += " ^@" + std::to_string(n.phi);
            if (n.op == NodeOp::Jump || n.op == NodeOp::Branch)
                for (int s : b.successors) out += " -> #" + std::to_string(s);
            out += "  bc#" + std::to_string(n.bytecodeOffset);
            if (!n.exitState.empty()) out += " exit-state:" + std::to_string(n.exitState.size());
            out += "\n";
        }
    }
    return out;
}

void Graph::visitChildren(SlotVisitor& v) const {
    for (const auto& n : nodes) {
        v.append(n.constant);
        if (n.structure) v.append(n.structure);
    }
}

}  // namespace DFG
}  // namespace JSC
