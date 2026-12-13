// 内联缓存（Inline Cache）：get_by_id / put_by_id 的单态（monomorphic）缓存。
// 对应 JSC 的 bytecode/GetByIdStatus、llint/LLIntSlowPaths.cpp 中的 setupGetByIdPrototypeCache 等。
//
// 原理：同一条 get_by_id 指令看到的对象通常“形状”相同。第一次执行时走慢路径并记下
// （Structure, offset）；以后只要对象的 Structure 指针相同，属性一定在同一个槽位，
// 一次指针比较 + 一次内存加载即可完成访问。
//
// 这些缓存同时也是剖析信息：DFG（第 17 步）读取它们，把 get_by_id 编译成
// CheckStructure + GetByOffset。
#pragma once
#include "bytecode/CodeBlock.h"
#include "runtime/JSObject.h"

namespace JSC {

struct InlineCacheStats {
    uint64_t hits = 0;
    uint64_t misses = 0;
};

// 快速路径：命中返回 true 并写 out
inline bool tryGetByIdCache(Metadata& md, JSValue base, JSValue& out) {
    if (!base.isCell() || !base.asCell()->isObject()) return false;
    JSObject* o = asObject(base);
    if (o->structure() != md.structure) return false;
    if (md.mode == Metadata::CacheMode::Self) {
        out = o->getDirect(md.offset);
        return true;
    }
    if (md.mode == Metadata::CacheMode::Proto && md.holder->structure() == md.holderStructure) {
        out = md.holder->getDirect(md.offset);
        return true;
    }
    return false;
}

inline bool tryPutByIdCache(VM& vm, Metadata& md, JSValue base, JSValue value) {
    if (!base.isCell() || !base.asCell()->isObject()) return false;
    JSObject* o = asObject(base);
    if (o->structure() != md.structure) return false;
    if (md.mode == Metadata::CacheMode::Self) {
        o->putDirect(vm, md.offset, value);
        return true;
    }
    if (md.mode == Metadata::CacheMode::Transition) {
        o->setStructure(vm, md.newStructure);  // 容量相同，槽位已经存在
        o->putDirect(vm, md.offset, value);
        return true;
    }
    return false;
}

// 完整操作：先试缓存，未命中走慢路径并尝试建立缓存
JSValue getByIdWithCache(VM& vm, Metadata& md, JSValue base, Identifier name);
void putByIdWithCache(VM& vm, Metadata& md, JSValue base, Identifier name, JSValue value);

}  // namespace JSC
