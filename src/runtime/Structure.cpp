#include "runtime/Structure.h"

#include <algorithm>

#include "heap/Heap.h"
#include "runtime/VM.h"

namespace JSC {

DEFINE_INFO(Structure, nullptr);

Structure::Structure(JSValue proto, JSType t, const ClassInfo* info, unsigned id)
    : JSCell(&s_info, JSType::Structure), m_prototype(proto), m_objectInfo(info), m_objectType(t), m_id(id) {}

Structure* Structure::create(VM& vm, JSValue prototype, JSType objectType, const ClassInfo* objectInfo) {
    return allocateCell<Structure>(vm, prototype, objectType, objectInfo, vm.nextStructureID++);
}

Structure* Structure::clone(VM& vm, Structure* s) {
    Structure* n = create(vm, s->m_prototype, s->m_objectType, s->m_objectInfo);
    n->m_indexingType = s->m_indexingType;
    n->m_maxOffset = s->m_maxOffset;
    n->m_properties = s->m_properties;
    n->m_previous = s;
    return n;
}

const PropertyEntry* Structure::getEntry(Identifier name) const {
    for (auto& e : m_properties)
        if (e.name == name) return &e;
    return nullptr;
}

PropertyOffset Structure::get(Identifier name) const {
    auto* e = getEntry(name);
    return e ? e->offset : invalidOffset;
}

Structure* Structure::addPropertyTransition(VM& vm, Structure* s, Identifier name, uint8_t attrs, PropertyOffset& offset) {
    if (s->m_isDictionary) {
        offset = s->addPropertyInPlace(name, attrs);
        return s;
    }
    auto key = std::make_pair(name, attrs);
    auto it = s->m_transitions.find(key);
    if (it != s->m_transitions.end()) {
        offset = it->second->get(name);
        return it->second;
    }
    if (static_cast<int>(s->m_properties.size()) >= maxPropertiesBeforeDictionary) {
        Structure* d = toDictionary(vm, s);
        offset = d->addPropertyInPlace(name, attrs);
        return d;
    }
    Structure* n = clone(vm, s);
    offset = n->addPropertyInPlace(name, attrs);
    s->m_transitions[key] = n;
    vm.heap.writeBarrier(s, JSValue::cell(n));
    return n;
}

PropertyOffset Structure::addPropertyInPlace(Identifier name, uint8_t attrs) {
    PropertyOffset o = ++m_maxOffset;
    m_properties.push_back({name, o, attrs});
    return o;
}

void Structure::removePropertyInPlace(Identifier name) {
    m_properties.erase(std::remove_if(m_properties.begin(), m_properties.end(),
                                      [&](const PropertyEntry& e) { return e.name == name; }),
                       m_properties.end());
}

Structure* Structure::toDictionary(VM& vm, Structure* s) {
    if (s->m_isDictionary) return s;
    Structure* d = clone(vm, s);
    d->m_isDictionary = true;
    return d;
}

Structure* Structure::changePrototypeTransition(VM& vm, Structure* s, JSValue proto) {
    // 简化：改原型总是生成独立的新 Structure（JSC 中也会尽量让其变为字典）
    Structure* n = clone(vm, s);
    n->m_prototype = proto;
    n->m_isDictionary = s->m_isDictionary;
    return n;
}

Structure* Structure::indexingTransition(VM& vm, Structure* s, IndexingType t) {
    if (s->m_isDictionary) {
        s->m_indexingType = t;
        return s;
    }
    auto it = s->m_indexingTransitions.find(static_cast<int>(t));
    if (it != s->m_indexingTransitions.end()) return it->second;
    Structure* n = clone(vm, s);
    n->m_indexingType = t;
    s->m_indexingTransitions[static_cast<int>(t)] = n;
    vm.heap.writeBarrier(s, JSValue::cell(n));
    return n;
}

void Structure::visitChildren(JSCell* c, SlotVisitor& v) {
    auto* s = static_cast<Structure*>(c);
    v.append(s->m_prototype);
    v.append(s->m_previous);
    for (auto& t : s->m_transitions) v.append(t.second);
    for (auto& t : s->m_indexingTransitions) v.append(t.second);
}

}  // namespace JSC
