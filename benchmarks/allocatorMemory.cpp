// Separate executable so heap instrumentation cannot affect timing results.
#include "offsetAllocator.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>

static std::size_t requested;

void* operator new(std::size_t bytes)
{
    requested += bytes;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace OffsetAllocator;

static void measure(const char* name, uint32 capacity, uint32 slots)
{
    const auto before = requested;
    Allocator allocator(capacity, slots);
    const auto heap = requested - before;
    const auto start = requested;
    Allocation blocks[32];
    for (auto& block : blocks) {
        block = allocator.allocate(64);
        if (block.offset == Allocation::NO_SPACE) std::abort();
    }
    for (auto block : blocks) allocator.free(block);
    if (requested != start) std::abort();
    std::printf("%s,%u,%u,%zu,%zu\n", name, capacity, slots, heap, sizeof(Allocator));
}

int main()
{
    measure("linear", 1u << 20, 8196);
    measure("mixed", 128u << 20, 24576);
    measure("default", 128u << 20, 131072);
    measure("distinct", 2281709568u, 49156);
    measure("distinct_full", 2281709568u, 32768);
    measure("maximum", 0xffffffffu, 131072);
    measure("few_slots", 0xffffffffu, 52);
}
