// Compile this TU separately from the allocator, without LTO.
#include "offsetAllocator.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace OffsetAllocator;
using Clock = std::chrono::steady_clock;
using Blocks = std::vector<Allocation>;

static void check(bool ok, const char* msg = "Unexpected allocation outcome")
{
    if (!ok) {
        std::fprintf(stderr, "%s\n", msg);
        std::exit(1);
    }
}

struct Timing
{
    long long ns = 0;
    uint32 count = 0;

    template<class Work>
    void batch(uint32 n, Work work)
    {
        auto start = Clock::now();
        work();
        auto end = Clock::now();
        ns += std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
        count += n;
    }

    void report(const char* scenario, const char* op) const
    {
        std::printf("%s,%s,%u,%.5f\n", scenario, op, count, double(ns) / count);
    }
};

static void linear()
{
    constexpr uint32 n = 8192;
    Allocator pool(1u << 20, n + 4);
    Blocks blocks(n);
    Timing alloc, release;
    for (int round = 0; round < 16; ++round) {
        alloc.batch(n, [&] {
            for (auto& b : blocks) b = pool.allocate(64);
        });
        for (uint32 i = 0; i < n; ++i) check(blocks[i].offset == i * 64);
        release.batch(n, [&] {
            for (uint32 i = n; i > 0; --i) pool.free(blocks[i - 1]);
        });
        check(pool.storageReport().totalFreeSpace == 1u << 20);
    }
    alloc.report("linear", "allocate");
    release.report("linear", "free");
}

static void linearFifo()
{
    constexpr uint32 n = 8192;
    Allocator pool(1u << 20, n + 4);
    Blocks blocks(n);
    Timing alloc, release;
    for (int round = 0; round < 16; ++round) {
        alloc.batch(n, [&] {
            for (auto& b : blocks) b = pool.allocate(64);
        });
        for (uint32 i = 0; i < n; ++i) check(blocks[i].offset == i * 64, "linearFifo offset");
        release.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) pool.free(blocks[i]);
        });
        check(pool.storageReport().totalFreeSpace == 1u << 20, "linearFifo free");
    }
    alloc.report("linear_fifo", "allocate");
    release.report("linear_fifo", "free");
}

static void linearRandom()
{
    constexpr uint32 n = 8192;
    Allocator pool(1u << 20, n + 4);
    Blocks blocks(n);
    std::vector<uint32> order(n);
    for (uint32 i = 0; i < n; ++i) order[i] = i;
    std::mt19937 rng(987654);
    Timing alloc, release;
    for (int round = 0; round < 16; ++round) {
        alloc.batch(n, [&] {
            for (auto& b : blocks) b = pool.allocate(64);
        });
        for (uint32 i = 0; i < n; ++i) check(blocks[i].offset == i * 64, "linearRandom offset");
        std::shuffle(order.begin(), order.end(), rng);
        release.batch(n, [&] {
            for (uint32 idx : order) pool.free(blocks[idx]);
        });
        check(pool.storageReport().totalFreeSpace == 1u << 20, "linearRandom free");
    }
    alloc.report("linear_random", "allocate");
    release.report("linear_random", "free");
}

static void mixed()
{
    constexpr uint32 live = 8192, n = 512, capacity = 128u << 20;
    Allocator pool(capacity, live * 3);
    std::mt19937 rng(314159);
    Blocks active(live), batch(n);
    std::vector<uint32> sizes(n), slots(live);
    auto nextSize = [&] { return (1u + rng() % 512) * 16; };
    for (uint32 i = 0; i < live; ++i) {
        slots[i] = i;
        active[i] = pool.allocate(nextSize());
        check(active[i].offset != Allocation::NO_SPACE, "realisticGpu init");
    }
    Timing alloc, release;
    for (int round = 0; round < 256; ++round) {
        for (uint32 i = 0; i < n; ++i) {
            std::swap(slots[i], slots[i + rng() % (live - i)]);
            batch[i] = active[slots[i]];
            sizes[i] = nextSize();
        }
        release.batch(n, [&] {
            for (auto b : batch) pool.free(b);
        });
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) batch[i] = pool.allocate(sizes[i]);
        });
        for (uint32 i = 0; i < n; ++i) {
            check(batch[i].offset != Allocation::NO_SPACE, "realisticGpu alloc");
            active[slots[i]] = batch[i];
        }
    }
    for (auto b : active) pool.free(b);
    check(pool.storageReport().totalFreeSpace == capacity, "realisticGpu free");
    alloc.report("mixed", "allocate");
    release.report("mixed", "free");
}

// 2 GiB pool with log-uniform GPU-style allocations (256 B to 4 MiB, aligned to 256 B).
static void realisticGpu()
{
    constexpr uint32 live = 4096, n = 512, capacity = 2u << 30, maxSlots = 16384;
    Allocator pool(capacity, maxSlots);
    std::mt19937 rng(271828);
    Blocks active(live), batch(n);
    std::vector<uint32> sizes(n), slots(live);
    auto nextSize = [&] {
        // Log-uniform exponent in [8, 18] (256 B .. 256 KiB) plus occasional larger up to 4 MiB.
        uint32 r = rng() % 100;
        if (r < 96) {
            uint32 shift = 8 + (rng() % 10); // 256 B .. 128 KiB
            uint32 base = 1u << shift;
            uint32 frac = rng() % base;
            return ((base + frac) & ~255u);
        } else {
            uint32 shift = 18 + (rng() % 4); // 256 KiB .. 2 MiB
            uint32 base = 1u << shift;
            uint32 frac = rng() % base;
            return ((base + frac) & ~255u);
        }
    };
    for (uint32 i = 0; i < live; ++i) {
        slots[i] = i;
        active[i] = pool.allocate(nextSize());
        check(active[i].offset != Allocation::NO_SPACE, "realisticGpu init");
    }
    Timing alloc, release;
    for (int round = 0; round < 256; ++round) {
        for (uint32 i = 0; i < n; ++i) {
            std::swap(slots[i], slots[i + rng() % (live - i)]);
            batch[i] = active[slots[i]];
            sizes[i] = nextSize();
        }
        release.batch(n, [&] {
            for (auto b : batch) pool.free(b);
        });
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) batch[i] = pool.allocate(sizes[i]);
        });
        for (uint32 i = 0; i < n; ++i) {
            check(batch[i].offset != Allocation::NO_SPACE, "realisticGpu alloc");
            active[slots[i]] = batch[i];
        }
    }
    for (auto b : active) pool.free(b);
    check(pool.storageReport().totalFreeSpace == capacity, "realisticGpu free");
    alloc.report("realistic_gpu", "allocate");
    release.report("realistic_gpu", "free");
}

// High node-slot occupancy (~76-82%) crossing exact-index activation threshold under churn.
static void highOccMixed()
{
    constexpr uint32 maxSlots = 16384, live = 11000, n = 512, capacity = 128u << 20;
    Allocator pool(capacity, maxSlots);
    std::mt19937 rng(161803);
    Blocks active(live), batch(n);
    std::vector<uint32> sizes(n), slots(live);
    auto nextSize = [&] { return (1u + rng() % 256) * 16; };
    for (uint32 i = 0; i < live; ++i) {
        slots[i] = i;
        active[i] = pool.allocate(nextSize());
        check(active[i].offset != Allocation::NO_SPACE, "highOccMixed init");
    }
    Timing alloc, release;
    for (int round = 0; round < 256; ++round) {
        for (uint32 i = 0; i < n; ++i) {
            std::swap(slots[i], slots[i + rng() % (live - i)]);
            batch[i] = active[slots[i]];
            sizes[i] = nextSize();
        }
        release.batch(n, [&] {
            for (auto b : batch) pool.free(b);
        });
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) batch[i] = pool.allocate(sizes[i]);
        });
        for (uint32 i = 0; i < n; ++i) {
            check(batch[i].offset != Allocation::NO_SPACE, "highOccMixed alloc");
            active[slots[i]] = batch[i];
        }
    }
    for (auto b : active) pool.free(b);
    check(pool.storageReport().totalFreeSpace == capacity, "highOccMixed free");
    alloc.report("high_occ_mixed", "allocate");
    release.report("high_occ_mixed", "free");
}

// Fragmented pool near capacity where requests fail with NO_SPACE.
static void oomReject()
{
    constexpr uint32 n = 1024, holeSize = 256, guardSize = 16;
    constexpr uint32 capacity = n * (holeSize + guardSize);
    Allocator pool(capacity, 2 * n + 4);
    Blocks holes(n), guards(n);
    for (uint32 i = 0; i < n; ++i) {
        holes[i] = pool.allocate(holeSize);
        guards[i] = pool.allocate(guardSize);
        check(holes[i].offset != Allocation::NO_SPACE && guards[i].offset != Allocation::NO_SPACE, "oomReject init");
    }
    for (auto h : holes) pool.free(h);
    check(pool.storageReport().largestFreeRegion == holeSize, "oomReject report");

    constexpr uint32 ops = 131072;
    uint32 bad = 0;
    Timing fail;
    fail.batch(ops, [&] {
        for (uint32 i = 0; i < ops; ++i) {
            // Alternate between just above holeSize and very large requests.
            uint32 req = (i & 1) ? (holeSize + 64u) : (1u << 24);
            Allocation b = pool.allocate(req);
            bad |= (b.offset != Allocation::NO_SPACE);
        }
    });
    check(bad == 0, "oomReject fail");
    fail.report("oom_reject", "allocate_fail");
}

// Place a live 1-byte guard between every pair of holes. The distinct case
// puts every size in [131072,147456) in a single bin, exactly once.
// No wider bin can fit this many distinct blocks in a 32-bit pool.
static void fragmented(bool distinct, bool exhausted = false)
{
#ifdef USE_16_BIT_NODE_INDICES
    const uint32 n = distinct ? 16384 : 16384;
#else
    const uint32 n = distinct ? 16384 : 32768;
#endif
    const uint32 base = distinct ? 131072 : 64;
    const char* name = exhausted ? "distinct_full" : distinct ? "distinct" : "equal";
    std::mt19937 rng(424242);
    Blocks holes(n), guards(n), refill(n);
    std::vector<uint32> sizes(n);
    uint32 capacity = 0;
    for (uint32 i = 0; i < n; ++i) {
        sizes[i] = base + (distinct ? i : 0);
        capacity += sizes[i] + 1;
    }
    // End with a bin boundary so all versions can use the final block,
    // leaving only the one-byte guard and no unfragmented tail.
    std::swap(sizes.front(), sizes.back());
    std::shuffle(sizes.begin(), sizes.end() - 1, rng);
    Allocator pool(capacity, exhausted ? 2 * n : 3 * n + 4);
    Timing alloc, release, merge;
    for (uint32 round = 0; round < 131072 / n; ++round) {
        pool.reset();
        uint32 offset = 0;
        for (uint32 i = 0; i < n; ++i) {
            holes[i] = pool.allocate(sizes[i]);
            guards[i] = pool.allocate(1);
            check(holes[i].offset == offset && guards[i].offset == offset + sizes[i]);
            offset += sizes[i] + 1;
        }
        std::shuffle(holes.begin(), holes.end(), rng);
        check(pool.storageReport().totalFreeSpace == 0);
        release.batch(n, [&] {
            for (auto b : holes) pool.free(b);
        });
        check(pool.storageReport().totalFreeSpace == capacity - n);
        check(pool.storageReport().largestFreeRegion == base);
        if (exhausted) {
            // All slots are occupied. Request each exact size once in a
            // different order from the physical layout and the free order.
            auto requests = sizes;
            std::shuffle(requests.begin(), requests.end(), rng);
            alloc.batch(n, [&] {
                for (uint32 i = 0; i < n; ++i) refill[i] = pool.allocate(requests[i]);
            });
            for (uint32 i = 0; i < n; ++i) check(pool.allocationSize(refill[i]) == requests[i]);
        } else {
            alloc.batch(n, [&] {
                for (auto& b : refill) b = pool.allocate(base);
            });
        }
        // Every original hole must have been consumed once.
        std::sort(refill.begin(), refill.end(), [](auto a, auto b) { return a.offset < b.offset; });
        for (uint32 i = 0; i < n; ++i) check(refill[i].offset == guards[i].offset - sizes[i]);
        for (auto b : refill) pool.free(b);
        // Alternating guards each join two free neighbors into one new region.
        merge.batch(n / 2, [&] {
            for (uint32 i = 0; i < n; i += 2) pool.free(guards[i]);
        });
        for (uint32 i = 1; i < n; i += 2) pool.free(guards[i]);
        check(pool.storageReport().totalFreeSpace == capacity);
    }
    alloc.report(name, "allocate");
    release.report(name, "free");
    merge.report(name, "merge_both");
}

// Duplicate sizes at slot exhaustion: 64 distinct sizes * 256 copies each = 16,384 holes.
static void duplicateFull()
{
    constexpr uint32 distinctCount = 64, copies = 256, n = distinctCount * copies;
    std::mt19937 rng(551234);
    Blocks holes(n), guards(n), refill(n);
    std::vector<uint32> sizes(n);
    uint32 capacity = 0;
    for (uint32 i = 0; i < n; ++i) {
        sizes[i] = 131072u + (i % distinctCount) * 256u;
        capacity += sizes[i] + 1;
    }
    // End with a bin boundary so the final block needs no split.
    sizes.back() = 131072u;
    capacity = 0;
    for (uint32 i = 0; i < n; ++i) capacity += sizes[i] + 1;
    std::shuffle(sizes.begin(), sizes.end() - 1, rng);
    Allocator pool(capacity, 2 * n);
    Timing alloc, release, merge;
    for (uint32 round = 0; round < 131072 / n; ++round) {
        pool.reset();
        uint32 offset = 0;
        for (uint32 i = 0; i < n; ++i) {
            holes[i] = pool.allocate(sizes[i]);
            guards[i] = pool.allocate(1);
            check(holes[i].offset == offset && guards[i].offset == offset + sizes[i], "dupFull init");
            offset += sizes[i] + 1;
        }
        std::shuffle(holes.begin(), holes.end(), rng);
        release.batch(n, [&] {
            for (auto b : holes) pool.free(b);
        });
        auto requests = sizes;
        std::shuffle(requests.begin(), requests.end(), rng);
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) refill[i] = pool.allocate(requests[i]);
        });
        for (uint32 i = 0; i < n; ++i) check(pool.allocationSize(refill[i]) == requests[i], "dupFull size");
        for (auto b : refill) pool.free(b);
        merge.batch(n / 2, [&] {
            for (uint32 i = 0; i < n; i += 2) pool.free(guards[i]);
        });
        for (uint32 i = 1; i < n; i += 2) pool.free(guards[i]);
        check(pool.storageReport().totalFreeSpace == capacity, "dupFull cleanup");
    }
    alloc.report("duplicate_full", "allocate");
    release.report("duplicate_full", "free");
    merge.report("duplicate_full", "merge_both");
}

// Strided sizes at slot exhaustion: 4,096 distinct sizes 4096 + i * 256.
static void stridedFull()
{
    constexpr uint32 n = 4096;
    std::mt19937 rng(774321);
    Blocks holes(n), guards(n), refill(n);
    std::vector<uint32> sizes(n);
    uint32 capacity = 0;
    for (uint32 i = 0; i < n; ++i) {
        sizes[i] = 4096u + i * 256u;
        capacity += sizes[i] + 1;
    }
    // End with a bin boundary so the final block needs no split.
    std::swap(sizes.front(), sizes.back());
    std::shuffle(sizes.begin(), sizes.end() - 1, rng);
    Allocator pool(capacity, 2 * n);
    Timing alloc, release, merge;
    for (uint32 round = 0; round < 131072 / n; ++round) {
        pool.reset();
        uint32 offset = 0;
        for (uint32 i = 0; i < n; ++i) {
            holes[i] = pool.allocate(sizes[i]);
            guards[i] = pool.allocate(1);
            check(holes[i].offset == offset && guards[i].offset == offset + sizes[i], "stridedFull init");
            offset += sizes[i] + 1;
        }
        std::shuffle(holes.begin(), holes.end(), rng);
        release.batch(n, [&] {
            for (auto b : holes) pool.free(b);
        });
        auto requests = sizes;
        std::shuffle(requests.begin(), requests.end(), rng);
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) refill[i] = pool.allocate(requests[i]);
        });
        for (uint32 i = 0; i < n; ++i) check(pool.allocationSize(refill[i]) == requests[i], "stridedFull size");
        std::sort(refill.begin(), refill.end(), [](auto a, auto b) { return a.offset < b.offset; });
        for (uint32 i = 0; i < n; ++i) check(refill[i].offset == guards[i].offset - sizes[i], "stridedFull off");
        for (auto b : refill) pool.free(b);
        merge.batch(n / 2, [&] {
            for (uint32 i = 0; i < n; i += 2) pool.free(guards[i]);
        });
        for (uint32 i = 1; i < n; i += 2) pool.free(guards[i]);
        check(pool.storageReport().totalFreeSpace == capacity, "stridedFull cleanup");
    }
    alloc.report("strided_full", "allocate");
    release.report("strided_full", "free");
    merge.report("strided_full", "merge_both");
}

// A 2B request always splits a 3B tail, then free removes the B remainder.
// In the deep case B+2^i is at depth i, forcing 24 dependent child loads
// for the insertion and again for the removal. All offsets fit in uint32.
static void path(bool deep, bool exact)
{
    constexpr uint32 B = 1u << 27, depth = 24, n = 64;
    const uint32 request = exact ? B : 2 * B;
    const uint32 tail = exact ? B : 3 * B;
    uint32 offset = 0;
    std::vector<uint32> sizes(depth);
    for (uint32 i = 0; i < depth; ++i) {
        sizes[i] = B + (deep ? (1u << i) : i + 1);
        offset += sizes[i] + 1;
    }
    std::vector<std::unique_ptr<Allocator>> pools;
    Blocks blocks(n);
    for (uint32 i = 0; i < n; ++i) {
        pools.emplace_back(std::make_unique<Allocator>(offset + tail, 2 * depth + (exact ? 1 : 4)));
        auto& pool = *pools.back();
        Blocks holes;
        for (auto size : sizes) {
            holes.push_back(pool.allocate(size));
            check(holes.back().offset != Allocation::NO_SPACE);
            check(pool.allocate(1).offset != Allocation::NO_SPACE);
        }
        Allocation last;
        if (exact) {
            last = pool.allocate(B);
            check(last.offset == offset);
        }
        for (auto b : holes) pool.free(b);
        if (exact) pool.free(last);
    }
    Timing alloc, release;
    for (int round = 0; round < 2048; ++round) {
        alloc.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) blocks[i] = pools[i]->allocate(request);
        });
        for (auto b : blocks) check(b.offset == offset);
        release.batch(n, [&] {
            for (uint32 i = 0; i < n; ++i) pools[i]->free(blocks[i]);
        });
    }
    const char* name = exact ? "exhausted" : deep ? "deep" : "shallow";
    alloc.report(name, "allocate");
    release.report(name, "free");

    // A single dependent stream avoids overlap across independent pools.
    auto& pool = *pools.front();
    Timing serial;
    constexpr uint32 pairs = 131072;
    uint32 mismatch = 0;
    serial.batch(pairs, [&] {
        for (uint32 i = 0; i < pairs; ++i) {
            Allocation b = pool.allocate(request);
            mismatch |= b.offset ^ offset;
            pool.free(b);
        }
    });
    check(mismatch == 0);
    serial.report(name, "serial_pair");
}

int main(int argc, char** argv)
{
    bool runExact = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "exact") == 0) runExact = true;
    }
#ifdef _WIN32
    if (argc >= 2 && std::strcmp(argv[1], "exact") != 0) {
        DWORD_PTR mask, systemMask;
        check(GetProcessAffinityMask(GetCurrentProcess(), &mask, &systemMask));
        check(mask == (DWORD_PTR(1) << std::atoi(argv[1])));
    }
#endif
    linear();
    linearFifo();
    linearRandom();
    mixed();
    realisticGpu();
    highOccMixed();
    oomReject();
    fragmented(false);
    fragmented(true);
    path(false, false);
    path(true, false);
    // The original checkout rejects all requests at the node limit.
    if (runExact) {
        path(true, true);
        fragmented(true, true);
        duplicateFull();
        stridedFull();
    }
}
