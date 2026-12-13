#include "runtime/VM.h"

#include "runtime/JSObject.h"
#include "runtime/JSString.h"
#include "runtime/Structure.h"

namespace JSC {

DEFINE_INFO(JSString, nullptr);

JSString* JSString::create(VM& vm, std::string s) { return allocateCell<JSString>(vm, std::move(s)); }

VM::VM() {
    m_rootMarkerId = heap.addRootMarker([this](SlotVisitor& v) {
        v.append(nullPrototypeObjectStructure);
        v.append(arrayStructure);
        for (auto& e : m_structureCache) {
            v.append(JSValue::fromBits(e.first));
            v.append(e.second);
        }
    });
    DeferGC defer(heap);
    nullPrototypeObjectStructure = Structure::create(*this, JSValue::null(), JSType::Object, &JSObject::s_info);
    arrayStructure = Structure::create(*this, JSValue::null(), JSType::Array, &JSArray::s_info);
    arrayStructure = Structure::indexingTransition(*this, arrayStructure, IndexingType::Contiguous);
}

VM::~VM() { heap.removeRootMarker(m_rootMarkerId); }

Structure* VM::emptyStructureForPrototype(JSValue proto) {
    auto it = m_structureCache.find(proto.bits());
    if (it != m_structureCache.end()) return it->second;
    Structure* s = Structure::create(*this, proto, JSType::Object, &JSObject::s_info);
    m_structureCache[proto.bits()] = s;
    return s;
}

}  // namespace JSC
