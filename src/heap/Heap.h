// Heap：JSC 风格的垃圾回收堆（对应 JSC 的 heap/Heap.h）。
//
// - 分配：按尺寸级别（size class）分到不同的 MarkedBlock；每个级别一个分配器，
//   通过空闲链表 O(1) 分配。超过最大级别的走 PreciseAllocation。
// - 回收：标记-清除（mark-sweep），不移动对象。
//   * 根集合：保守扫描 C++ 栈与寄存器 + 显式注册的根（VM、解释器寄存器栈等）
//   * 标记：SlotVisitor 维护工作栈，通过 ClassInfo::visitChildren 遍历
//   * 清扫：惰性清扫（lazy sweeping）——GC 只把块标记为 needsSweep，
//     分配器需要空闲 cell 时才清扫下一个块；下次 GC 前把剩余块清扫完。
#pragma once
#include <cstddef>
#include <functional>
#include <set>
#include <unordered_set>
#include <vector>

#include "heap/MarkedBlock.h"
#include "runtime/JSCell.h"
#include "runtime/JSValue.h"

namespace JSC {

class Heap;

enum class CollectionScope { Eden, Full };

// 标记阶段的访问器（对应 JSC 的 SlotVisitor）
class SlotVisitor {
public:
    explicit SlotVisitor(Heap& heap) : m_heap(heap) {}
    void append(JSValue v) {
        if (v.isCell()) append(v.asCell());
    }
    void append(const JSCell* cell);
    // 处理工作栈直到为空；返回本次访问的 cell 数
    size_t drain(size_t budget = SIZE_MAX);
    bool isEmpty() const { return m_stack.empty(); }
    size_t visitedBytes() const { return m_visitedBytes; }
    size_t visitedCells() const { return m_visitedCells; }
    // 不检查标记位，直接把 cell 放进工作栈（重新扫描记忆集中的老对象）
    void appendUnconditionally(JSCell* c) { m_stack.push_back(c); }
    // 校验模式：用独立集合代替标记位
    std::unordered_set<const JSCell*>* verifySet = nullptr;
    Heap& heap() { return m_heap; }

private:
    Heap& m_heap;
    std::vector<JSCell*> m_stack;
    size_t m_visitedBytes = 0;
    size_t m_visitedCells = 0;
};

// 一个尺寸级别的分配器（对应 JSC 的 BlockDirectory + LocalAllocator）
struct SizeClassAllocator {
    size_t cellSize = 0;
    std::vector<MarkedBlock*> blocks;
    size_t sweepCursor = 0;   // 惰性清扫：下一个待清扫的块
    FreeCell* freeList = nullptr;
};

struct HeapStats {
    size_t fullCollections = 0;
    size_t edenCollections = 0;
    size_t liveCellsAfterLastGC = 0;
    size_t liveBytesAfterLastGC = 0;
    size_t freedCellsTotal = 0;  // 清扫时累计回收的 cell 数
    size_t blockCount = 0;
    size_t preciseCount = 0;
};

class Heap {
public:
    Heap();
    ~Heap();
    Heap(const Heap&) = delete;
    Heap& operator=(const Heap&) = delete;

    // 分配 bytes 字节的、清零的 cell 内存。可能触发 GC。
    void* allocate(size_t bytes);

    void collect(CollectionScope scope = CollectionScope::Full);
    // 把所有还没清扫的块清扫完（测试统计、析构前用）
    void sweepAll();

    using RootMarker = std::function<void(SlotVisitor&)>;
    size_t addRootMarker(RootMarker m);
    void removeRootMarker(size_t id);

    // DeferGC：计数大于 0 时分配不会触发 GC（对应 JSC 的 DeferGC）
    void deferGC() { ++m_deferDepth; }
    void undeferGC() { --m_deferDepth; }

    // 写屏障：owner 中刚刚存入了 value（对应 JSC 的 Heap::writeBarrier）。
    // 分代 GC 使用“粘性标记位”（sticky mark bits）：Eden GC 不清除标记位，已标记 = 老对象。
    // 老对象 owner 存入一个未标记（新生代）cell 时，把 owner 放进记忆集（remembered set），
    // 下次 Eden GC 会重新扫描它的子对象——否则只被老对象引用的新对象会被误回收。
    void writeBarrier(const JSCell* owner, JSValue value) {
        if (!generational || !owner || !value.isCell()) return;
        if (isMarked(owner) && !isMarked(value.asCell())) m_rememberedSet.insert(const_cast<JSCell*>(owner));
    }
    // 永久记忆：这类 cell（CodeBlock）内部有大量不经过写屏障的写入（IC 元数据、JIT 代码），
    // 每次 Eden GC 都重新扫描它们。JSC 中 CodeBlock 也会在 GC 时被特殊处理。
    void addAlwaysRemembered(JSCell* c) { m_alwaysRemembered.insert(c); }
    void removeAlwaysRemembered(JSCell* c) { m_alwaysRemembered.erase(c); }
    size_t rememberedSetSize() const { return m_rememberedSet.size(); }
    bool isRemembered(const JSCell* c) const { return m_rememberedSet.count(const_cast<JSCell*>(c)) != 0; }

    // 分代 GC 开关：关闭时每次自动 GC 都是 Full GC
    bool generational = true;
    // 校验模式：每次 GC 标记后再做一次独立的全量可达性遍历，
    // 统计“可达但未被标记”的 cell（说明漏了写屏障）
    bool verifyMarking = false;
    size_t verifierViolations = 0;

    bool isMarked(const JSCell* c) const;
    bool testAndSetMarked(const JSCell* c);
    // 保守扫描：p 是否指向（或指入）一个已分配的 cell
    JSCell* findCell(const void* p) const;
    bool isLiveCell(const void* p) const { return findCell(p) != nullptr; }

    const HeapStats& stats() const { return m_stats; }
    size_t liveCellCount();  // 会先 sweepAll
    // 遍历所有已分配的 cell（先 sweepAll，只剩存活或新分配的对象）。shell 的 --dump-* 用它找 CodeBlock
    template <class F>
    void forEachLiveCell(F f) {
        sweepAll();
        for (auto& a : m_allocators)
            for (auto* b : a.blocks) b->forEachAllocatedCell(f);
        for (auto* p : m_precise) f(p->cell());
    }
    // gcStressInterval>0 时，每分配这么多次就强制 GC，用来暴露根集合遗漏的 bug
    size_t gcStressInterval = 0;
    size_t minHeapBytes = 1 << 20;
    bool conservativeScanEnabled = true;

private:
    friend class SlotVisitor;
    static size_t sizeClassFor(size_t bytes);
    SizeClassAllocator* allocatorFor(size_t bytes);
    void* allocateSlow(SizeClassAllocator& a);
    void* allocatePrecise(size_t bytes);
    void markRoots(SlotVisitor& v);
    void scanConservatively(SlotVisitor& v);
    void sweepPrecise();
    void verify();

    std::unordered_set<JSCell*> m_rememberedSet;
    std::unordered_set<JSCell*> m_alwaysRemembered;
    size_t m_oldBytes = 0;             // 估计的老生代大小
    size_t m_lastFullLiveBytes = 0;    // 上次 Full GC 后存活字节数

    std::vector<SizeClassAllocator> m_allocators;
    std::vector<size_t> m_sizeClasses;
    std::unordered_set<MarkedBlock*> m_blockSet;   // 保守扫描用：判断地址是否落在某个块里
    std::set<PreciseAllocation*> m_precise;        // 有序，便于按地址查找
    std::vector<std::pair<size_t, RootMarker>> m_rootMarkers;
    size_t m_nextRootId = 1;
    size_t m_bytesAllocatedThisCycle = 0;
    size_t m_maxBytesBeforeGC = 1 << 20;
    size_t m_allocCount = 0;
    int m_deferDepth = 0;
    bool m_collecting = false;
    void* m_stackHigh = nullptr;
    HeapStats m_stats;
};

struct DeferGC {
    explicit DeferGC(Heap& h) : heap(h) { heap.deferGC(); }
    ~DeferGC() { heap.undeferGC(); }
    Heap& heap;
};

// 存放在 C++ 堆内存（而不是栈）上的 JSValue 列表必须注册为根，
// 否则保守栈扫描看不到它们（对应 JSC 的 MarkedArgumentBuffer）。
class MarkedArgumentBuffer {
public:
    explicit MarkedArgumentBuffer(Heap& h);
    ~MarkedArgumentBuffer();
    void append(JSValue v) { m_values.push_back(v); }
    size_t size() const { return m_values.size(); }
    JSValue& operator[](size_t i) { return m_values[i]; }
    JSValue* data() { return m_values.data(); }
    std::vector<JSValue>& values() { return m_values; }

private:
    Heap& m_heap;
    size_t m_rootId;
    std::vector<JSValue> m_values;
};

}  // namespace JSC
