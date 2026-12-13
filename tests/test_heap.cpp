#include "TestHarness.h"
#include "runtime/JSString.h"
#include "runtime/VM.h"

using namespace JSC;

namespace {
// 测试用 cell：一个可以指向另一个 cell 的链表节点
struct Node : JSCell {
    DECLARE_INFO;
    Node() : JSCell(&s_info, JSType::Object) {}
    JSValue next;
    int payload = 0;
    static int destroyed;
    ~Node() { ++destroyed; }
    static void visitChildren(JSCell* c, SlotVisitor& v) { v.append(static_cast<Node*>(c)->next); }
};
int Node::destroyed = 0;
DEFINE_INFO(Node, nullptr);

// 很大的 cell，走 PreciseAllocation
struct Big : JSCell {
    DECLARE_INFO;
    Big() : JSCell(&s_info, JSType::Object) {}
    char data[5000];
    static void visitChildren(JSCell*, SlotVisitor&) {}
};
DEFINE_INFO(Big, nullptr);

__attribute__((noinline)) void allocateGarbage(VM& vm, int n) {
    for (int i = 0; i < n; ++i) allocateCell<Node>(vm);
}
}  // namespace

TEST(heap_size_classes_and_alignment) {
    VM vm;
    auto* a = allocateCell<Node>(vm);
    auto* s = JSString::create(vm, "hello");
    CHECK(reinterpret_cast<uintptr_t>(a) % 16 == 0);
    CHECK(!PreciseAllocation::isPreciseAllocation(a));
    CHECK(MarkedBlock::blockFor(a)->cellSize() >= sizeof(Node));
    CHECK_EQ(s->value(), std::string("hello"));
    auto* big = allocateCell<Big>(vm);
    CHECK(PreciseAllocation::isPreciseAllocation(big));
    CHECK(vm.heap.findCell(reinterpret_cast<char*>(big) + 100) == big);   // 内部指针
    CHECK(vm.heap.findCell(reinterpret_cast<char*>(a) + 8) == a);
}

TEST(heap_collects_unreachable_cells) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;  // 只用显式根，结果完全确定
    Node::destroyed = 0;
    vm.heap.collect();
    const size_t base = vm.heap.liveCellCount();  // VM 自身持有的 cell（Structure 等）
    JSValue root;
    size_t id = vm.heap.addRootMarker([&](SlotVisitor& v) { v.append(root); });
    // 构造一条 10 个节点的链表，挂在 root 上
    Node* head = nullptr;
    for (int i = 0; i < 10; ++i) {
        Node* n = allocateCell<Node>(vm);
        n->next = head ? JSValue::cell(head) : JSValue::null();
        head = n;
    }
    root = JSValue::cell(head);
    allocateGarbage(vm, 1000);
    vm.heap.collect();
    CHECK_EQ(vm.heap.liveCellCount(), base + 10);
    CHECK_EQ(Node::destroyed, 1000);
    CHECK_EQ(vm.heap.stats().liveCellsAfterLastGC, base + 10);
    // 断开链表后全部回收
    root = JSValue::null();
    vm.heap.collect();
    CHECK_EQ(vm.heap.liveCellCount(), base);
    vm.heap.removeRootMarker(id);
}

TEST(heap_reuses_swept_cells) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    allocateGarbage(vm, 2000);
    size_t blocks = vm.heap.stats().blockCount;
    vm.heap.collect();
    allocateGarbage(vm, 2000);  // 应该复用清扫出来的空间
    CHECK_EQ(vm.heap.stats().blockCount, blocks);
}

TEST(heap_conservative_stack_scan_keeps_locals_alive) {
    VM vm;
    Node::destroyed = 0;
    Node* volatile local = allocateCell<Node>(vm);
    local->payload = 42;
    allocateGarbage(vm, 500);
    vm.heap.collect();
    CHECK(vm.heap.isLiveCell(local));
    CHECK_EQ(local->payload, 42);
    // 保守扫描可能让少量垃圾存活，但绝大部分应被回收
    vm.heap.liveCellCount();
    CHECK(Node::destroyed >= 450);
}

TEST(heap_marked_argument_buffer_and_defer) {
    VM vm;
    vm.heap.conservativeScanEnabled = false;
    vm.heap.collect();
    const size_t base = vm.heap.liveCellCount();
    {
        MarkedArgumentBuffer args(vm.heap);
        for (int i = 0; i < 5; ++i) args.append(JSValue::cell(JSString::create(vm, "s")));
        vm.heap.collect();
        CHECK_EQ(vm.heap.liveCellCount(), base + 5);
    }
    vm.heap.collect();
    CHECK_EQ(vm.heap.liveCellCount(), base);
    // DeferGC 期间压力模式也不会触发 GC
    vm.heap.gcStressInterval = 1;
    auto gcs = [&] { return vm.heap.stats().fullCollections + vm.heap.stats().edenCollections; };
    size_t before = gcs();
    {
        DeferGC d(vm.heap);
        allocateGarbage(vm, 10);
    }
    CHECK_EQ(gcs(), before);
    allocateGarbage(vm, 3);
    CHECK_EQ(gcs(), before + 3);
}
