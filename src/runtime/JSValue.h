// JSValue：与 JavaScriptCore 相同的 64 位 NaN-boxing 编码（见 WebKit JSCJSValue.h）。
//
//   指针(JSCell*)  0000:PPPP:PPPP:PPPP   高 16 位全 0
//   double        0002:****:****:****   ~ FFFC:****  （原始位 + 2^49）
//   int32         FFFE:0000:IIII:IIII   （NumberTag | 低 32 位）
//
//   特殊值（都落在“指针区”中不可能是合法指针的小整数上）：
//   false = 0x06, true = 0x07, undefined = 0x0a, null = 0x02, empty = 0x00
//
// 这样做的好处：类型判断只需要一两次位运算；int32 与 double 都不需要堆分配。
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace JSC {

class JSCell;

class JSValue {
public:
    static constexpr uint64_t NumberTag = 0xfffe000000000000ull;
    static constexpr uint64_t DoubleEncodeOffset = 1ull << 49;
    static constexpr uint64_t OtherTag = 0x2;
    static constexpr uint64_t BoolTag = 0x4;
    static constexpr uint64_t UndefinedTag = 0x8;
    static constexpr uint64_t ValueFalse = OtherTag | BoolTag | 0;
    static constexpr uint64_t ValueTrue = OtherTag | BoolTag | 1;
    static constexpr uint64_t ValueUndefined = OtherTag | UndefinedTag;
    static constexpr uint64_t ValueNull = OtherTag;
    static constexpr uint64_t ValueEmpty = 0;
    // 只要命中这些位之一，就一定不是指针
    static constexpr uint64_t NotCellMask = NumberTag | OtherTag;

    constexpr JSValue() : m_bits(ValueEmpty) {}
    static JSValue undefined() { return fromBits(ValueUndefined); }
    static JSValue null() { return fromBits(ValueNull); }
    static JSValue empty() { return fromBits(ValueEmpty); }
    static JSValue boolean(bool b) { return fromBits(b ? ValueTrue : ValueFalse); }
    static JSValue int32(int32_t i) { return fromBits(NumberTag | static_cast<uint32_t>(i)); }
    static JSValue cell(const JSCell* c) { return fromBits(reinterpret_cast<uint64_t>(c)); }
    // 用 double 构造；能无损表示为 int32 的（且不是 -0）优先编码为 int32
    static JSValue number(double d) {
        int32_t i = static_cast<int32_t>(d);
        if (d >= -2147483648.0 && d <= 2147483647.0 && static_cast<double>(i) == d &&
            !(i == 0 && std::signbit(d)))
            return int32(i);
        return pureDouble(d);
    }
    // 强制编码为 double（DFG/FTL 里用来区分 Int32 与 Double 推测）
    static JSValue pureDouble(double d) {
        uint64_t b;
        std::memcpy(&b, &d, 8);
        return fromBits(b + DoubleEncodeOffset);
    }
    static JSValue fromBits(uint64_t b) {
        JSValue v;
        v.m_bits = b;
        return v;
    }

    uint64_t bits() const { return m_bits; }
    bool isEmpty() const { return m_bits == ValueEmpty; }
    bool isUndefined() const { return m_bits == ValueUndefined; }
    bool isNull() const { return m_bits == ValueNull; }
    bool isUndefinedOrNull() const { return (m_bits & ~UndefinedTag) == ValueNull; }
    bool isBoolean() const { return (m_bits & ~1ull) == ValueFalse; }
    bool isTrue() const { return m_bits == ValueTrue; }
    bool isFalse() const { return m_bits == ValueFalse; }
    bool isInt32() const { return (m_bits & NumberTag) == NumberTag; }
    bool isNumber() const { return (m_bits & NumberTag) != 0; }
    bool isDouble() const { return isNumber() && !isInt32(); }
    bool isCell() const { return !(m_bits & NotCellMask) && m_bits != ValueEmpty; }

    int32_t asInt32() const { return static_cast<int32_t>(m_bits); }
    bool asBoolean() const { return m_bits == ValueTrue; }
    double asDouble() const {
        uint64_t b = m_bits - DoubleEncodeOffset;
        double d;
        std::memcpy(&d, &b, 8);
        return d;
    }
    double asNumber() const { return isInt32() ? asInt32() : asDouble(); }
    JSCell* asCell() const { return reinterpret_cast<JSCell*>(m_bits); }

    bool operator==(JSValue o) const { return m_bits == o.m_bits; }
    bool operator!=(JSValue o) const { return m_bits != o.m_bits; }

private:
    uint64_t m_bits;
};

// JS 规范的 Number::toString（最短往返表示）
std::string numberToString(double d);

}  // namespace JSC
