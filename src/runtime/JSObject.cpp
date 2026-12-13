#include "runtime/JSObject.h"

#include <algorithm>
#include <stdexcept>

#include "heap/Heap.h"
#include "runtime/VM.h"

namespace JSC {

DEFINE_INFO(JSObject, nullptr);
DEFINE_INFO(JSArray, &JSObject::s_info);

bool parseArrayIndex(const std::string& s, uint32_t& index) {
    if (s.empty() || s.size() > 10 || (s.size() > 1 && s[0] == '0')) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    if (v >= 0xffffffffull) return false;
    index = static_cast<uint32_t>(v);
    return true;
}

JSObject* JSObject::create(VM& vm, Structure* s) { return allocateCell<JSObject>(vm, s); }

void JSObject::setStructure(VM& vm, Structure* s) {
    m_structure = s;
    vm.heap.writeBarrier(this, JSValue::cell(s));
}

void JSObject::setPrototype(VM& vm, JSValue proto) {
    setStructure(vm, Structure::changePrototypeTransition(vm, m_structure, proto));
}

void JSObject::putDirect(VM& vm, PropertyOffset o, JSValue v) {
    if (o < inlineCapacity) m_inline[o] = v;
    else m_butterfly->property(o - inlineCapacity) = v;
    vm.heap.writeBarrier(this, v);
}

bool JSObject::getOwn(Identifier name, JSValue& out) const {
    uint32_t idx;
    if (parseArrayIndex(name.string(), idx)) return getIndex(idx, out);
    PropertyOffset o = m_structure->get(name);
    if (o == invalidOffset) return false;
    out = getDirect(o);
    return true;
}

JSValue JSObject::get(VM&, Identifier name) const {
    for (const JSObject* o = this;;) {
        JSValue v;
        if (o->getOwn(name, v)) return v;
        JSValue proto = o->prototype();
        if (!proto.isCell()) return JSValue::empty();
        o = asObject(proto);
    }
}

bool JSObject::hasProperty(VM& vm, Identifier name) const { return !get(vm, name).isEmpty(); }

void JSObject::put(VM& vm, Identifier name, JSValue v, uint8_t attrs) {
    uint32_t idx;
    if (parseArrayIndex(name.string(), idx)) {
        putIndex(vm, idx, v);
        return;
    }
    PropertyOffset o = m_structure->get(name);
    if (o != invalidOffset) {
        putDirect(vm, o, v);
        return;
    }
    // 添加新属性：先算转换后的布局，必要时扩容 butterfly，再切换 Structure
    // （顺序很重要：要先确保槽位存在，再让 Structure 声明该槽位有效）
    Structure* next = Structure::addPropertyTransition(vm, m_structure, name, attrs, o);
    if (o >= inlineCapacity) {
        uint32_t need = static_cast<uint32_t>(Structure::capacityFor(o + 1 - inlineCapacity));
        uint32_t have = m_butterfly ? m_butterfly->propertyCapacity() : 0;
        if (need > have) m_butterfly = Butterfly::grow(m_butterfly, need, m_butterfly ? m_butterfly->vectorLength() : 0);
    }
    if (next != m_structure) setStructure(vm, next);
    putDirect(vm, o, v);
}

bool JSObject::deleteProperty(VM& vm, Identifier name) {
    uint32_t idx;
    if (parseArrayIndex(name.string(), idx)) {
        if (m_butterfly && idx < m_butterfly->publicLength()) m_butterfly->element(idx) = JSValue::empty();
        return true;
    }
    PropertyOffset o = m_structure->get(name);
    if (o == invalidOffset) return true;
    // 删除属性 → 转为字典模式，之后原地修改 Structure
    if (!m_structure->isDictionary()) setStructure(vm, Structure::toDictionary(vm, m_structure));
    putDirect(vm, o, JSValue::empty());
    m_structure->removePropertyInPlace(name);
    return true;
}

bool JSObject::getIndex(uint32_t i, JSValue& out) const {
    if (!m_butterfly || i >= m_butterfly->publicLength()) return false;
    JSValue v = m_butterfly->element(i);
    if (v.isEmpty()) return false;  // 空洞
    out = v;
    return true;
}

JSValue JSObject::getIndexWithProto(VM&, uint32_t i) const {
    for (const JSObject* o = this;;) {
        JSValue v;
        if (o->getIndex(i, v)) return v;
        JSValue proto = o->prototype();
        if (!proto.isCell()) return JSValue::empty();
        o = asObject(proto);
    }
}

void JSObject::ensureIndexedCapacity(VM& vm, uint32_t length) {
    if (m_structure->indexingType() == IndexingType::NonArray)
        setStructure(vm, Structure::indexingTransition(vm, m_structure, IndexingType::Contiguous));
    uint32_t have = m_butterfly ? m_butterfly->vectorLength() : 0;
    if (length <= have) return;
    if (length > (1u << 26)) throw std::length_error("array too large");
    uint32_t cap = std::max<uint32_t>(4, have * 2);
    while (cap < length) cap *= 2;
    m_butterfly = Butterfly::grow(m_butterfly, m_butterfly ? m_butterfly->propertyCapacity() : 0, cap);
}

void JSObject::putIndex(VM& vm, uint32_t i, JSValue v) {
    ensureIndexedCapacity(vm, i + 1);
    m_butterfly->element(i) = v;
    if (i >= m_butterfly->publicLength()) m_butterfly->setPublicLength(i + 1);
    vm.heap.writeBarrier(this, v);
}

std::vector<std::string> JSObject::ownKeys(VM&) const {
    std::vector<std::string> keys;
    for (uint32_t i = 0; i < indexedLength(); ++i)
        if (!m_butterfly->element(i).isEmpty()) keys.push_back(std::to_string(i));
    for (auto& e : m_structure->properties())
        if (!(e.attributes & DontEnum)) keys.push_back(e.name.string());
    return keys;
}

void JSObject::visitChildren(JSCell* c, SlotVisitor& v) {
    auto* o = static_cast<JSObject*>(c);
    v.append(o->m_structure);
    for (auto& x : o->m_inline) v.append(x);
    if (Butterfly* b = o->m_butterfly) {
        for (uint32_t i = 0; i < b->propertyCapacity(); ++i) v.append(b->property(i));
        for (uint32_t i = 0; i < b->publicLength(); ++i) v.append(b->element(i));
    }
}

JSArray* JSArray::create(VM& vm, uint32_t initialLength) {
    auto* a = allocateCell<JSArray>(vm, vm.arrayStructure);
    if (initialLength) a->setLength(vm, initialLength);
    return a;
}

void JSArray::setLength(VM& vm, uint32_t n) {
    if (n > length()) {
        ensureIndexedCapacity(vm, n);
    } else {
        for (uint32_t i = n; i < length(); ++i) m_butterfly->element(i) = JSValue::empty();
    }
    if (m_butterfly) m_butterfly->setPublicLength(n);
}

}  // namespace JSC
