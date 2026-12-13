// JSCell：所有 GC 管理对象的基类（对应 JSC 的 runtime/JSCell.h）。
//
// JSC 不给 JSCell 用 C++ 虚函数，而是用一张静态的“方法表” ClassInfo，
// GC 通过 ClassInfo 里的函数指针完成遍历子对象（visitChildren）和析构（destroy）。
// mini-jsc 照搬这一设计。
//
// 头部 16 字节：ClassInfo* + 类型字节 + cellState（写屏障/分代用）+ 填充。
#pragma once
#include <cstdint>

namespace JSC {

class SlotVisitor;
class JSCell;
class VM;

enum class JSType : uint8_t {
    String,
    Structure,
    Executable,           // 函数的可执行体（字节码等）
    LexicalEnvironment,   // 闭包捕获的作用域
    Object,               // 以下都是 JSObject 子类
    Array,
    Function,
    Error,
};

struct ClassInfo {
    const char* className;
    const ClassInfo* parent;
    void (*visitChildren)(JSCell*, SlotVisitor&);
    void (*destroy)(JSCell*);
};

// 每个 cell 类型用 DECLARE_INFO 声明自己的 ClassInfo；DEFINE_INFO 在 .cpp 中定义。
// 约定：类型 T 提供 static void visitChildren(JSCell*, SlotVisitor&)。
#define DECLARE_INFO static const ::JSC::ClassInfo s_info
#define DEFINE_INFO(T, Parent)                                                              \
    const ::JSC::ClassInfo T::s_info = {#T, Parent, &T::visitChildren,                      \
                                        [](::JSC::JSCell* c) { static_cast<T*>(c)->~T(); }}

// 写屏障用到的 cell 状态（第 19 步使用）
enum class CellState : uint8_t {
    PossiblyBlack = 0,   // 老对象（已标记），写入时需要进 remembered set
    DefinitelyWhite = 1, // 新对象或者已经在 remembered set 中
};

class JSCell {
public:
    JSType type() const { return m_type; }
    const ClassInfo* classInfo() const { return m_classInfo; }
    bool isString() const { return m_type == JSType::String; }
    bool isObject() const { return m_type >= JSType::Object; }
    bool isFunction() const { return m_type == JSType::Function; }
    // 沿 ClassInfo 的 parent 链判断类型（对应 JSC 的 inherits()）
    bool inherits(const ClassInfo* info) const {
        for (auto* c = m_classInfo; c; c = c->parent)
            if (c == info) return true;
        return false;
    }
    CellState cellState() const { return m_cellState; }
    void setCellState(CellState s) { m_cellState = s; }

    static void visitChildren(JSCell*, SlotVisitor&) {}

protected:
    JSCell(const ClassInfo* info, JSType t) : m_classInfo(info), m_type(t) {}
    ~JSCell() = default;

private:
    const ClassInfo* m_classInfo;
    JSType m_type;
    CellState m_cellState = CellState::DefinitelyWhite;
};

}  // namespace JSC
