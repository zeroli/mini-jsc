// JSString：堆上的字符串 cell（对应 JSC 的 runtime/JSString.h）。
// JSC 还有 rope（延迟拼接）优化；mini-jsc 直接持有 std::string。
#pragma once
#include <string>

#include "runtime/JSCell.h"
#include "runtime/JSValue.h"

namespace JSC {

class JSString : public JSCell {
public:
    DECLARE_INFO;
    static JSString* create(VM& vm, std::string s);
    const std::string& value() const { return m_value; }
    static void visitChildren(JSCell*, SlotVisitor&) {}
    // 构造函数公开给 allocateCell 使用；外部请调用 create()
    explicit JSString(std::string s) : JSCell(&s_info, JSType::String), m_value(std::move(s)) {}

private:
    std::string m_value;
};

inline JSString* asString(JSValue v) { return static_cast<JSString*>(v.asCell()); }

}  // namespace JSC
