#include "bytecode/InlineCache.h"

#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JSC {

// 不可缓存的情况：字典模式（Structure 会原地修改）、数组 length（不在 Structure 中）、下标名
static bool cacheable(JSObject* o, Identifier name) {
    uint32_t idx;
    if (o->structure()->isDictionary() || parseArrayIndex(name.string(), idx)) return false;
    return !(o->type() == JSType::Array && name.string() == "length");
}

JSValue getByIdWithCache(VM& vm, Metadata& md, JSValue base, Identifier name) {
    JSValue result;
    if (tryGetByIdCache(md, base, result)) {
        ++vm.icStats.hits;
        return result;
    }
    ++vm.icStats.misses;
    result = getById(vm, base, name);
    if (!isObject(base)) return result;
    JSObject* o = asObject(base);
    if (!cacheable(o, name)) return result;
    Structure* s = o->structure();
    PropertyOffset off = s->get(name);
    if (off != invalidOffset) {
        md.mode = Metadata::CacheMode::Self;
        md.structure = s;
        md.offset = off;
        return result;
    }
    // 原型缓存：只缓存“直接原型”上的属性。对象 structure 不变 ⇒ 对象自身没有该属性、原型不变；
    // holder structure 不变 ⇒ 属性仍在原槽位。两次检查即可保证正确。
    JSValue proto = s->prototype();
    if (isObject(proto)) {
        JSObject* holder = asObject(proto);
        if (!holder->structure()->isDictionary()) {
            PropertyOffset hoff = holder->structure()->get(name);
            if (hoff != invalidOffset) {
                md.mode = Metadata::CacheMode::Proto;
                md.structure = s;
                md.holder = holder;
                md.holderStructure = holder->structure();
                md.offset = hoff;
            }
        }
    }
    return result;
}

void putByIdWithCache(VM& vm, Metadata& md, JSValue base, Identifier name, JSValue value) {
    if (tryPutByIdCache(vm, md, base, value)) {
        ++vm.icStats.hits;
        return;
    }
    ++vm.icStats.misses;
    Structure* before = isObject(base) ? asObject(base)->structure() : nullptr;
    putById(vm, base, name, value);
    if (!before || before->isDictionary()) return;
    JSObject* o = asObject(base);
    if (!cacheable(o, name)) return;
    Structure* after = o->structure();
    if (after == before) {
        PropertyOffset off = after->get(name);
        if (off == invalidOffset) return;
        md.mode = Metadata::CacheMode::Self;
        md.structure = after;
        md.offset = off;
    } else if (after->previous() == before && !after->isDictionary() &&
               after->outOfLineCapacity() == before->outOfLineCapacity()) {
        // 只缓存不需要扩容 butterfly 的转换（JSC 中需要扩容的转换会调用 reallocate 辅助函数）
        md.mode = Metadata::CacheMode::Transition;
        md.structure = before;
        md.newStructure = after;
        md.offset = after->get(name);
    }
}

}  // namespace JSC
