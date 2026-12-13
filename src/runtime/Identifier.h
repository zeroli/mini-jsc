// Identifier：驻留（interned）的属性名（对应 JSC 的 Identifier / UniquedStringImpl）。
// 相同内容的名字在一个 VM 中只有一份 std::string，比较两个名字只需比较指针。
#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>

namespace JSC {

class Identifier {
public:
    Identifier() = default;
    const std::string& string() const { return *m_impl; }
    const std::string* impl() const { return m_impl; }
    bool isNull() const { return !m_impl; }
    bool operator==(Identifier o) const { return m_impl == o.m_impl; }
    bool operator!=(Identifier o) const { return m_impl != o.m_impl; }
    bool operator<(Identifier o) const { return m_impl < o.m_impl; }
    static Identifier fromImpl(const std::string* s) {
        Identifier i;
        i.m_impl = s;
        return i;
    }

private:
    const std::string* m_impl = nullptr;
};

struct IdentifierHash {
    size_t operator()(Identifier i) const { return std::hash<const void*>()(i.impl()); }
};

class IdentifierTable {
public:
    Identifier get(const std::string& s) { return Identifier::fromImpl(&*m_set.insert(s).first); }

private:
    std::unordered_set<std::string> m_set;  // unordered_set 的元素地址在 rehash 后保持稳定
};

// 若字符串是规范的数组下标（"0"、"17"，但不是 "01"），返回 true 并写入 index
bool parseArrayIndex(const std::string& s, uint32_t& index);

}  // namespace JSC
