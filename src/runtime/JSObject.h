// JSObject：所有 JS 对象的基类（对应 JSC 的 runtime/JSObject.h）。
//
//  ┌───────────── JSObject (64 字节) ─────────────┐
//  │ JSCell 头 (16) │ Structure* │ Butterfly*      │
//  │ inline 槽 0..3（前 4 个命名属性直接存这里）   │
//  └──────────────────────────────────────────────┘
//
// 命名属性：Structure 给出偏移 → 偏移 < 4 在 inline 槽，否则在 butterfly 左翼。
// 索引属性：存在 butterfly 右翼（Contiguous 索引类型），带空洞（empty）。
#pragma once
#include <vector>

#include "runtime/Butterfly.h"
#include "runtime/Structure.h"

namespace JSC {

class JSObject : public JSCell {
public:
    DECLARE_INFO;
    static JSObject* create(VM& vm, Structure* s);

    Structure* structure() const { return m_structure; }
    void setStructure(VM& vm, Structure* s);
    Butterfly* butterfly() const { return m_butterfly; }
    JSValue prototype() const { return m_structure->prototype(); }
    void setPrototype(VM& vm, JSValue proto);

    // ---- 命名属性 ----
    // 沿原型链查找；找不到返回 empty
    JSValue get(VM& vm, Identifier name) const;
    // 只查自身；找到返回 true
    bool getOwn(Identifier name, JSValue& out) const;
    // 设置自身属性（存在则覆盖，否则通过 Structure 转换添加）
    void put(VM& vm, Identifier name, JSValue v, uint8_t attrs = 0);
    bool deleteProperty(VM& vm, Identifier name);
    bool hasProperty(VM& vm, Identifier name) const;

    JSValue getDirect(PropertyOffset o) const {
        return o < inlineCapacity ? m_inline[o] : m_butterfly->property(o - inlineCapacity);
    }
    void putDirect(VM& vm, PropertyOffset o, JSValue v);
    // 直接取 inline 槽地址（JIT/IC 用）
    JSValue* inlineStorage() { return m_inline; }

    // ---- 索引属性 ----
    bool getIndex(uint32_t i, JSValue& out) const;   // 只查自身
    JSValue getIndexWithProto(VM& vm, uint32_t i) const;
    void putIndex(VM& vm, uint32_t i, JSValue v);
    uint32_t indexedLength() const { return m_butterfly ? m_butterfly->publicLength() : 0; }

    // 可枚举的自身属性名（索引在前，按添加顺序的命名属性在后）
    std::vector<std::string> ownKeys(VM& vm) const;

    static void visitChildren(JSCell*, SlotVisitor&);
    ~JSObject() { Butterfly::destroy(m_butterfly); }

    explicit JSObject(Structure* s, const ClassInfo* info = &s_info)
        : JSCell(info, s->objectType()), m_structure(s) {}

protected:
    void ensureIndexedCapacity(VM& vm, uint32_t length);
    Structure* m_structure;
    Butterfly* m_butterfly = nullptr;
    JSValue m_inline[inlineCapacity];
};

// JSArray：length 就是 butterfly 的 publicLength（对应 JSC 的 runtime/JSArray.h）
class JSArray : public JSObject {
public:
    DECLARE_INFO;
    static JSArray* create(VM& vm, uint32_t initialLength = 0);
    uint32_t length() const { return indexedLength(); }
    void setLength(VM& vm, uint32_t n);
    void push(VM& vm, JSValue v) { putIndex(vm, length(), v); }
    explicit JSArray(Structure* s) : JSObject(s, &s_info) {}
};

inline JSObject* asObject(JSValue v) { return static_cast<JSObject*>(v.asCell()); }
inline bool isObject(JSValue v) { return v.isCell() && v.asCell()->isObject(); }
inline bool isArray(JSValue v) { return v.isCell() && v.asCell()->type() == JSType::Array; }

}  // namespace JSC
