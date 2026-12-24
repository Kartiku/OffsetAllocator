// Separate executable so heap instrumentation cannot affect timing results.
#include "offsetAllocator.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>

static std::size_t requested;
static std::size_t allocCount;

void* operator new(std::size_t bytes)
{
    requested += bytes;
    ++allocCount;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace OffsetAllocator;

static void measure(const char* name, uint32 capacity, uint32 slots, bool testExhausted)
{
#ifdef USE_16_BIT_NODE_INDICES
    if (slots > 65535u) slots = 65535u;
#endif
    const auto before = requested;
    const auto beforeCount = allocCount;
    Allocator allocator(capacity, slots);
    const auto heap = requested - before;
    const auto allocs = allocCount - beforeCount;

    const auto start = requested;
    const auto startCount = allocCount;
    Allocation blocks[32];
    for (auto& block : blocks) {
        block = allocator.allocate(64);
        if (block.offset == Allocation::NO_SPACE) std::abort();
    }
    for (auto block : blocks) allocator.free(block);
    if (requested != start || allocCount != startCount) std::abort();

    if (testExhausted) {
        // Fill to 0 spare slots, free half (alternating), do exact-fit refills, coalesce all.
        constexpr uint32 cap = 4096;
        constexpr uint32 exSlots = 64;
        Allocator ex(cap, exSlots);
        const auto exStart = requested;
        const auto exStartCount = allocCount;
        Allocation items[exSlots];
        for (uint32 i = 0; i < exSlots; ++i) {
            items[i] = ex.allocate(cap / exSlots);
            if (items[i].offset == Allocation::NO_SPACE) std::abort();
        }
        for (uint32 i = 0; i < exSlots; i += 2) {
            ex.free(items[i]);
        }
        for (uint32 i = 0; i < exSlots; i += 2) {
            items[i] = ex.allocate(cap / exSlots);
            if (items[i].offset == Allocation::NO_SPACE) std::abort();
        }
        for (uint32 i = 0; i < exSlots; ++i) {
            ex.free(items[i]);
        }
        if (ex.storageReport().totalFreeSpace != cap) std::abort();
        if (requested != exStart || allocCount != exStartCount) std::abort();
    }

    std::printf("%s,%u,%u,%zu,%zu,%zu,%zu\n",
                name, capacity, slots, heap, sizeof(Allocator), heap + sizeof(Allocator), allocs);
}

int main(int argc, char**)
{
    const bool testExhausted = argc > 1;
    measure("tiny", 4096u, 64u, testExhausted);
    measure("linear", 1u << 20, 8196u, testExhausted);
    measure("small_pool_many_slots", 65536u, 16384u, testExhausted);
    measure("non_pow2_slots", 128u << 20, 10924u, testExhausted);
    measure("mixed", 128u << 20, 24576u, testExhausted);
    measure("gpu_256m", 256u << 20, 65535u, testExhausted);
    measure("default", 128u << 20, 131072u, testExhausted);
    measure("distinct", 2281709568u, 49156u, testExhausted);
    measure("distinct_full", 2281709568u, 32768u, testExhausted);
    measure("maximum", 0xffffffffu, 131072u, testExhausted);
    measure("few_slots", 0xffffffffu, 52u, testExhausted);
}
