// Structure：JSC 的“隐藏类”（对应 JSC 的 runtime/Structure.h）。
//
// 具有相同“形状”（相同属性、相同添加顺序、相同原型）的对象共享同一个 Structure。
// Structure 记录：属性名 → 槽位偏移（PropertyOffset）、原型、对象类型、索引类型。
//
// 给对象添加属性时不修改 Structure，而是沿“转换”（transition）到一个新的 Structure：
//
//   S0 {}  --x-->  S1 {x:0}  --y-->  S2 {x:0, y:1}
//                    \--z-->  S3 {x:0, z:1}
//
// 转换表缓存在父 Structure 里，所以以相同顺序构造的对象最终拿到同一个 Structure，
// 这让内联缓存（第 10 步）可以用“Structure 指针相等”来判断属性在哪个槽位。
//
// 删除属性或属性过多时，对象转为“字典模式”：拥有独占的 Structure 并原地修改，
// 内联缓存不再缓存它（对应 JSC 的 UncacheableDictionary）。
#pragma once
#include <map>
#include <vector>

#include "runtime/Identifier.h"
#include "runtime/JSCell.h"
#include "runtime/JSValue.h"

namespace JSC {

using PropertyOffset = int;
constexpr PropertyOffset invalidOffset = -1;
// 前 inlineCapacity 个属性直接存在对象内部，其余存在 butterfly 中
constexpr int inlineCapacity = 4;

enum PropertyAttribute : uint8_t {
    None = 0,
    DontEnum = 1 << 0,
};

enum class IndexingType : uint8_t {
    NonArray,     // 没有索引元素
    Contiguous,   // butterfly 中连续的 JSValue（可含空洞）
};

struct PropertyEntry {
    Identifier name;
    PropertyOffset offset;
    uint8_t attributes;
};

class Structure : public JSCell {
public:
    DECLARE_INFO;
    static constexpr int maxPropertiesBeforeDictionary = 64;

    static Structure* create(VM& vm, JSValue prototype, JSType objectType, const ClassInfo* objectInfo);
    // 添加属性的转换：命中转换表则复用，否则新建
    static Structure* addPropertyTransition(VM& vm, Structure* s, Identifier name, uint8_t attrs, PropertyOffset& offset);
    static Structure* toDictionary(VM& vm, Structure* s);
    static Structure* changePrototypeTransition(VM& vm, Structure* s, JSValue proto);
    static Structure* indexingTransition(VM& vm, Structure* s, IndexingType t);

    PropertyOffset get(Identifier name) const;
    const PropertyEntry* getEntry(Identifier name) const;
    // 字典模式下原地增删
    PropertyOffset addPropertyInPlace(Identifier name, uint8_t attrs);
    void removePropertyInPlace(Identifier name);

    JSValue prototype() const { return m_prototype; }
    JSType objectType() const { return m_objectType; }
    const ClassInfo* objectClassInfo() const { return m_objectInfo; }
    IndexingType indexingType() const { return m_indexingType; }
    bool isDictionary() const { return m_isDictionary; }
    unsigned id() const { return m_id; }
    const std::vector<PropertyEntry>& properties() const { return m_properties; }
    Structure* previous() const { return m_previous; }
    size_t transitionCount() const { return m_transitions.size(); }
    // 当前布局需要的 out-of-line 槽位数（容量按 2 的幂增长）
    size_t outOfLineCapacity() const { return capacityFor(m_maxOffset + 1 - inlineCapacity); }
    static size_t capacityFor(int outOfLineSize) {
        if (outOfLineSize <= 0) return 0;
        size_t c = 4;
        while (c < static_cast<size_t>(outOfLineSize)) c *= 2;
        return c;
    }

    static void visitChildren(JSCell*, SlotVisitor&);
    Structure(JSValue proto, JSType t, const ClassInfo* info, unsigned id);

private:
    static Structure* clone(VM& vm, Structure* s);

    JSValue m_prototype;
    const ClassInfo* m_objectInfo;
    JSType m_objectType;
    IndexingType m_indexingType = IndexingType::NonArray;
    bool m_isDictionary = false;
    unsigned m_id;
    int m_maxOffset = -1;
    std::vector<PropertyEntry> m_properties;   // 按添加顺序
    Structure* m_previous = nullptr;
    // 转换表：(属性名, 属性特性) -> 目标 Structure。JSC 中是弱引用，这里简化为强引用。
    std::map<std::pair<Identifier, uint8_t>, Structure*> m_transitions;
    std::map<int, Structure*> m_indexingTransitions;
};

}  // namespace JSC
