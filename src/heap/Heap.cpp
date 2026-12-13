#include "heap/Heap.h"

#include <algorithm>
#include <csetjmp>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace JSC {

// ------------------------------------------------------------------ SlotVisitor

void SlotVisitor::append(const JSCell* cell) {
    if (!cell) return;
    if (verifySet) {
        if (!verifySet->insert(cell).second) return;
        if (!m_heap.isMarked(cell)) ++m_heap.verifierViolations;
        m_stack.push_back(const_cast<JSCell*>(cell));
        return;
    }
    if (m_heap.testAndSetMarked(cell)) return;  // 已经标记过（或是老对象）
    m_stack.push_back(const_cast<JSCell*>(cell));
}

size_t SlotVisitor::drain(size_t budget) {
    size_t n = 0;
    while (!m_stack.empty() && n < budget) {
        JSCell* c = m_stack.back();
        m_stack.pop_back();
        ++n;
        ++m_visitedCells;
        m_visitedBytes += PreciseAllocation::isPreciseAllocation(c)
                              ? PreciseAllocation::fromCell(c)->cellSize
                              : MarkedBlock::blockFor(c)->cellSize();
        // classInfo 为空：内存已分配但构造函数还没跑完，跳过
        if (c->classInfo()) c->classInfo()->visitChildren(c, *this);
    }
    return n;
}

// ------------------------------------------------------------------ Heap

static void* currentThreadStackHigh() {
#ifdef _WIN32
    // 线程信息块（TIB）里记录了当前线程栈的最高地址
    return reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase;
#else
    pthread_attr_t attr;
    void* addr;
    size_t size;
    pthread_getattr_np(pthread_self(), &attr);
    pthread_attr_getstack(&attr, &addr, &size);
    pthread_attr_destroy(&attr);
    return static_cast<char*>(addr) + size;
#endif
}

Heap::Heap() {
    // 尺寸级别：16 字节步进到 128，之后大约按 1.25 倍增长
    for (size_t s = 16; s <= 128; s += 16) m_sizeClasses.push_back(s);
    for (size_t s : {160, 192, 224, 256, 320, 384, 448, 512, 640, 768, 1024, 1536, 2048})
        m_sizeClasses.push_back(s);
    m_allocators.resize(m_sizeClasses.size());
    for (size_t i = 0; i < m_sizeClasses.size(); ++i) m_allocators[i].cellSize = m_sizeClasses[i];
    m_stackHigh = currentThreadStackHigh();
}

Heap::~Heap() {
    for (auto& a : m_allocators)
        for (auto* b : a.blocks) MarkedBlock::destroy(b);
    for (auto* p : m_precise) PreciseAllocation::destroy(p);
}

size_t Heap::sizeClassFor(size_t bytes) {
    return (bytes + MarkedBlock::atomSize - 1) & ~(MarkedBlock::atomSize - 1);
}

SizeClassAllocator* Heap::allocatorFor(size_t bytes) {
    auto it = std::lower_bound(m_sizeClasses.begin(), m_sizeClasses.end(), sizeClassFor(bytes));
    if (it == m_sizeClasses.end()) return nullptr;
    return &m_allocators[it - m_sizeClasses.begin()];
}

void* Heap::allocate(size_t bytes) {
    ++m_allocCount;
    bool stress = gcStressInterval && m_allocCount % gcStressInterval == 0;
    if (!m_deferDepth && !m_collecting && (stress || m_bytesAllocatedThisCycle >= m_maxBytesBeforeGC)) {
        // 分代策略：通常做 Eden GC；老生代比上次 Full GC 后增长一倍以上时做 Full GC
        bool full = !generational || m_oldBytes > std::max(minHeapBytes, m_lastFullLiveBytes * 2);
        collect(full ? CollectionScope::Full : CollectionScope::Eden);
    }

    SizeClassAllocator* a = allocatorFor(bytes);
    if (!a) return allocatePrecise(bytes);
    void* p;
    if (a->freeList) {  // 快路径：从空闲链表弹出
        p = a->freeList;
        a->freeList = a->freeList->next;
    } else {
        p = allocateSlow(*a);
    }
    MarkedBlock::blockFor(p)->setAllocated(p);
    std::memset(p, 0, a->cellSize);
    m_bytesAllocatedThisCycle += a->cellSize;
    return p;
}

// 慢路径：沿块游标前进，取下一个块的空闲链表（需要的话先惰性清扫）；都没空间就申请新块
void* Heap::allocateSlow(SizeClassAllocator& a) {
    while (a.sweepCursor < a.blocks.size()) {
        MarkedBlock* b = a.blocks[a.sweepCursor++];
        if (b->needsSweep()) b->sweep(m_stats.freedCellsTotal);
        a.freeList = b->takeFreeList();
        if (a.freeList) {
            void* p = a.freeList;
            a.freeList = a.freeList->next;
            return p;
        }
    }
    MarkedBlock* b = MarkedBlock::create(this, a.cellSize);
    a.blocks.push_back(b);
    a.sweepCursor = a.blocks.size();
    m_blockSet.insert(b);
    ++m_stats.blockCount;
    b->sweep(m_stats.freedCellsTotal);  // 新块：全部 cell 进空闲链表
    a.freeList = b->takeFreeList();
    void* p = a.freeList;
    a.freeList = a.freeList->next;
    return p;
}

void* Heap::allocatePrecise(size_t bytes) {
    PreciseAllocation* pa = PreciseAllocation::create(bytes);
    std::memset(static_cast<void*>(pa->cell()), 0, bytes);
    m_precise.insert(pa);
    ++m_stats.preciseCount;
    m_bytesAllocatedThisCycle += bytes;
    return pa->cell();
}

bool Heap::isMarked(const JSCell* c) const {
    if (PreciseAllocation::isPreciseAllocation(c)) return PreciseAllocation::fromCell(c)->marked;
    return MarkedBlock::blockFor(c)->isMarked(c);
}

bool Heap::testAndSetMarked(const JSCell* c) {
    if (PreciseAllocation::isPreciseAllocation(c)) {
        auto* pa = PreciseAllocation::fromCell(c);
        if (pa->marked) return true;
        pa->marked = true;
        return false;
    }
    MarkedBlock* b = MarkedBlock::blockFor(c);
    if (b->isMarked(c)) return true;
    b->setMarked(c);
    return false;
}

JSCell* Heap::findCell(const void* p) const {
    if (!p) return nullptr;
    MarkedBlock* b = MarkedBlock::blockFor(p);
    if (m_blockSet.count(b)) return b->cellContaining(p);
    if (m_precise.empty()) return nullptr;
    // 找到起始地址 <= p 的最后一个大对象，再判断 p 是否落在其范围内
    auto key = reinterpret_cast<PreciseAllocation*>(const_cast<void*>(p));
    auto it = m_precise.upper_bound(key);
    if (it == m_precise.begin()) return nullptr;
    --it;
    PreciseAllocation* pa = *it;
    auto* begin = reinterpret_cast<char*>(pa->cell());
    if (p >= begin && p < begin + pa->cellSize) return pa->cell();
    return nullptr;
}

size_t Heap::addRootMarker(RootMarker m) {
    m_rootMarkers.emplace_back(m_nextRootId, std::move(m));
    return m_nextRootId++;
}

void Heap::removeRootMarker(size_t id) {
    m_rootMarkers.erase(std::remove_if(m_rootMarkers.begin(), m_rootMarkers.end(),
                                       [id](auto& p) { return p.first == id; }),
                        m_rootMarkers.end());
}

// 逐字扫描 [当前栈顶, 栈底)，看起来像 cell 指针的都当作根（保守式 GC）。
// 用 noinline 保证本函数的栈帧在 collect 的 jmp_buf 之下，从而 jmp_buf 也被扫描到。
__attribute__((noinline)) void Heap::scanConservatively(SlotVisitor& v) {
    volatile char marker = 0;
    auto lo = reinterpret_cast<uintptr_t>(&marker) & ~uintptr_t(7);
    auto hi = reinterpret_cast<uintptr_t>(m_stackHigh);
    for (uintptr_t a = lo; a < hi; a += sizeof(void*)) {
        void* word = *reinterpret_cast<void* volatile*>(a);
        if (JSCell* c = findCell(word)) v.append(c);
    }
}

void Heap::markRoots(SlotVisitor& v) {
    if (conservativeScanEnabled) {
        std::jmp_buf regs;  // setjmp 把被调用者保存寄存器溢出到栈上，让扫描能看到它们
        setjmp(regs);
        scanConservatively(v);
    }
    for (auto& r : m_rootMarkers) r.second(v);
}

void Heap::sweepAll() {
    // 清扫后空闲链表留在各自块里，分配器的游标之后会取到
    for (auto& a : m_allocators)
        for (auto* b : a.blocks)
            if (b->needsSweep()) b->sweep(m_stats.freedCellsTotal);
}

void Heap::sweepPrecise() {
    for (auto it = m_precise.begin(); it != m_precise.end();) {
        PreciseAllocation* pa = *it;
        if (!pa->marked) {
            PreciseAllocation::destroy(pa);
            ++m_stats.freedCellsTotal;
            it = m_precise.erase(it);
        } else {
            ++it;
        }
    }
}

void Heap::collect(CollectionScope scope) {
    if (m_collecting) return;
    if (!generational) scope = CollectionScope::Full;
    m_collecting = true;
    // 1. 结束上一轮的惰性清扫，保证 allocated 位准确；丢弃分配器手上的空闲链表
    sweepAll();
    for (auto& a : m_allocators) a.freeList = nullptr;
    SlotVisitor v(*this);
    if (scope == CollectionScope::Full) {
        // 2a. Full GC：清除所有标记位，记忆集也作废（所有对象都会被重新遍历）
        for (auto& a : m_allocators)
            for (auto* b : a.blocks) b->clearMarks();
        for (auto* p : m_precise) p->marked = false;
        m_rememberedSet.clear();
    } else {
        // 2b. Eden GC：保留标记位（粘性标记 = 老对象），只额外扫描记忆集
        for (JSCell* c : m_rememberedSet) v.appendUnconditionally(c);
        for (JSCell* c : m_alwaysRemembered)
            if (isMarked(c)) v.appendUnconditionally(c);
        m_rememberedSet.clear();
    }
    // 3. 标记
    markRoots(v);
    v.drain();
    if (verifyMarking) verify();
    // 未标记的永久记忆 cell 即将被清扫，从集合中移除（否则地址复用后会访问到别的对象）
    for (auto it = m_alwaysRemembered.begin(); it != m_alwaysRemembered.end();)
        it = isMarked(*it) ? std::next(it) : m_alwaysRemembered.erase(it);
    // 4. 大对象立即清扫；普通块标记为待清扫（惰性）
    sweepPrecise();
    for (auto& a : m_allocators) {
        for (auto* b : a.blocks) b->setNeedsSweep();
        a.sweepCursor = 0;
    }
    ++(scope == CollectionScope::Full ? m_stats.fullCollections : m_stats.edenCollections);
    m_stats.liveCellsAfterLastGC = v.visitedCells();
    m_stats.liveBytesAfterLastGC = v.visitedBytes();
    if (scope == CollectionScope::Full) {
        m_lastFullLiveBytes = m_oldBytes = v.visitedBytes();
    } else {
        // Eden GC 访问到的（新晋升 + 记忆集重扫）都算进老生代估计，偏大但安全
        m_oldBytes += v.visitedBytes();
    }
    m_bytesAllocatedThisCycle = 0;
    m_maxBytesBeforeGC = std::max(minHeapBytes, m_lastFullLiveBytes * 2);
    m_collecting = false;
}

// 校验：从根出发做一次不依赖标记位的完整遍历，可达却未标记的 cell 计入 verifierViolations
void Heap::verify() {
    std::unordered_set<const JSCell*> seen;
    SlotVisitor v(*this);
    v.verifySet = &seen;
    markRoots(v);
    v.drain();
}

size_t Heap::liveCellCount() {
    sweepAll();
    size_t n = 0;
    for (auto& a : m_allocators)
        for (auto* b : a.blocks) b->forEachAllocatedCell([&](JSCell*) { ++n; });
    return n + m_precise.size();
}

// ------------------------------------------------------------------ MarkedArgumentBuffer

MarkedArgumentBuffer::MarkedArgumentBuffer(Heap& h) : m_heap(h) {
    m_rootId = h.addRootMarker([this](SlotVisitor& v) {
        for (JSValue x : m_values) v.append(x);
    });
}

MarkedArgumentBuffer::~MarkedArgumentBuffer() { m_heap.removeRootMarker(m_rootId); }

}  // namespace JSC
