// Butterfly：JSC 对象的“蝴蝶”存储（对应 JSC 的 runtime/Butterfly.h）。
//
// 一块连续内存，指针指向“中间”：
//
//        out-of-line 属性（向左增长）      索引元素（向右增长）
//   ┌────────┬────────┬───────────────┬────────┬────────┬─────┐
//   │ prop1  │ prop0  │ IndexingHeader│ elem0  │ elem1  │ ... │
//   └────────┴────────┴───────────────┴────────┴────────┴─────┘
//                                     ▲
//                              Butterfly* 指向这里
//
// out-of-line 属性 i 在头部左边第 i+1 个槽，元素 i 在 base[i]，两者都是一次加载，
// 这就是名字“蝴蝶”的由来（两翼展开）。JSC 的 IndexingHeader 只有 8 字节，
// 属性容量从 Structure 推出；mini-jsc 把容量也放进头部，让 butterfly 自描述。
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "runtime/JSValue.h"

namespace JSC {

struct IndexingHeader {
    uint32_t publicLength;      // 数组的 length
    uint32_t vectorLength;      // 已分配的元素槽位数
    uint32_t propertyCapacity;  // 左翼 out-of-line 属性槽位数
    uint32_t unused;
};

class Butterfly {
public:
    // 分配一个新的 butterfly。新槽位都是 empty（位模式为 0）。
    static Butterfly* create(uint32_t propertyCapacity, uint32_t vectorLength) {
        size_t bytes = sizeof(JSValue) * (size_t(propertyCapacity) + vectorLength) + sizeof(IndexingHeader);
        char* base = static_cast<char*>(std::calloc(1, bytes));
        auto* b = reinterpret_cast<Butterfly*>(base + sizeof(JSValue) * propertyCapacity + sizeof(IndexingHeader));
        b->header()->vectorLength = vectorLength;
        b->header()->propertyCapacity = propertyCapacity;
        return b;
    }
    static void destroy(Butterfly* b) {
        if (b) std::free(b->base());
    }
    // 扩容：保留旧内容，返回新的 butterfly，旧的被释放。old 可以为空。
    static Butterfly* grow(Butterfly* old, uint32_t newPropCap, uint32_t newVectorLength) {
        Butterfly* b = create(newPropCap, newVectorLength);
        if (old) {
            for (uint32_t i = 0; i < old->propertyCapacity() && i < newPropCap; ++i) b->property(i) = old->property(i);
            uint32_t n = old->vectorLength() < newVectorLength ? old->vectorLength() : newVectorLength;
            for (uint32_t i = 0; i < n; ++i) b->element(i) = old->element(i);
            b->header()->publicLength = old->publicLength() < newVectorLength ? old->publicLength() : newVectorLength;
            destroy(old);
        }
        return b;
    }

    IndexingHeader* header() { return reinterpret_cast<IndexingHeader*>(reinterpret_cast<char*>(this) - sizeof(IndexingHeader)); }
    JSValue& property(size_t i) { return reinterpret_cast<JSValue*>(header())[-1 - static_cast<ptrdiff_t>(i)]; }
    JSValue& element(size_t i) { return reinterpret_cast<JSValue*>(this)[i]; }
    uint32_t publicLength() { return header()->publicLength; }
    void setPublicLength(uint32_t n) { header()->publicLength = n; }
    uint32_t vectorLength() { return header()->vectorLength; }
    uint32_t propertyCapacity() { return header()->propertyCapacity; }

private:
    char* base() {
        return reinterpret_cast<char*>(this) - sizeof(IndexingHeader) - sizeof(JSValue) * propertyCapacity();
    }
};

}  // namespace JSC
