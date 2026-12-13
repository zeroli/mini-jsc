#include "bytecode/BytecodeGenerator.h"

#include <algorithm>
#include <functional>

namespace JSC {

std::shared_ptr<UnlinkedCodeBlock> BytecodeGenerator::generate(const FunctionNode& fn,
                                                               const std::vector<std::map<std::string, int>>& outerScopes) {
    BytecodeGenerator g(fn, outerScopes);
    g.generateBody();
    return g.m_cb;
}

BytecodeGenerator::BytecodeGenerator(const FunctionNode& fn, const std::vector<std::map<std::string, int>>& outerScopes)
    : m_fn(fn), m_cb(std::make_shared<UnlinkedCodeBlock>()), m_outerScopes(outerScopes) {
    m_cb->name = fn.name.empty() ? "<anonymous>" : fn.name;
    m_cb->isProgram = fn.isProgram;
    m_cb->numParameters = static_cast<int>(fn.params.size()) + 1;
    analyzeScopes();
}

// 变量分配：
//   程序顶层 var → 全局对象属性
//   函数内未被捕获的参数/var → 寄存器；被捕获的 → 本函数的 JSLexicalEnvironment 槽位
void BytecodeGenerator::analyzeScopes() {
    if (m_fn.isProgram) {
        m_completion = virtualRegisterForLocal(0);
        m_cb->localNames.push_back("<completion>");
        m_cb->numVars = 1;
        m_scopeReg = kAnyReg;  // 顶层函数不捕获任何作用域：new_func 时用 undefined 常量
    } else {
        auto isCaptured = [&](const std::string& n) {
            return std::find(m_fn.captured.begin(), m_fn.captured.end(), n) != m_fn.captured.end();
        };
        int slots = 0;
        for (size_t i = 0; i < m_fn.params.size(); ++i) {
            m_locals[m_fn.params[i]] = virtualRegisterForArgument(static_cast<int>(i) + 1);
            if (isCaptured(m_fn.params[i])) m_closureSlots[m_fn.params[i]] = slots++;
        }
        int n = 0;
        for (auto& v : m_fn.vars) {
            if (m_locals.count(v) || m_closureSlots.count(v)) continue;
            if (isCaptured(v)) {
                m_closureSlots[v] = slots++;
                continue;
            }
            m_locals[v] = virtualRegisterForLocal(n++);
            m_cb->localNames.push_back(v);
        }
        // 被捕获的参数只通过作用域对象访问（入口处从参数寄存器拷贝进去）
        for (auto& c : m_closureSlots) m_locals.erase(c.first);
        m_cb->numClosureVars = slots;
        m_cb->needsLexicalEnvironment = slots > 0;
        // 只有真正用到作用域的函数才分配 <scope> 寄存器：有自己的作用域对象、
        // 要创建内层函数、或者引用了外层函数的变量
        bool usesOuter = false;
        for (auto& v : m_fn.freeVars)
            for (auto& s : m_outerScopes)
                if (s.count(v)) usesOuter = true;
        if (slots > 0 || m_fn.hasInnerFunctions || usesOuter) {
            m_scopeReg = virtualRegisterForLocal(n++);
            m_cb->localNames.push_back("<scope>");
            m_cb->scopeRegister = m_scopeReg;
        }
        m_cb->numVars = n;
        if (slots) m_cb->scopeChain.push_back(m_closureSlots);
    }
    for (auto& s : m_outerScopes) m_cb->scopeChain.push_back(s);
    m_cb->numCalleeLocals = m_cb->numVars;
}

BytecodeGenerator::VarLocation BytecodeGenerator::resolve(const std::string& name) {
    VarLocation loc;
    auto it = m_locals.find(name);
    if (it != m_locals.end()) {
        loc.kind = VarLocation::Local;
        loc.reg = it->second;
        return loc;
    }
    // 沿作用域链查找：scopeChain[0] 是本函数的作用域（若有），之后依次是外层函数。
    // 函数自身的名字（callee）位于“本函数作用域”与“外层作用域”之间。
    size_t own = m_cb->needsLexicalEnvironment ? 1 : 0;
    auto findIn = [&](size_t d) {
        auto s = m_cb->scopeChain[d].find(name);
        if (s == m_cb->scopeChain[d].end()) return false;
        loc.kind = VarLocation::Closure;
        loc.depth = static_cast<int>(d);
        loc.index = s->second;
        return true;
    };
    if (own && findIn(0)) return loc;
    if (!m_fn.isProgram && !m_fn.name.empty() && name == m_fn.name) {
        loc.kind = VarLocation::Callee;
        return loc;
    }
    for (size_t d = own; d < m_cb->scopeChain.size(); ++d) {
        auto s = m_cb->scopeChain[d].find(name);
        if (s != m_cb->scopeChain[d].end()) {
            loc.kind = VarLocation::Closure;
            loc.depth = static_cast<int>(d);
            loc.index = s->second;
            return loc;
        }
    }
    return loc;
}

// ------------------------------------------------------------------ 寄存器与常量

int32_t BytecodeGenerator::newTemporary() { return newContiguousTemporaries(1); }

int32_t BytecodeGenerator::newContiguousTemporaries(int n) {
    int first = m_cb->numVars + m_numTemps;
    m_numTemps += n;
    m_cb->numCalleeLocals = std::max(m_cb->numCalleeLocals, m_cb->numVars + m_numTemps);
    // 局部 i 的编号是 -1-i，编号越大的局部地址越低；返回地址最低的那个
    return virtualRegisterForLocal(first + n - 1);
}

int32_t BytecodeGenerator::constant(const ConstantValue& c) {
    auto& k = m_cb->constants;
    for (size_t i = 0; i < k.size(); ++i)
        if (k[i] == c) return FirstConstantRegisterIndex + static_cast<int32_t>(i);
    k.push_back(c);
    return FirstConstantRegisterIndex + static_cast<int32_t>(k.size() - 1);
}

int BytecodeGenerator::identifier(const std::string& s) {
    auto& ids = m_cb->identifiers;
    auto it = std::find(ids.begin(), ids.end(), s);
    if (it != ids.end()) return static_cast<int>(it - ids.begin());
    ids.push_back(s);
    return static_cast<int>(ids.size() - 1);
}

int BytecodeGenerator::functionIndex(const std::shared_ptr<FunctionNode>& f) {
    auto& fs = m_cb->functions;
    auto it = std::find(fs.begin(), fs.end(), f);
    if (it != fs.end()) return static_cast<int>(it - fs.begin());
    fs.push_back(f);
    return static_cast<int>(fs.size() - 1);
}

// ------------------------------------------------------------------ 发射

int BytecodeGenerator::emit(OpcodeID op, std::initializer_list<int32_t> operands) {
    auto& ins = m_cb->instructions;
    int pc = static_cast<int>(ins.size());
    if (m_cb->lineTable.empty() || m_cb->lineTable.back().second != m_currentLine)
        m_cb->lineTable.emplace_back(pc, m_currentLine);
    ins.push_back(static_cast<int32_t>(op));
    ins.insert(ins.end(), operands.begin(), operands.end());
    return pc;
}

void BytecodeGenerator::emitJump(OpcodeID op, Label& l, int32_t cond) {
    int pc = op == OpcodeID::op_jmp ? emit(op, {0}) : emit(op, {cond, 0});
    int operand = op == OpcodeID::op_jmp ? 1 : 2;
    if (l.position >= 0) m_cb->instructions[pc + operand] = l.position - pc;
    else l.refs.emplace_back(pc, operand);
}

void BytecodeGenerator::bind(Label& l) {
    l.position = static_cast<int>(m_cb->instructions.size());
    patch(l);
}

void BytecodeGenerator::patch(Label& l) {
    for (auto& r : l.refs) m_cb->instructions[r.first + r.second] = l.position - r.first;
    l.refs.clear();
}

int32_t BytecodeGenerator::move(int32_t dst, int32_t src) {
    if (dst == kAnyReg || dst == src) return src;
    emit(OpcodeID::op_mov, {dst, src});
    return dst;
}

// ------------------------------------------------------------------ 程序/函数体

void BytecodeGenerator::emitFunctionDecls() {
    for (auto& f : m_fn.functions) {
        int idx = functionIndex(f);
        VarLocation loc = resolve(f->name);
        if (loc.kind == VarLocation::Local) {
            emit(OpcodeID::op_new_func, {loc.reg, scopeOperand(), idx});
        } else {
            TempScope ts(*this);
            int32_t t = newTemporary();
            emit(OpcodeID::op_new_func, {t, scopeOperand(), idx});
            emitStoreVar(f->name, t);
        }
    }
}

void BytecodeGenerator::generateBody() {
    m_currentLine = m_fn.line;
    emit(OpcodeID::op_enter, {});
    if (m_scopeReg != kAnyReg) {
        // 序言：取出 callee 捕获的作用域；若本函数有被捕获变量，再建一个新作用域对象
        emit(OpcodeID::op_get_scope, {m_scopeReg});
        if (m_cb->needsLexicalEnvironment) {
            emit(OpcodeID::op_create_lexical_environment, {m_scopeReg, m_scopeReg, m_cb->numClosureVars});
            for (size_t i = 0; i < m_fn.params.size(); ++i) {
                auto c = m_closureSlots.find(m_fn.params[i]);
                if (c != m_closureSlots.end())
                    emit(OpcodeID::op_put_closure_var,
                         {m_scopeReg, c->second, virtualRegisterForArgument(static_cast<int>(i) + 1)});
            }
        }
    }
    emitFunctionDecls();
    for (auto& s : m_fn.body) emitStmt(s.get());
    if (m_fn.isProgram) emit(OpcodeID::op_end, {m_completion});
    else emit(OpcodeID::op_ret, {constant({ConstantValue::Undefined})});
    for (auto& h : m_pendingHandlers) m_cb->handlers.push_back(h);
}

// ------------------------------------------------------------------ 变量读写

int32_t BytecodeGenerator::emitLoadVar(const std::string& name, int32_t dst, bool forTypeof) {
    VarLocation loc = resolve(name);
    switch (loc.kind) {
    case VarLocation::Local: return move(dst, loc.reg);
    case VarLocation::Callee: return move(dst, 3 /* CallFrameSlot::callee */);
    case VarLocation::Closure: {
        int32_t d = finalDst(dst);
        int32_t s = m_scopeReg;  // 深度 0：直接用本函数的作用域寄存器
        if (loc.depth > 0) {
            emit(OpcodeID::op_resolve_scope, {d, m_scopeReg, loc.depth});
            s = d;
        }
        emit(OpcodeID::op_get_closure_var, {d, s, loc.index, newMetadata()});
        return d;
    }
    case VarLocation::Global: {
        int32_t d = finalDst(dst);
        emit(forTypeof ? OpcodeID::op_try_get_global : OpcodeID::op_get_global, {d, identifier(name), newMetadata()});
        return d;
    }
    }
    return dst;
}

void BytecodeGenerator::emitStoreVar(const std::string& name, int32_t value) {
    VarLocation loc = resolve(name);
    switch (loc.kind) {
    case VarLocation::Local: move(loc.reg, value); break;
    case VarLocation::Callee: break;  // 函数表达式名字是只读绑定，非严格模式下静默忽略
    case VarLocation::Closure: {
        TempScope ts(*this);
        int32_t s = m_scopeReg;
        if (loc.depth > 0) {
            s = newTemporary();
            emit(OpcodeID::op_resolve_scope, {s, m_scopeReg, loc.depth});
        }
        emit(OpcodeID::op_put_closure_var, {s, loc.index, value});
        break;
    }
    case VarLocation::Global: emit(OpcodeID::op_put_global, {identifier(name), value, newMetadata()}); break;
    }
}

// 保守判断表达式求值是否可能改变变量（用于决定能否直接复用变量寄存器）
bool BytecodeGenerator::mayHaveSideEffects(const Node* n) {
    if (!n) return false;
    switch (n->kind) {
    case NodeKind::Number: case NodeKind::String: case NodeKind::Boolean: case NodeKind::Null:
    case NodeKind::Undefined: case NodeKind::This: case NodeKind::Identifier: case NodeKind::Function:
        return false;
    case NodeKind::Unary: return mayHaveSideEffects(static_cast<const UnaryNode*>(n)->expr.get());
    case NodeKind::Binary: case NodeKind::Logical: {
        auto b = static_cast<const BinaryNode*>(n);
        return mayHaveSideEffects(b->lhs.get()) || mayHaveSideEffects(b->rhs.get());
    }
    default: return true;
    }
}

// 这些表达式只在最后一步写 dst，因此可以直接以变量寄存器为目标
static bool writesDstLast(const Node* n) {
    switch (n->kind) {
    case NodeKind::Logical: case NodeKind::ObjectLit: case NodeKind::Comma: case NodeKind::Conditional:
        return false;
    default: return true;
    }
}

// ------------------------------------------------------------------ 表达式

void BytecodeGenerator::emitBinaryOp(Tok op, int32_t d, int32_t l, int32_t r) {
    switch (op) {
    case Tok::Plus: case Tok::PlusAssign: emit(OpcodeID::op_add, {d, l, r, newMetadata()}); break;
    case Tok::Minus: case Tok::MinusAssign: emit(OpcodeID::op_sub, {d, l, r, newMetadata()}); break;
    case Tok::Star: case Tok::StarAssign: emit(OpcodeID::op_mul, {d, l, r, newMetadata()}); break;
    case Tok::Slash: case Tok::SlashAssign: emit(OpcodeID::op_div, {d, l, r, newMetadata()}); break;
    case Tok::Percent: case Tok::PercentAssign: emit(OpcodeID::op_mod, {d, l, r, newMetadata()}); break;
    case Tok::BitAnd: emit(OpcodeID::op_bitand, {d, l, r}); break;
    case Tok::BitOr: emit(OpcodeID::op_bitor, {d, l, r}); break;
    case Tok::BitXor: emit(OpcodeID::op_bitxor, {d, l, r}); break;
    case Tok::Shl: emit(OpcodeID::op_lshift, {d, l, r}); break;
    case Tok::Shr: emit(OpcodeID::op_rshift, {d, l, r}); break;
    case Tok::UShr: emit(OpcodeID::op_urshift, {d, l, r}); break;
    case Tok::Eq: emit(OpcodeID::op_eq, {d, l, r}); break;
    case Tok::NotEq: emit(OpcodeID::op_neq, {d, l, r}); break;
    case Tok::StrictEq: emit(OpcodeID::op_stricteq, {d, l, r}); break;
    case Tok::StrictNotEq: emit(OpcodeID::op_nstricteq, {d, l, r}); break;
    case Tok::Less: emit(OpcodeID::op_less, {d, l, r}); break;
    case Tok::LessEq: emit(OpcodeID::op_lesseq, {d, l, r}); break;
    case Tok::Greater: emit(OpcodeID::op_greater, {d, l, r}); break;
    case Tok::GreaterEq: emit(OpcodeID::op_greatereq, {d, l, r}); break;
    case Tok::Instanceof: emit(OpcodeID::op_instanceof, {d, l, r}); break;
    case Tok::In: emit(OpcodeID::op_in_, {d, l, r}); break;
    default: throw SyntaxError("unsupported binary operator");
    }
}

int32_t BytecodeGenerator::emitBinary(const BinaryNode* n, int32_t dst) {
    int32_t d = finalDst(dst);
    TempScope ts(*this);
    int32_t l = emitExpr(n->lhs.get());
    // 左操作数是变量寄存器、而右操作数可能修改它时，先拷贝一份
    if (!isConstantRegister(l) && (l >= 0 || -1 - l < m_cb->numVars) && mayHaveSideEffects(n->rhs.get()))
        l = move(newTemporary(), l);
    int32_t r = emitExpr(n->rhs.get());
    emitBinaryOp(n->op, d, l, r);
    return d;
}

int32_t BytecodeGenerator::emitLogical(const BinaryNode* n, int32_t dst) {
    int32_t d = finalDst(dst);
    Label end;
    emitExpr(n->lhs.get(), d);
    emitJump(n->op == Tok::AndAnd ? OpcodeID::op_jfalse : OpcodeID::op_jtrue, end, d);
    emitExpr(n->rhs.get(), d);
    bind(end);
    return d;
}

int32_t BytecodeGenerator::emitAssign(const AssignNode* n, int32_t dst) {
    const Node* t = n->target.get();
    bool compound = n->op != Tok::Assign;
    if (t->kind == NodeKind::Identifier) {
        const std::string& name = static_cast<const IdentifierNode*>(t)->name;
        VarLocation loc = resolve(name);
        if (loc.kind == VarLocation::Local) {
            if (!compound) {
                if (writesDstLast(n->value.get())) emitExpr(n->value.get(), loc.reg);
                else {
                    TempScope ts(*this);
                    move(loc.reg, emitExpr(n->value.get()));
                }
            } else {
                TempScope ts(*this);
                int32_t old = loc.reg;
                if (mayHaveSideEffects(n->value.get())) old = move(newTemporary(), loc.reg);
                int32_t v = emitExpr(n->value.get());
                emitBinaryOp(n->op, loc.reg, old, v);
            }
            return move(dst, loc.reg);
        }
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        if (!compound) {
            emitExpr(n->value.get(), d);
        } else {
            int32_t old = emitLoadVar(name, newTemporary());
            int32_t v = emitExpr(n->value.get());
            emitBinaryOp(n->op, d, old, v);
        }
        emitStoreVar(name, d);
        return d;
    }
    int32_t d = finalDst(dst);
    TempScope ts(*this);
    if (t->kind == NodeKind::Member) {
        auto m = static_cast<const MemberNode*>(t);
        int32_t base = emitExpr(m->object.get(), newTemporary());
        int id = identifier(m->name);
        if (!compound) {
            emitExpr(n->value.get(), d);
        } else {
            int32_t old = newTemporary();
            emit(OpcodeID::op_get_by_id, {old, base, id, newMetadata()});
            int32_t v = emitExpr(n->value.get());
            emitBinaryOp(n->op, d, old, v);
        }
        emit(OpcodeID::op_put_by_id, {base, id, d, newMetadata()});
    } else {
        auto m = static_cast<const IndexNode*>(t);
        int32_t base = emitExpr(m->object.get(), newTemporary());
        int32_t key = emitExpr(m->index.get(), newTemporary());
        if (!compound) {
            emitExpr(n->value.get(), d);
        } else {
            int32_t old = newTemporary();
            emit(OpcodeID::op_get_by_val, {old, base, key, newMetadata()});
            int32_t v = emitExpr(n->value.get());
            emitBinaryOp(n->op, d, old, v);
        }
        emit(OpcodeID::op_put_by_val, {base, key, d, newMetadata()});
    }
    return d;
}

int32_t BytecodeGenerator::emitUpdate(const UpdateNode* n, int32_t dst) {
    OpcodeID op = n->increment ? OpcodeID::op_inc : OpcodeID::op_dec;
    const Node* t = n->target.get();
    if (t->kind == NodeKind::Identifier) {
        const std::string& name = static_cast<const IdentifierNode*>(t)->name;
        VarLocation loc = resolve(name);
        if (loc.kind == VarLocation::Local) {
            if (n->prefix) {
                emit(op, {loc.reg});
                return move(dst, loc.reg);
            }
            int32_t d = finalDst(dst);
            emit(OpcodeID::op_to_number, {d, loc.reg});
            emit(op, {loc.reg});
            return d;
        }
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        int32_t v = emitLoadVar(name, n->prefix ? d : newTemporary());
        if (!n->prefix) emit(OpcodeID::op_to_number, {d, v});
        emit(op, {v});
        emitStoreVar(name, v);
        return d;
    }
    int32_t d = finalDst(dst);
    TempScope ts(*this);
    int32_t v = n->prefix ? d : newTemporary();
    if (t->kind == NodeKind::Member) {
        auto m = static_cast<const MemberNode*>(t);
        int32_t base = emitExpr(m->object.get(), newTemporary());
        int id = identifier(m->name);
        emit(OpcodeID::op_get_by_id, {v, base, id, newMetadata()});
        if (!n->prefix) emit(OpcodeID::op_to_number, {d, v});
        emit(op, {v});
        emit(OpcodeID::op_put_by_id, {base, id, v, newMetadata()});
    } else {
        auto m = static_cast<const IndexNode*>(t);
        int32_t base = emitExpr(m->object.get(), newTemporary());
        int32_t key = emitExpr(m->index.get(), newTemporary());
        emit(OpcodeID::op_get_by_val, {v, base, key, newMetadata()});
        if (!n->prefix) emit(OpcodeID::op_to_number, {d, v});
        emit(op, {v});
        emit(OpcodeID::op_put_by_val, {base, key, v, newMetadata()});
    }
    return d;
}

int32_t BytecodeGenerator::emitCall(const CallNode* n, int32_t dst) {
    int32_t d = finalDst(dst);
    TempScope ts(*this);
    int32_t callee = newTemporary();
    int argc = static_cast<int>(n->args.size()) + 1;
    // 新帧：[头 5 个槽 | this | 参数...]，必须位于当前所有活跃临时寄存器之下
    int32_t frame = newContiguousTemporaries(CallFrameHeaderSize + argc);
    int32_t thisReg = frame + CallFrameSlot::thisArgument;
    const Node* c = n->callee.get();
    if (n->kind == NodeKind::Call && c->kind == NodeKind::Member) {
        auto m = static_cast<const MemberNode*>(c);
        emitExpr(m->object.get(), thisReg);
        emit(OpcodeID::op_get_by_id, {callee, thisReg, identifier(m->name), newMetadata()});
    } else if (n->kind == NodeKind::Call && c->kind == NodeKind::Index) {
        auto m = static_cast<const IndexNode*>(c);
        emitExpr(m->object.get(), thisReg);
        TempScope inner(*this);
        int32_t key = emitExpr(m->index.get());
        emit(OpcodeID::op_get_by_val, {callee, thisReg, key, newMetadata()});
    } else {
        emitExpr(c, callee);
        emit(OpcodeID::op_mov, {thisReg, constant({ConstantValue::Undefined})});
    }
    for (int i = 0; i < argc - 1; ++i) {
        TempScope inner(*this);
        emitExpr(n->args[i].get(), frame + CallFrameSlot::firstArgument + i);
    }
    emit(n->kind == NodeKind::Call ? OpcodeID::op_call : OpcodeID::op_construct, {d, callee, argc, frame, newMetadata()});
    return d;
}

int32_t BytecodeGenerator::emitExpr(const Node* n, int32_t dst) {
    int savedLine = m_currentLine;
    if (n->line) m_currentLine = n->line;
    struct LineRestore {
        int& l;
        int v;
        ~LineRestore() { l = v; }
    } lr{m_currentLine, savedLine};

    switch (n->kind) {
    case NodeKind::Number: return move(dst, numberConstant(static_cast<const NumberNode*>(n)->value));
    case NodeKind::String: return move(dst, constant({ConstantValue::String, 0, static_cast<const StringNode*>(n)->value}));
    case NodeKind::Boolean:
        return move(dst, constant({static_cast<const BooleanNode*>(n)->value ? ConstantValue::True : ConstantValue::False}));
    case NodeKind::Null: return move(dst, constant({ConstantValue::Null}));
    case NodeKind::Undefined: return move(dst, constant({ConstantValue::Undefined}));
    case NodeKind::This:
        if (m_fn.isProgram) return move(dst, constant({ConstantValue::Undefined}));
        return move(dst, virtualRegisterForArgument(0));
    case NodeKind::Identifier: return emitLoadVar(static_cast<const IdentifierNode*>(n)->name, dst);
    case NodeKind::ArrayLit: {
        auto a = static_cast<const ArrayNode*>(n);
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        int count = static_cast<int>(a->elements.size());
        int32_t base = count ? newContiguousTemporaries(count) : 0;
        for (int i = 0; i < count; ++i) {
            TempScope inner(*this);
            emitExpr(a->elements[i].get(), base + i);
        }
        emit(OpcodeID::op_new_array, {d, base, count});
        return d;
    }
    case NodeKind::ObjectLit: {
        auto o = static_cast<const ObjectNode*>(n);
        int32_t d = finalDst(dst);
        emit(OpcodeID::op_new_object, {d});
        for (auto& p : o->props) {
            TempScope ts(*this);
            int32_t v = emitExpr(p.second.get());
            emit(OpcodeID::op_put_by_id, {d, identifier(p.first), v, newMetadata()});
        }
        return d;
    }
    case NodeKind::Function: {
        int32_t d = finalDst(dst);
        emit(OpcodeID::op_new_func, {d, scopeOperand(), functionIndex(static_cast<const FunctionExprNode*>(n)->func)});
        return d;
    }
    case NodeKind::Unary: {
        auto u = static_cast<const UnaryNode*>(n);
        if (u->op == Tok::Delete) {
            int32_t d = finalDst(dst);
            TempScope ts(*this);
            const Node* t = u->expr.get();
            if (t->kind == NodeKind::Member) {
                auto m = static_cast<const MemberNode*>(t);
                emit(OpcodeID::op_del_by_id, {d, emitExpr(m->object.get()), identifier(m->name)});
            } else if (t->kind == NodeKind::Index) {
                auto m = static_cast<const IndexNode*>(t);
                int32_t base = emitExpr(m->object.get(), newTemporary());
                emit(OpcodeID::op_del_by_val, {d, base, emitExpr(m->index.get())});
            } else {
                emitExpr(t);  // delete 非属性引用：求值后得到 true
                move(d, constant({ConstantValue::True}));
            }
            return d;
        }
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        int32_t v;
        if (u->op == Tok::Typeof && u->expr->kind == NodeKind::Identifier)
            v = emitLoadVar(static_cast<const IdentifierNode*>(u->expr.get())->name, kAnyReg, true);
        else
            v = emitExpr(u->expr.get());
        OpcodeID op = u->op == Tok::Not ? OpcodeID::op_not_
                    : u->op == Tok::Minus ? OpcodeID::op_negate
                    : u->op == Tok::BitNot ? OpcodeID::op_bitnot
                    : u->op == Tok::Typeof ? OpcodeID::op_typeof_
                    : OpcodeID::op_to_number;
        emit(op, {d, v});
        return d;
    }
    case NodeKind::Update: return emitUpdate(static_cast<const UpdateNode*>(n), dst);
    case NodeKind::Binary: return emitBinary(static_cast<const BinaryNode*>(n), dst);
    case NodeKind::Logical: return emitLogical(static_cast<const BinaryNode*>(n), dst);
    case NodeKind::Conditional: {
        auto c = static_cast<const ConditionalNode*>(n);
        int32_t d = finalDst(dst);
        Label otherwise, end;
        emitCondJump(c->test.get(), otherwise, false);
        emitExpr(c->then.get(), d);
        emitJump(OpcodeID::op_jmp, end);
        bind(otherwise);
        emitExpr(c->otherwise.get(), d);
        bind(end);
        return d;
    }
    case NodeKind::Assign: return emitAssign(static_cast<const AssignNode*>(n), dst);
    case NodeKind::Member: {
        auto m = static_cast<const MemberNode*>(n);
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        int32_t base = emitExpr(m->object.get());
        emit(OpcodeID::op_get_by_id, {d, base, identifier(m->name), newMetadata()});
        return d;
    }
    case NodeKind::Index: {
        auto m = static_cast<const IndexNode*>(n);
        int32_t d = finalDst(dst);
        TempScope ts(*this);
        int32_t base = emitExpr(m->object.get());
        if (!isConstantRegister(base) && mayHaveSideEffects(m->index.get())) base = move(newTemporary(), base);
        int32_t key = emitExpr(m->index.get());
        emit(OpcodeID::op_get_by_val, {d, base, key, newMetadata()});
        return d;
    }
    case NodeKind::Call: case NodeKind::New: return emitCall(static_cast<const CallNode*>(n), dst);
    case NodeKind::Comma: {
        auto c = static_cast<const CommaNode*>(n);
        for (size_t i = 0; i + 1 < c->exprs.size(); ++i) {
            TempScope ts(*this);
            emitExpr(c->exprs[i].get());
        }
        return emitExpr(c->exprs.back().get(), dst);
    }
    default: throw SyntaxError("unsupported expression");
    }
}

void BytecodeGenerator::emitCondJump(const Node* cond, Label& target, bool jumpIfTrue) {
    TempScope ts(*this);
    int32_t r = emitExpr(cond);
    emitJump(jumpIfTrue ? OpcodeID::op_jtrue : OpcodeID::op_jfalse, target, r);
}

// ------------------------------------------------------------------ 语句

void BytecodeGenerator::emitStmt(const Node* n) {
    if (!n) return;
    m_currentLine = n->line;
    switch (n->kind) {
    case NodeKind::Empty: case NodeKind::FunctionDecl: break;  // 函数声明已在入口提升
    case NodeKind::ExprStmt: {
        const Node* e = static_cast<const ExprStmtNode*>(n)->expr.get();
        TempScope ts(*this);
        if (m_fn.isProgram) {
            emitExpr(e, m_completion);
        } else if (e->kind == NodeKind::Update) {
            // 结果不用：后缀 ++ 等价于前缀 ++，省掉一次 to_number
            auto u = static_cast<const UpdateNode*>(e);
            UpdateNode pre(true, u->increment, nullptr);
            pre.line = u->line;
            pre.target.reset(const_cast<Node*>(u->target.get()));
            emitUpdate(&pre, kAnyReg);
            pre.target.release();
        } else {
            emitExpr(e);
        }
        break;
    }
    case NodeKind::VarDecl:
        for (auto& d : static_cast<const VarDeclNode*>(n)->decls) {
            if (!d.second) continue;
            IdentifierNode id(d.first);
            AssignNode a(Tok::Assign, NodePtr(&id), NodePtr(const_cast<Node*>(d.second.get())));
            a.line = n->line;
            TempScope ts(*this);
            emitAssign(&a, kAnyReg);
            a.target.release();
            a.value.release();
        }
        break;
    case NodeKind::Block:
        for (auto& s : static_cast<const BlockNode*>(n)->body) emitStmt(s.get());
        break;
    case NodeKind::If: {
        auto i = static_cast<const IfNode*>(n);
        Label otherwise, end;
        emitCondJump(i->test.get(), otherwise, false);
        emitStmt(i->then.get());
        if (i->otherwise) {
            emitJump(OpcodeID::op_jmp, end);
            bind(otherwise);
            emitStmt(i->otherwise.get());
            bind(end);
        } else {
            bind(otherwise);
        }
        break;
    }
    case NodeKind::While: case NodeKind::DoWhile: case NodeKind::For:
        emitLoop(static_cast<const LoopNode*>(n));
        break;
    case NodeKind::Break: case NodeKind::Continue: {
        bool isBreak = n->kind == NodeKind::Break;
        size_t i = m_controlStack.size();
        while (i > 0 && m_controlStack[i - 1].kind != ControlContext::Loop) --i;
        if (i == 0) throw SyntaxError(isBreak ? "SyntaxError: illegal break" : "SyntaxError: illegal continue");
        ControlContext& loop = m_controlStack[i - 1];
        Label* target = isBreak ? loop.breakLabel : loop.continueLabel;
        emitJumpThroughFinally(i, loop.regionDepth, [&] { emitJump(OpcodeID::op_jmp, *target); });
        break;
    }
    case NodeKind::Return: {
        auto r = static_cast<const ReturnNode*>(n);
        TempScope ts(*this);
        int32_t v = r->value ? emitExpr(r->value.get()) : constant({ConstantValue::Undefined});
        bool hasFinally = std::any_of(m_controlStack.begin(), m_controlStack.end(),
                                      [](auto& c) { return c.kind == ControlContext::Finally; });
        if (hasFinally && !isConstantRegister(v)) v = move(newTemporary(), v);  // finally 可能改写变量
        emitJumpThroughFinally(0, 0, [&] {
            emit(m_fn.isProgram ? OpcodeID::op_end : OpcodeID::op_ret, {v});
        });
        break;
    }
    case NodeKind::Throw: {
        TempScope ts(*this);
        emit(OpcodeID::op_throw_, {emitExpr(static_cast<const ReturnNode*>(n)->value.get())});
        break;
    }
    case NodeKind::Try: emitTry(static_cast<const TryNode*>(n)); break;
    default: {
        TempScope ts(*this);
        emitExpr(n);
    }
    }
}

void BytecodeGenerator::emitLoop(const LoopNode* n) {
    Label top, cont, brk;
    ControlContext ctx{ControlContext::Loop, &brk, &cont, nullptr, m_regions.size()};
    if (n->kind == NodeKind::For && n->init) emitStmt(n->init.get());
    bind(top);
    emit(OpcodeID::op_loop_hint, {});
    if (n->kind != NodeKind::DoWhile && n->test) emitCondJump(n->test.get(), brk, false);
    m_controlStack.push_back(ctx);
    emitStmt(n->body.get());
    m_controlStack.pop_back();
    bind(cont);
    if (n->kind == NodeKind::DoWhile) {
        emitCondJump(n->test.get(), top, true);
    } else {
        if (n->kind == NodeKind::For && n->update) {
            TempScope ts(*this);
            emitExpr(n->update.get());
        }
        emitJump(OpcodeID::op_jmp, top);
    }
    bind(brk);
}

void BytecodeGenerator::pushRegion() {
    m_regions.emplace_back();
    m_regions.back().openStart = static_cast<int>(m_cb->instructions.size());
}

void BytecodeGenerator::popRegion(std::vector<HandlerInfo>& out) {
    Region& r = m_regions.back();
    int pc = static_cast<int>(m_cb->instructions.size());
    if (r.openStart >= 0 && r.openStart < pc) r.ranges.emplace_back(r.openStart, pc);
    for (auto& rg : r.ranges) out.push_back({rg.first, rg.second, -1});
    m_regions.pop_back();
}

void BytecodeGenerator::emitJumpThroughFinally(size_t targetContextDepth, size_t targetRegionDepth,
                                               const std::function<void()>& emitFinalJump) {
    // 1. 暂停（关闭）所有将被跳出的受保护区域：内联的 finally 代码不应被它们保护
    int pc = static_cast<int>(m_cb->instructions.size());
    std::vector<size_t> suspended;
    for (size_t i = targetRegionDepth; i < m_regions.size(); ++i) {
        Region& r = m_regions[i];
        if (r.openStart < 0) continue;
        if (r.openStart < pc) r.ranges.emplace_back(r.openStart, pc);
        r.openStart = -1;
        suspended.push_back(i);
    }
    // 2. 由内向外内联 finally 块
    auto saved = m_controlStack;
    for (size_t i = saved.size(); i > targetContextDepth; --i) {
        if (saved[i - 1].kind != ControlContext::Finally) continue;
        m_controlStack.assign(saved.begin(), saved.begin() + (i - 1));
        emitStmt(saved[i - 1].finallyBlock);
    }
    m_controlStack = saved;
    emitFinalJump();
    // 3. 恢复
    int resume = static_cast<int>(m_cb->instructions.size());
    for (size_t i : suspended) m_regions[i].openStart = resume;
}

// try/catch/finally 的布局：
//
//   try 块                       ← catch 区域 + finally 区域保护
//   [finally 内联] jmp after
// catchHandler:
//   catch_ e; 绑定 catch 变量
//   catch 块                     ← finally 区域保护
//   [finally 内联] jmp after
// finallyHandler:
//   catch_ t; finally 块; throw_ t
// after:
void BytecodeGenerator::emitTry(const TryNode* n) {
    bool hasCatch = n->catchBlock != nullptr;
    bool hasFinally = n->finallyBlock != nullptr;
    Label after;
    size_t finallyRegion = 0;
    std::vector<HandlerInfo> catchHandlers, finallyHandlers;

    if (hasFinally) {
        finallyRegion = m_regions.size();
        pushRegion();
        m_controlStack.push_back({ControlContext::Finally, nullptr, nullptr, n->finallyBlock.get(), m_regions.size()});
    }
    if (hasCatch) pushRegion();
    emitStmt(n->block.get());
    if (hasCatch) popRegion(catchHandlers);

    auto emitInlineFinally = [&] {
        Region& f = m_regions[finallyRegion];
        int pc = static_cast<int>(m_cb->instructions.size());
        if (f.openStart >= 0 && f.openStart < pc) f.ranges.emplace_back(f.openStart, pc);
        f.openStart = -1;
        ControlContext ctx = m_controlStack.back();
        m_controlStack.pop_back();
        emitStmt(n->finallyBlock.get());
        m_controlStack.push_back(ctx);
    };

    if (hasFinally) emitInlineFinally();
    emitJump(OpcodeID::op_jmp, after);

    if (hasCatch) {
        int target = static_cast<int>(m_cb->instructions.size());
        for (auto& h : catchHandlers) m_pendingHandlers.push_back({h.start, h.end, target});
        if (hasFinally) m_regions[finallyRegion].openStart = target;
        TempScope ts(*this);
        int32_t e = newTemporary();
        emit(OpcodeID::op_catch_, {e});
        emitStoreVar(n->catchName, e);
        emitStmt(n->catchBlock.get());
        if (hasFinally) emitInlineFinally();
        emitJump(OpcodeID::op_jmp, after);
    }

    if (hasFinally) {
        m_controlStack.pop_back();
        popRegion(finallyHandlers);
        int target = static_cast<int>(m_cb->instructions.size());
        for (auto& h : finallyHandlers) m_pendingHandlers.push_back({h.start, h.end, target});
        TempScope ts(*this);
        int32_t t = newTemporary();
        emit(OpcodeID::op_catch_, {t});
        emitStmt(n->finallyBlock.get());
        emit(OpcodeID::op_throw_, {t});
    }
    bind(after);
}

}  // namespace JSC
