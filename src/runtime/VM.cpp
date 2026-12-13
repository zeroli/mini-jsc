#include "runtime/VM.h"

#include "bytecode/BytecodeGenerator.h"
#include "bytecode/CodeBlock.h"
#include "interpreter/Interpreter.h"
#include "parser/Parser.h"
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
        v.append(globalObject);
        v.append(exception);
        for (auto& e : m_structureCache) {
            v.append(JSValue::fromBits(e.first));
            v.append(e.second);
        }
    });
    DeferGC defer(heap);
    nullPrototypeObjectStructure = Structure::create(*this, JSValue::null(), JSType::Object, &JSObject::s_info);
    arrayStructure = Structure::create(*this, JSValue::null(), JSType::Array, &JSArray::s_info);
    arrayStructure = Structure::indexingTransition(*this, arrayStructure, IndexingType::Contiguous);
    globalObject = JSObject::create(*this, emptyStructureForPrototype(JSValue::null()));
    interpreter = std::make_unique<Interpreter>(*this);
}

VM::~VM() {
    interpreter.reset();
    heap.removeRootMarker(m_rootMarkerId);
}

JSValue VM::evaluate(const std::string& source) {
    std::shared_ptr<FunctionNode> ast = parse(source);
    std::shared_ptr<UnlinkedCodeBlock> unlinked = BytecodeGenerator::generate(*ast);
    CodeBlock* cb = CodeBlock::create(*this, std::move(unlinked), std::move(ast));
    return interpreter->executeProgram(cb);
}

Structure* VM::emptyStructureForPrototype(JSValue proto) {
    auto it = m_structureCache.find(proto.bits());
    if (it != m_structureCache.end()) return it->second;
    Structure* s = Structure::create(*this, proto, JSType::Object, &JSObject::s_info);
    m_structureCache[proto.bits()] = s;
    return s;
}

}  // namespace JSC
