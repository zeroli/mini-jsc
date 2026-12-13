// 字节码 → DFG 图（对应 JSC 的 dfg/DFGByteCodeParser.cpp）。
//
// 1. 找基本块的首指令（leader）：0、所有跳转目标、跳转/返回/抛出之后的那条指令、每个 loop_hint
//    （loop_hint 单独成块，是 OSR entry 的落脚点）。
// 2. 逐块翻译。每个块维护一个“局部变量缓存”（JSC 里叫 m_currentBlock->variablesAtTail）：
//      get(r)：块内第一次读寄存器 r 时生成 GetLocal，之后直接复用该节点；常量寄存器生成 JSConstant；
//      set(r, v)：生成 SetLocal 写回帧，并记住 r 现在的值就是节点 v（块内的“存储转发”）。
//    因为每次写都立即 SetLocal，帧在每条字节码边界上都是最新的 —— 这就是 CPS 形式的 DFG
//    能直接 OSR exit 到 Baseline 的原因。
// 3. 利用剖析信息做推测（speculation）：
//      算术：两侧都只见过 int32 且没溢出 → Int32 模式；都只见过数字 → Double 模式；否则通用；
//      get_by_id：内联缓存是 Self/Proto → CheckStructure + GetByOffset（单态访问内联化）；
//      put_by_id：Self → CheckStructure + PutByOffset；
//      get_by_val：base 只见过数组、key 只见过 int32 → Int32 模式（快速索引）。
#include <map>
#include <set>

#include "bytecode/CodeBlock.h"
#include "bytecode/Opcodes.h"
#include "dfg/DFGGraph.h"
#include "dfg/DFGPlan.h"
#include "runtime/CommonSlowPaths.h"
#include "runtime/JSObject.h"
#include "runtime/Operations.h"

namespace JSC {
namespace DFG {

namespace {

SpecMode arithMode(const Metadata& md, bool allowInt32) {
    if (allowInt32 && md.lhsType == SpecInt32 && md.rhsType == SpecInt32 && md.resultType == SpecInt32)
        return SpecMode::Int32;
    if (isSpeculated(md.lhsType, SpecNumber) && isSpeculated(md.rhsType, SpecNumber)) return SpecMode::Double;
    return SpecMode::Generic;
}

class ByteCodeParser {
public:
    explicit ByteCodeParser(Graph& g) : m_graph(g), m_cb(g.codeBlock), m_ins(g.codeBlock->instructions()),
                                        m_length(static_cast<int>(g.codeBlock->unlinked().instructions.size())) {}

    bool parse() {
        if (!findBlocks()) return false;
        for (size_t b = 0; b < m_graph.blocks.size(); ++b) parseBlock(static_cast<int>(b));
        m_graph.computePredecessors();
        return true;
    }

private:
    int32_t O(int i) const { return m_ins[m_pc + i]; }

    bool findBlocks() {
        std::set<int> leaders{0};
        for (int pc = 0; pc < m_length;) {
            OpcodeID op = static_cast<OpcodeID>(m_ins[pc]);
            const OpcodeInfo& info = opcodeInfo(op);
            if (op == OpcodeID::op_catch_) return false;  // 不编译带异常处理器的函数（JSC 是支持的）
            for (int i = 0; info.format[i]; ++i)
                if (info.format[i] == 'j') leaders.insert(pc + m_ins[pc + 1 + i]);
            if (op == OpcodeID::op_loop_hint) leaders.insert(pc);
            if (op == OpcodeID::op_jmp || op == OpcodeID::op_jtrue || op == OpcodeID::op_jfalse ||
                op == OpcodeID::op_ret || op == OpcodeID::op_end || op == OpcodeID::op_throw_)
                if (pc + info.length < m_length) leaders.insert(pc + info.length);
            pc += info.length;
        }
        for (int l : leaders) {
            BasicBlock b;
            b.index = static_cast<int>(m_graph.blocks.size());
            b.bytecodeBegin = l;
            m_blockAt[l] = b.index;
            m_graph.blocks.push_back(b);
        }
        return true;
    }

    int add(Node n) {
        n.bytecodeOffset = m_pc;
        int i = m_graph.addNode(std::move(n));
        m_graph.blocks[m_block].nodes.push_back(i);
        return i;
    }
    int add(NodeOp op, std::vector<int> children = {}, int32_t imm = 0, SpecMode mode = SpecMode::Generic) {
        Node n;
        n.op = op;
        n.children = std::move(children);
        n.imm = imm;
        n.mode = mode;
        return add(std::move(n));
    }
    int constant(JSValue v) {
        Node n;
        n.op = NodeOp::JSConstant;
        n.constant = v;
        return add(std::move(n));
    }
    int get(int32_t reg) {
        auto it = m_locals.find(reg);
        if (it != m_locals.end()) return it->second;
        int node;
        if (isConstantRegister(reg)) {
            node = constant(m_cb->constant(reg));
        } else {
            Node n;
            n.op = NodeOp::GetLocal;
            n.operand = reg;
            node = add(std::move(n));
        }
        m_locals[reg] = node;
        return node;
    }
    void set(int32_t reg, int value) {
        Node n;
        n.op = NodeOp::SetLocal;
        n.operand = reg;
        n.children = {value};
        add(std::move(n));
        m_locals[reg] = value;
    }
    int checkStructure(int base, Structure* s) {
        Node n;
        n.op = NodeOp::CheckStructure;
        n.children = {base};
        n.structure = s;
        return add(std::move(n));
    }
    int blockAt(int bytecodeOffset) const { return m_blockAt.at(bytecodeOffset); }

    void terminate(NodeOp op, std::vector<int> children, std::vector<int> successors) {
        add(op, std::move(children));
        m_graph.blocks[m_block].successors = std::move(successors);
    }

    void parseBlock(int block) {
        m_block = block;
        m_locals.clear();
        int begin = m_graph.blocks[block].bytecodeBegin;
        int end = block + 1 < static_cast<int>(m_graph.blocks.size()) ? m_graph.blocks[block + 1].bytecodeBegin : m_length;
        for (m_pc = begin; m_pc < end;) {
            OpcodeID op = static_cast<OpcodeID>(m_ins[m_pc]);
            int length = opcodeInfo(op).length;
            parseInstruction(op, length);
            if (!m_graph.blocks[block].nodes.empty() && m_graph.nodes[m_graph.blocks[block].nodes.back()].isTerminal())
                return;
            m_pc += length;
        }
        // 自然落入下一块
        m_pc = end;
        terminate(NodeOp::Jump, {}, {blockAt(end)});
    }

    void arith(NodeOp op, bool allowInt32) {
        int a = get(O(2)), b = get(O(3));
        set(O(1), add(op, {a, b}, 0, arithMode(m_cb->metadata(O(4)), allowInt32)));
    }
    void binary(NodeOp op, int32_t imm) { set(O(1), add(op, {get(O(2)), get(O(3))}, imm)); }
    void unary(NodeOp op) { set(O(1), add(op, {get(O(2))})); }

    void parseInstruction(OpcodeID op, int length) {
        switch (op) {
        case OpcodeID::op_enter: break;  // 由执行器在入口处完成
        case OpcodeID::op_mov: set(O(1), get(O(2))); break;
        case OpcodeID::op_add: arith(NodeOp::ArithAdd, true); break;
        case OpcodeID::op_sub: arith(NodeOp::ArithSub, true); break;
        case OpcodeID::op_mul: arith(NodeOp::ArithMul, true); break;
        case OpcodeID::op_div: arith(NodeOp::ArithDiv, false); break;
        case OpcodeID::op_mod: arith(NodeOp::ArithMod, true); break;
        case OpcodeID::op_bitand: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::And)); break;
        case OpcodeID::op_bitor: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::Or)); break;
        case OpcodeID::op_bitxor: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::Xor)); break;
        case OpcodeID::op_lshift: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::LShift)); break;
        case OpcodeID::op_rshift: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::RShift)); break;
        case OpcodeID::op_urshift: binary(NodeOp::BitOp, static_cast<int32_t>(slow::BitOp::URShift)); break;
        case OpcodeID::op_negate: unary(NodeOp::ArithNegate); break;
        case OpcodeID::op_bitnot: unary(NodeOp::BitNot); break;
        case OpcodeID::op_not_: unary(NodeOp::LogicalNot); break;
        case OpcodeID::op_to_number: unary(NodeOp::ToNumber); break;
        case OpcodeID::op_typeof_: unary(NodeOp::TypeOf); break;
        case OpcodeID::op_inc: set(O(1), add(NodeOp::ArithInc, {get(O(1))})); break;
        case OpcodeID::op_dec: set(O(1), add(NodeOp::ArithDec, {get(O(1))})); break;
        case OpcodeID::op_eq: binary(NodeOp::CompareEq, 0); break;
        case OpcodeID::op_neq: binary(NodeOp::CompareEq, 1); break;
        case OpcodeID::op_stricteq: binary(NodeOp::CompareStrictEq, 0); break;
        case OpcodeID::op_nstricteq: binary(NodeOp::CompareStrictEq, 1); break;
        case OpcodeID::op_less: binary(NodeOp::Compare, static_cast<int32_t>(CompareOp::Less)); break;
        case OpcodeID::op_lesseq: binary(NodeOp::Compare, static_cast<int32_t>(CompareOp::LessEq)); break;
        case OpcodeID::op_greater: binary(NodeOp::Compare, static_cast<int32_t>(CompareOp::Greater)); break;
        case OpcodeID::op_greatereq: binary(NodeOp::Compare, static_cast<int32_t>(CompareOp::GreaterEq)); break;
        case OpcodeID::op_jmp: terminate(NodeOp::Jump, {}, {blockAt(m_pc + O(1))}); break;
        case OpcodeID::op_jtrue:
            terminate(NodeOp::Branch, {get(O(1))}, {blockAt(m_pc + O(2)), blockAt(m_pc + length)});
            break;
        case OpcodeID::op_jfalse:
            terminate(NodeOp::Branch, {get(O(1))}, {blockAt(m_pc + length), blockAt(m_pc + O(2))});
            break;
        case OpcodeID::op_loop_hint: add(NodeOp::LoopHint); break;
        case OpcodeID::op_ret:
        case OpcodeID::op_end: terminate(NodeOp::Return, {get(O(1))}, {}); break;
        case OpcodeID::op_throw_: terminate(NodeOp::Throw, {get(O(1))}, {}); break;
        case OpcodeID::op_new_object: set(O(1), add(NodeOp::NewObject)); break;
        case OpcodeID::op_new_array: {
            std::vector<int> elems;
            for (int i = 0; i < O(3); ++i) elems.push_back(get(O(2) + i));
            set(O(1), add(NodeOp::NewArray, elems));
            break;
        }
        case OpcodeID::op_get_by_id: parseGetById(); break;
        case OpcodeID::op_put_by_id: parsePutById(); break;
        case OpcodeID::op_get_by_val: {
            const Metadata& md = m_cb->metadata(O(4));
            SpecMode mode = isSpeculated(md.lhsType, SpecArray) && isSpeculated(md.rhsType, SpecInt32)
                                ? SpecMode::Int32 : SpecMode::Generic;
            set(O(1), add(NodeOp::GetByVal, {get(O(2)), get(O(3))}, 0, mode));
            break;
        }
        case OpcodeID::op_put_by_val: add(NodeOp::PutByVal, {get(O(1)), get(O(2)), get(O(3))}); break;
        case OpcodeID::op_del_by_id: set(O(1), add(NodeOp::DeleteById, {get(O(2))}, O(3))); break;
        case OpcodeID::op_del_by_val: binary(NodeOp::DeleteByVal, 0); break;
        case OpcodeID::op_instanceof: binary(NodeOp::InstanceOf, 0); break;
        case OpcodeID::op_in_: binary(NodeOp::In, 0); break;
        case OpcodeID::op_get_global:
        case OpcodeID::op_try_get_global: {
            Node n;
            n.op = NodeOp::GetGlobal;
            n.imm = O(2);
            n.imm2 = op == OpcodeID::op_get_global;
            set(O(1), add(std::move(n)));
            break;
        }
        case OpcodeID::op_put_global: add(NodeOp::PutGlobal, {get(O(2))}, O(1)); break;
        case OpcodeID::op_new_func: set(O(1), add(NodeOp::NewFunction, {get(O(2))}, O(3))); break;
        case OpcodeID::op_call:
        case OpcodeID::op_construct: {
            // 参数与 this 已经由前面的 SetLocal 写进了帧（CPS 的帧总是最新的），节点只需引用 callee
            Node n;
            n.op = NodeOp::Call;
            n.children = {get(O(2))};
            n.imm = O(3);
            n.operand = O(4);
            n.imm2 = op == OpcodeID::op_construct;
            n.metadata = O(5);
            int r = add(std::move(n));
            // 被调用者可以修改自己的参数槽（它们是本帧的临时寄存器），缓存全部作废
            m_locals.clear();
            set(O(1), r);
            break;
        }
        case OpcodeID::op_get_scope: set(O(1), add(NodeOp::GetScope)); break;
        case OpcodeID::op_create_lexical_environment:
            set(O(1), add(NodeOp::CreateLexicalEnvironment, {get(O(2))}, O(3)));
            break;
        case OpcodeID::op_resolve_scope: set(O(1), add(NodeOp::ResolveScope, {get(O(2))}, O(3))); break;
        case OpcodeID::op_get_closure_var: set(O(1), add(NodeOp::GetClosureVar, {get(O(2))}, O(3))); break;
        case OpcodeID::op_put_closure_var: add(NodeOp::PutClosureVar, {get(O(1)), get(O(3))}, O(2)); break;
        default: break;  // catch_ 已在 findBlocks 中拒绝
        }
    }

    void parseGetById() {
        Metadata& md = m_cb->metadata(O(4));
        int base = get(O(2));
        if (md.mode == Metadata::CacheMode::Self && md.structure) {
            checkStructure(base, md.structure);
            set(O(1), add(NodeOp::GetByOffset, {base}, md.offset));
            return;
        }
        if (md.mode == Metadata::CacheMode::Proto && md.structure && md.holder) {
            // 属性在原型上：检查 base 的形状 + 原型对象的形状，然后直接从原型读
            checkStructure(base, md.structure);
            int holder = constant(JSValue::cell(md.holder));
            checkStructure(holder, md.holderStructure);
            set(O(1), add(NodeOp::GetByOffset, {holder}, md.offset));
            return;
        }
        Node n;
        n.op = NodeOp::GetById;
        n.children = {base};
        n.imm = O(3);
        n.metadata = O(4);
        set(O(1), add(std::move(n)));
    }

    void parsePutById() {
        Metadata& md = m_cb->metadata(O(4));
        int base = get(O(1)), value = get(O(3));
        if (md.mode == Metadata::CacheMode::Self && md.structure) {
            checkStructure(base, md.structure);
            add(NodeOp::PutByOffset, {base, value}, md.offset);
            return;
        }
        Node n;
        n.op = NodeOp::PutById;
        n.children = {base, value};
        n.imm = O(2);
        n.metadata = O(4);
        add(std::move(n));
    }

    Graph& m_graph;
    CodeBlock* m_cb;
    const int32_t* m_ins;
    int m_length;
    int m_pc = 0;
    int m_block = 0;
    std::map<int, int> m_blockAt;
    std::map<int32_t, int> m_locals;
};

}  // namespace

bool parseBytecode(Graph& g) { return ByteCodeParser(g).parse(); }

}  // namespace DFG
}  // namespace JSC
