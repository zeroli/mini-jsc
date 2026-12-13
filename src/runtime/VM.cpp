#include "runtime/VM.h"

#include "bytecode/BytecodeGenerator.h"
#include "bytecode/CodeBlock.h"
#include "interpreter/Interpreter.h"
#include "runtime/ErrorConstructors.h"
#include "parser/Parser.h"
#include "runtime/JSFunction.h"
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
        v.append(functionStructure);
        v.append(objectPrototype);
        for (JSObject* p : errorPrototypes) v.append(p);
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
    functionStructure = Structure::create(*this, JSValue::null(), JSType::Function, &JSFunction::s_info);
    globalObject = JSObject::create(*this, emptyStructureForPrototype(JSValue::null()));
    installErrorConstructors(*this, globalObject);
    interpreter = std::make_unique<Interpreter>(*this);
}

VM::~VM() {
    interpreter.reset();
    heap.removeRootMarker(m_rootMarkerId);
}

JSValue VM::evaluate(const std::string& source) {
    std::shared_ptr<FunctionNode> ast = parse(source);
    std::shared_ptr<UnlinkedCodeBlock> unlinked = BytecodeGenerator::generate(*ast);
    // 声明实例化（对应 JSC 的 ProgramExecutable::initializeGlobalProperties）：
    // 执行前把顶层 var/函数名定义到全局对象上（已存在的保持原值）
    for (auto& name : ast->vars)
        if (!globalObject->hasProperty(*this, ident(name))) globalObject->put(*this, ident(name), JSValue::undefined());
    for (auto& f : ast->functions)
        if (!globalObject->hasProperty(*this, ident(f->name))) globalObject->put(*this, ident(f->name), JSValue::undefined());
    CodeBlock* cb = CodeBlock::create(*this, std::move(unlinked), std::move(ast));
    return interpreter->executeProgram(cb);
}

JSValue VM::call(JSValue callee, JSValue thisValue, const std::vector<JSValue>& args) {
    return interpreter->callFunction(callee, thisValue, args.data(), static_cast<int>(args.size()));
}

Structure* VM::emptyStructureForPrototype(JSValue proto) {
    auto it = m_structureCache.find(proto.bits());
    if (it != m_structureCache.end()) return it->second;
    Structure* s = Structure::create(*this, proto, JSType::Object, &JSObject::s_info);
    m_structureCache[proto.bits()] = s;
    return s;
}

}  // namespace JSC
