#include "runtime/VM.h"

#include "runtime/JSString.h"

namespace JSC {

VM::VM() {}
VM::~VM() {}

DEFINE_INFO(JSString, nullptr);

JSString* JSString::create(VM& vm, std::string s) { return allocateCell<JSString>(vm, std::move(s)); }

}  // namespace JSC
