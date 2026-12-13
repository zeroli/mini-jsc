#include "heap/MarkedBlock.h"

#include <cstdlib>
#include <cstring>
#include <new>

#include "runtime/JSCell.h"

#ifdef _WIN32
#include <malloc.h>
#endif

namespace JSC {

static void* alignedAlloc(size_t align, size_t size) {
#ifdef _WIN32
    return _aligned_malloc(size, align);
#else
    void* p = nullptr;
    return posix_memalign(&p, align, size) == 0 ? p : nullptr;
#endif
}

static void alignedFree(void* p) {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

MarkedBlock::MarkedBlock(Heap* heap, size_t cellSize) : m_heap(heap), m_cellSize(cellSize) {
    m_firstCellOffset = (sizeof(MarkedBlock) + atomSize - 1) / atomSize * atomSize;
    m_cellCount = (blockSize - m_firstCellOffset) / cellSize;
}

MarkedBlock* MarkedBlock::create(Heap* heap, size_t cellSize) {
    void* mem = alignedAlloc(blockSize, blockSize);
    if (!mem) throw std::bad_alloc();
    return new (mem) MarkedBlock(heap, cellSize);
}

void MarkedBlock::destroy(MarkedBlock* b) {
    b->forEachAllocatedCell([](JSCell* c) {
        if (c->classInfo()) c->classInfo()->destroy(c);
    });
    b->~MarkedBlock();
    alignedFree(b);
}

JSCell* MarkedBlock::cellContaining(const void* p) const {
    uintptr_t off = reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(this);
    if (off < m_firstCellOffset) return nullptr;
    size_t index = (off - m_firstCellOffset) / m_cellSize;
    if (index >= m_cellCount) return nullptr;
    char* cell = cellAt(index);
    return isAllocated(cell) ? reinterpret_cast<JSCell*>(cell) : nullptr;
}

void MarkedBlock::sweep(size_t& freedCells) {
    FreeCell* head = nullptr;
    // 倒序遍历，使空闲链表按地址升序，分配更“顺序”
    for (size_t i = m_cellCount; i-- > 0;) {
        char* p = cellAt(i);
        size_t atom = atomNumber(p);
        if (m_allocated[atom] && !m_marks[atom]) {
            auto* c = reinterpret_cast<JSCell*>(p);
            if (c->classInfo()) c->classInfo()->destroy(c);
            m_allocated[atom] = false;
            ++freedCells;
        }
        if (!m_allocated[atom]) {
            auto* f = reinterpret_cast<FreeCell*>(p);
            f->next = head;
            head = f;
        }
    }
    m_needsSweep = false;
    m_freeList = head;
}

PreciseAllocation* PreciseAllocation::create(size_t cellSize) {
    size_t total = sizeof(PreciseAllocation) + cellSize + 16;
    void* raw = std::malloc(total);
    if (!raw) throw std::bad_alloc();
    uintptr_t h = (reinterpret_cast<uintptr_t>(raw) + 15) & ~uintptr_t(15);
    auto* pa = reinterpret_cast<PreciseAllocation*>(h);
    pa->base = raw;
    pa->cellSize = cellSize;
    pa->marked = false;
    pa->allocated = true;
    return pa;
}

void PreciseAllocation::destroy(PreciseAllocation* pa) {
    JSCell* c = pa->cell();
    if (c->classInfo()) c->classInfo()->destroy(c);
    std::free(pa->base);
}

}  // namespace JSC
