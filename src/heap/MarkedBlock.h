// MarkedBlock：固定 16KB、按 16 字节“原子”对齐的内存块，一个块只存放一种尺寸的 cell
// （对应 JSC 的 heap/MarkedBlock.h）。
//
//  ┌──────────────── 16KB（按 16KB 对齐）────────────────┐
//  │ 块头：cellSize / marks 位图 / allocated 位图 / ...  │
//  │ cell0 │ cell1 │ cell2 │ ...                         │
//  └─────────────────────────────────────────────────────┘
//
// 因为块按自身大小对齐，任意 cell 指针 & ~(16KB-1) 就能找到块头，
// 进而 O(1) 访问标记位。
#pragma once
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace JSC {

class Heap;
class JSCell;

struct FreeCell {
    FreeCell* next;
};

class MarkedBlock {
public:
    static constexpr size_t blockSize = 16 * 1024;
    static constexpr size_t atomSize = 16;
    static constexpr size_t atomsPerBlock = blockSize / atomSize;

    static MarkedBlock* create(Heap* heap, size_t cellSize);
    static void destroy(MarkedBlock*);
    static MarkedBlock* blockFor(const void* p) {
        return reinterpret_cast<MarkedBlock*>(reinterpret_cast<uintptr_t>(p) & ~(blockSize - 1));
    }

    size_t cellSize() const { return m_cellSize; }
    size_t cellCount() const { return m_cellCount; }
    Heap* heap() const { return m_heap; }

    size_t atomNumber(const void* p) const {
        return (reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(this)) / atomSize;
    }
    bool isMarked(const void* p) const { return m_marks[atomNumber(p)]; }
    void setMarked(const void* p) { m_marks[atomNumber(p)] = true; }
    bool isAllocated(const void* p) const { return m_allocated[atomNumber(p)]; }
    void setAllocated(const void* p) { m_allocated[atomNumber(p)] = true; }
    void clearMarks() { m_marks.reset(); }

    // 给定块内任意地址，返回包含它的、已分配的 cell；否则 nullptr。
    // 保守栈扫描用它判断一个“看起来像指针”的字是否真的指向一个 cell（允许内部指针）。
    JSCell* cellContaining(const void* p) const;

    // 清扫：析构所有“已分配但未标记”的 cell，把空闲 cell 串成块内的空闲链表。
    // 每个 GC 周期每个块最多清扫一次（新分配的 cell 没有标记位，再扫会被误回收）。
    void sweep(size_t& freedCells);
    bool needsSweep() const { return m_needsSweep; }
    void setNeedsSweep() { m_needsSweep = true; m_freeList = nullptr; }
    FreeCell* takeFreeList() { FreeCell* f = m_freeList; m_freeList = nullptr; return f; }

    template <class F>
    void forEachAllocatedCell(F f) {
        for (size_t i = 0; i < m_cellCount; ++i) {
            char* p = cellAt(i);
            if (isAllocated(p)) f(reinterpret_cast<JSCell*>(p));
        }
    }

private:
    MarkedBlock(Heap* heap, size_t cellSize);
    char* cellAt(size_t i) const { return reinterpret_cast<char*>(const_cast<MarkedBlock*>(this)) + m_firstCellOffset + i * m_cellSize; }

    Heap* m_heap;
    size_t m_cellSize;
    size_t m_cellCount;
    size_t m_firstCellOffset;
    bool m_needsSweep = false;
    FreeCell* m_freeList = nullptr;
    std::bitset<atomsPerBlock> m_marks;
    std::bitset<atomsPerBlock> m_allocated;
};

// 大对象（超过最大尺寸级别）单独 malloc，对应 JSC 的 PreciseAllocation。
// 技巧（与 JSC 相同）：普通 cell 都是 16 字节对齐，而大对象的 cell 地址刻意落在
// “模 16 余 8”的位置，于是 (ptr & 8) 就能区分两种分配方式。
struct PreciseAllocation {
    static constexpr uintptr_t halfAlignment = 8;
    static PreciseAllocation* create(size_t cellSize);
    static void destroy(PreciseAllocation*);
    static bool isPreciseAllocation(const void* cell) { return reinterpret_cast<uintptr_t>(cell) & halfAlignment; }
    static PreciseAllocation* fromCell(const void* cell) {
        return reinterpret_cast<PreciseAllocation*>(const_cast<char*>(static_cast<const char*>(cell)) - sizeof(PreciseAllocation));
    }
    JSCell* cell() { return reinterpret_cast<JSCell*>(reinterpret_cast<char*>(this) + sizeof(PreciseAllocation)); }

    void* base;       // malloc 返回的原始地址
    size_t cellSize;
    bool marked;
    bool allocated;
    char padding[6];  // 头部凑成 24 字节
};
static_assert(sizeof(PreciseAllocation) % 16 == 8, "header must keep cell at 8 mod 16");

}  // namespace JSC
