#if __has_include(<catch2/catch_all.hpp>)
#include <catch2/catch_all.hpp>
#include <catch2/catch_test_macros.hpp>
#define OA_USING_CATCH2 1
#else
#define OA_USING_CATCH2 0
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#endif

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <type_traits>
#include <vector>

#include "offsetAllocator.hpp"

namespace OffsetAllocator
{
    extern uint32 findLowestSetBitAfter(uint32 bitMask, uint32 startBitIndex);

    namespace SmallFloat
    {
        extern uint32 uintToFloatRoundUp(uint32 size);
        extern uint32 uintToFloatRoundDown(uint32 size);
        extern uint32 floatToUint(uint32 floatValue);
    }
}

#if !OA_USING_CATCH2
namespace OffsetAllocatorTestRunner
{
    struct RequireFailure : public std::exception
    {
        std::string message;
        explicit RequireFailure(std::string msg) : message(std::move(msg)) {}
        const char* what() const noexcept override { return message.c_str(); }
    };

    struct TestCase
    {
        const char* name;
        const char* tags;
        void (*fn)();
    };

    inline std::vector<TestCase>& registry()
    {
        static std::vector<TestCase> tests;
        return tests;
    }

    struct Registrar
    {
        Registrar(const char* name, const char* tags, void (*fn)())
        {
            registry().push_back({name, tags, fn});
        }
    };

    struct RunState
    {
        std::vector<std::pair<int, std::string>> currentStack;
        std::vector<bool> depthEntered;
        std::vector<bool> sawIncompleteChild;
        std::set<std::vector<std::pair<int, std::string>>> completed;
        std::size_t assertions = 0;
        std::size_t failures = 0;
        std::size_t sectionsRun = 0;
        std::vector<std::string> failureDetails;

        void beginPass()
        {
            currentStack.clear();
            depthEntered.clear();
            sawIncompleteChild.assign(1, false);
        }

        std::string currentPathString() const
        {
            std::string s;
            for (const auto& entry : currentStack)
            {
                if (!s.empty()) s += " / ";
                s += entry.second;
            }
            return s;
        }
    };

    inline RunState& state()
    {
        static RunState s;
        return s;
    }

    struct SectionGuard
    {
        bool entered = false;
        int uncaughtOnEntry = 0;

        SectionGuard(const char* name, int line)
        {
            RunState& st = state();
            std::size_t depth = st.currentStack.size();
            auto candidate = st.currentStack;
            candidate.emplace_back(line, name);

            if (st.completed.count(candidate) > 0)
            {
                return;
            }

            if (st.depthEntered.size() <= depth)
            {
                st.depthEntered.resize(depth + 1, false);
            }

            if (st.depthEntered[depth])
            {
                st.sawIncompleteChild.back() = true;
                return;
            }

            st.depthEntered[depth] = true;
            st.currentStack.push_back(candidate.back());
            st.sawIncompleteChild.push_back(false);
            st.sectionsRun++;
            uncaughtOnEntry = std::uncaught_exceptions();
            entered = true;
        }

        ~SectionGuard()
        {
            if (!entered) return;

            RunState& st = state();
            bool unwoundByException = std::uncaught_exceptions() > uncaughtOnEntry;
            bool incomplete = st.sawIncompleteChild.back();

            if (!incomplete || unwoundByException)
            {
                st.completed.insert(st.currentStack);
            }

            st.sawIncompleteChild.pop_back();
            st.currentStack.pop_back();

            if (incomplete || unwoundByException)
            {
                st.sawIncompleteChild.back() = true;
            }
        }

        SectionGuard(const SectionGuard&) = delete;
        SectionGuard& operator=(const SectionGuard&) = delete;

        explicit operator bool() const { return entered; }
    };

    inline void recordFailure(const char* testName, const char* file, int line, const char* expr)
    {
        RunState& st = state();
        st.failures++;
        std::ostringstream oss;
        oss << file << ":" << line << ": FAILED in \"" << testName << "\"";
        std::string path = st.currentPathString();
        if (!path.empty()) oss << " [" << path << "]";
        oss << ": REQUIRE(" << expr << ")";
        st.failureDetails.push_back(oss.str());
        throw RequireFailure(oss.str());
    }

    inline const char*& currentTestName()
    {
        static const char* name = "";
        return name;
    }

    inline int runAll()
    {
        std::size_t totalTests = registry().size();
        std::size_t passedTests = 0;
        std::size_t failedTests = 0;
        std::size_t totalAssertions = 0;
        std::size_t totalSections = 0;
        std::size_t totalFailures = 0;

        for (const TestCase& tc : registry())
        {
            currentTestName() = tc.name;
            RunState& st = state();
            st.completed.clear();
            st.assertions = 0;
            st.failures = 0;
            st.sectionsRun = 0;
            st.failureDetails.clear();

            const int maxPasses = 4096;
            int passes = 0;
            do
            {
                st.beginPass();
                try
                {
                    tc.fn();
                }
                catch (const RequireFailure&)
                {
                    // Recorded already; continue to remaining sections.
                }
                catch (const std::exception& e)
                {
                    st.failures++;
                    std::ostringstream oss;
                    oss << "EXCEPTION in \"" << tc.name << "\"";
                    std::string path = st.currentPathString();
                    if (!path.empty()) oss << " [" << path << "]";
                    oss << ": " << e.what();
                    st.failureDetails.push_back(oss.str());
                }
                catch (...)
                {
                    st.failures++;
                    st.failureDetails.push_back(std::string("UNKNOWN EXCEPTION in \"") + tc.name + "\"");
                }
                passes++;
            } while (st.sawIncompleteChild.front() && passes < maxPasses);

            if (passes >= maxPasses && st.sawIncompleteChild.front())
            {
                st.failures++;
                st.failureDetails.push_back(std::string("Exceeded max section passes in \"") + tc.name + "\"");
            }

            totalAssertions += st.assertions;
            totalSections += st.sectionsRun;
            totalFailures += st.failures;

            if (st.failures == 0)
            {
                passedTests++;
            }
            else
            {
                failedTests++;
                for (const std::string& msg : st.failureDetails)
                {
                    std::fprintf(stderr, "%s\n", msg.c_str());
                }
            }
        }

        std::printf("Test cases: %zu passed, %zu failed, %zu total | Sections: %zu | Assertions: %zu | Failures: %zu\n",
                    passedTests, failedTests, totalTests, totalSections, totalAssertions, totalFailures);
        return failedTests == 0 ? 0 : 1;
    }
}

#define OA_CONCAT_IMPL(a, b) a##b
#define OA_CONCAT(a, b) OA_CONCAT_IMPL(a, b)

#define TEST_CASE(name, tags) \
    static void OA_CONCAT(_oa_test_fn_, __LINE__)(); \
    static OffsetAllocatorTestRunner::Registrar OA_CONCAT(_oa_test_reg_, __LINE__)(name, tags, &OA_CONCAT(_oa_test_fn_, __LINE__)); \
    static void OA_CONCAT(_oa_test_fn_, __LINE__)()

#define SECTION(name) \
    if (OffsetAllocatorTestRunner::SectionGuard OA_CONCAT(_oa_sec_, __LINE__){name, __LINE__})

#define REQUIRE(expr) \
    do { \
        OffsetAllocatorTestRunner::state().assertions++; \
        if (!(expr)) { \
            OffsetAllocatorTestRunner::recordFailure(OffsetAllocatorTestRunner::currentTestName(), __FILE__, __LINE__, #expr); \
        } \
    } while (0)

int main()
{
    return OffsetAllocatorTestRunner::runAll();
}
#endif

namespace offsetAllocatorTests
{
    using OffsetAllocator::uint32;
    using OffsetAllocator::NodeIndex;
    using OffsetAllocator::Allocation;
    using OffsetAllocator::Allocator;
    using OffsetAllocator::StorageReport;
    using OffsetAllocator::StorageReportFull;

    TEST_CASE("bit search includes the start bit and stops at the mask width", "[offsetAllocator]")
    {
        using OffsetAllocator::findLowestSetBitAfter;
        REQUIRE(findLowestSetBitAfter(0x80000001u, 0) == 0);
        REQUIRE(findLowestSetBitAfter(0x80000001u, 1) == 31);
        REQUIRE(findLowestSetBitAfter(0x80000001u, 31) == 31);
        REQUIRE(findLowestSetBitAfter(0x7fffffffu, 31) == Allocation::NO_SPACE);
        REQUIRE(findLowestSetBitAfter(0xffffffffu, 32) == Allocation::NO_SPACE);
        REQUIRE(findLowestSetBitAfter(0xffffffffu, 33) == Allocation::NO_SPACE);
    }

    TEST_CASE("numbers", "[SmallFloat]")
    {
        SECTION("uintToFloat")
        {
            // Denorms, exp=1 and exp=2 + mantissa = 0 are all precise.
            // NOTE: Assuming 8 value (3 bit) mantissa.
            // If this test fails, please change this assumption!
            uint32 preciseNumberCount = 17;
            for (uint32 i = 0; i < preciseNumberCount; i++)
            {
                uint32 roundUp = OffsetAllocator::SmallFloat::uintToFloatRoundUp(i);
                uint32 roundDown = OffsetAllocator::SmallFloat::uintToFloatRoundDown(i);
                REQUIRE(i == roundUp);
                REQUIRE(i == roundDown);
            }

            // Test some random picked numbers
            struct NumberFloatUpDown
            {
                uint32 number;
                uint32 up;
                uint32 down;
            };

            NumberFloatUpDown testData[] = {
                {.number = 17, .up = 17, .down = 16},
                {.number = 118, .up = 39, .down = 38},
                {.number = 1024, .up = 64, .down = 64},
                {.number = 65536, .up = 112, .down = 112},
                {.number = 529445, .up = 137, .down = 136},
                {.number = 1048575, .up = 144, .down = 143},
            };

            for (uint32 i = 0; i < sizeof(testData) / sizeof(NumberFloatUpDown); i++)
            {
                NumberFloatUpDown v = testData[i];
                uint32 roundUp = OffsetAllocator::SmallFloat::uintToFloatRoundUp(v.number);
                uint32 roundDown = OffsetAllocator::SmallFloat::uintToFloatRoundDown(v.number);
                REQUIRE(roundUp == v.up);
                REQUIRE(roundDown == v.down);
            }
        }

        SECTION("floatToUint")
        {
            // Denorms, exp=1 and exp=2 + mantissa = 0 are all precise.
            // NOTE: Assuming 8 value (3 bit) mantissa.
            // If this test fails, please change this assumption!
            uint32 preciseNumberCount = 17;
            for (uint32 i = 0; i < preciseNumberCount; i++)
            {
                uint32 v = OffsetAllocator::SmallFloat::floatToUint(i);
                REQUIRE(i == v);
            }

            // Test that float->uint->float conversion is precise for all numbers
            // NOTE: Test values < 240. 240->4G = overflows 32 bit integer
            for (uint32 i = 0; i < 240; i++)
            {
                uint32 v = OffsetAllocator::SmallFloat::floatToUint(i);
                uint32 roundUp = OffsetAllocator::SmallFloat::uintToFloatRoundUp(v);
                uint32 roundDown = OffsetAllocator::SmallFloat::uintToFloatRoundDown(v);
                REQUIRE(i == roundUp);
                REQUIRE(i == roundDown);
            }
        }

        SECTION("exhaustive 0..65536 monotonicity and bounds")
        {
            uint32 prevDown = 0;
            uint32 prevUp = 0;
            for (uint32 x = 0; x <= 65536; x++)
            {
                uint32 rd = OffsetAllocator::SmallFloat::uintToFloatRoundDown(x);
                uint32 ru = OffsetAllocator::SmallFloat::uintToFloatRoundUp(x);

                REQUIRE(rd <= ru);
                REQUIRE(rd >= prevDown);
                REQUIRE(ru >= prevUp);
                REQUIRE(OffsetAllocator::SmallFloat::floatToUint(rd) <= x);
                REQUIRE(OffsetAllocator::SmallFloat::floatToUint(ru) >= x);

                prevDown = rd;
                prevUp = ru;
            }
        }

        SECTION("all bin boundaries 0..239 and neighbors")
        {
            uint32 prevVal = 0;
            for (uint32 i = 0; i < 240; i++)
            {
                uint32 v = OffsetAllocator::SmallFloat::floatToUint(i);
                if (i > 0)
                {
                    REQUIRE(v > prevVal);
                    // Neighbor v - 1
                    uint32 rdPrev = OffsetAllocator::SmallFloat::uintToFloatRoundDown(v - 1);
                    uint32 ruPrev = OffsetAllocator::SmallFloat::uintToFloatRoundUp(v - 1);
                    if (prevVal == v - 1)
                    {
                        REQUIRE(rdPrev == i - 1);
                        REQUIRE(ruPrev == i - 1);
                    }
                    else
                    {
                        REQUIRE(rdPrev == i - 1);
                        REQUIRE(ruPrev == i);
                    }
                }

                // Exact value v
                REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundDown(v) == i);
                REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundUp(v) == i);

                // Neighbor v + 1
                uint32 nextBinFloor = (i < 239) ? OffsetAllocator::SmallFloat::floatToUint(i + 1) : 0xffffffffu;
                uint32 rdNext = OffsetAllocator::SmallFloat::uintToFloatRoundDown(v + 1);
                uint32 ruNext = OffsetAllocator::SmallFloat::uintToFloatRoundUp(v + 1);
                if (i < 239 && nextBinFloor == v + 1)
                {
                    REQUIRE(rdNext == i + 1);
                    REQUIRE(ruNext == i + 1);
                }
                else
                {
                    REQUIRE(rdNext == i);
                    REQUIRE(ruNext == i + 1);
                }

                prevVal = v;
            }
        }

        SECTION("large values and floatToUint saturation")
        {
            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundUp(0xf0000000u) == 239);
            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundDown(0xf0000000u) == 239);

            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundUp(0xf0000001u) == 240);
            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundDown(0xf0000001u) == 239);

            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundUp(0xfffffffeu) == 240);
            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundDown(0xfffffffeu) == 239);

            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundUp(0xffffffffu) == 240);
            REQUIRE(OffsetAllocator::SmallFloat::uintToFloatRoundDown(0xffffffffu) == 239);

            uint32 prevSize = 0;
            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                uint32 s = OffsetAllocator::SmallFloat::floatToUint(i);
                if (i > 0)
                {
                    REQUIRE(s >= prevSize);
                }
                if (i >= 240)
                {
                    REQUIRE(s == 0xffffffffu);
                }
                prevSize = s;
            }

            // Out-of-range float value must saturate safely without shift overflow / crash
            REQUIRE(OffsetAllocator::SmallFloat::floatToUint(264) == 0xffffffffu);
        }
    }

    TEST_CASE("basic", "[offsetAllocator]")
    {
        Allocator allocator(1024 * 1024 * 256);
        Allocation a = allocator.allocate(1337);
        uint32 offset = a.offset;
        REQUIRE(offset == 0);
        allocator.free(a);
    }

    TEST_CASE("allocate", "[offsetAllocator]")
    {
        Allocator allocator(1024 * 1024 * 256);

        SECTION("simple")
        {
            // Free merges neighbor empty nodes. Next allocation should also have offset = 0
            Allocation a = allocator.allocate(0);
            REQUIRE(a.offset == 0);

            Allocation b = allocator.allocate(1);
            REQUIRE(b.offset == 0);

            Allocation c = allocator.allocate(123);
            REQUIRE(c.offset == 1);

            Allocation d = allocator.allocate(1234);
            REQUIRE(d.offset == 124);

            allocator.free(a);
            allocator.free(b);
            allocator.free(c);
            allocator.free(d);

            // End: Validate that allocator has no fragmentation left. Should be 100% clean.
            Allocation validateAll = allocator.allocate(1024 * 1024 * 256);
            REQUIRE(validateAll.offset == 0);
            allocator.free(validateAll);
        }

        SECTION("merge trivial")
        {
            // Free merges neighbor empty nodes. Next allocation should also have offset = 0
            Allocation a = allocator.allocate(1337);
            REQUIRE(a.offset == 0);
            allocator.free(a);

            Allocation b = allocator.allocate(1337);
            REQUIRE(b.offset == 0);
            allocator.free(b);

            // End: Validate that allocator has no fragmentation left. Should be 100% clean.
            Allocation validateAll = allocator.allocate(1024 * 1024 * 256);
            REQUIRE(validateAll.offset == 0);
            allocator.free(validateAll);
        }

        SECTION("reuse trivial")
        {
            // Allocator should reuse node freed by A since the allocation C fits in the same bin (using pow2 size to be sure)
            Allocation a = allocator.allocate(1024);
            REQUIRE(a.offset == 0);

            Allocation b = allocator.allocate(3456);
            REQUIRE(b.offset == 1024);

            allocator.free(a);

            Allocation c = allocator.allocate(1024);
            REQUIRE(c.offset == 0);

            allocator.free(c);
            allocator.free(b);

            // End: Validate that allocator has no fragmentation left. Should be 100% clean.
            Allocation validateAll = allocator.allocate(1024 * 1024 * 256);
            REQUIRE(validateAll.offset == 0);
            allocator.free(validateAll);
        }

        SECTION("reuse complex")
        {
            // Allocator should not reuse node freed by A since the allocation C doesn't fits in the same bin
            // However node D and E fit there and should reuse node from A
            Allocation a = allocator.allocate(1024);
            REQUIRE(a.offset == 0);

            Allocation b = allocator.allocate(3456);
            REQUIRE(b.offset == 1024);

            allocator.free(a);

            Allocation c = allocator.allocate(2345);
            REQUIRE(c.offset == 1024 + 3456);

            Allocation d = allocator.allocate(456);
            REQUIRE(d.offset == 0);

            Allocation e = allocator.allocate(512);
            REQUIRE(e.offset == 456);

            StorageReport report = allocator.storageReport();
            REQUIRE(report.totalFreeSpace == 1024 * 1024 * 256 - 3456 - 2345 - 456 - 512);
            REQUIRE(report.largestFreeRegion != report.totalFreeSpace);

            allocator.free(c);
            allocator.free(d);
            allocator.free(b);
            allocator.free(e);

            // End: Validate that allocator has no fragmentation left. Should be 100% clean.
            Allocation validateAll = allocator.allocate(1024 * 1024 * 256);
            REQUIRE(validateAll.offset == 0);
            allocator.free(validateAll);
        }

        SECTION("zero fragmentation")
        {
            // Allocate 256x 1MB. Should fit. Then free four random slots and reallocate four slots.
            // Plus free four contiguous slots an allocate 4x larger slot. All must be zero fragmentation!
            Allocation allocations[256];
            for (uint32 i = 0; i < 256; i++)
            {
                allocations[i] = allocator.allocate(1024 * 1024);
                REQUIRE(allocations[i].offset == i * 1024 * 1024);
            }

            StorageReport report = allocator.storageReport();
            REQUIRE(report.totalFreeSpace == 0);
            REQUIRE(report.largestFreeRegion == 0);

            // Free four random slots
            allocator.free(allocations[243]);
            allocator.free(allocations[5]);
            allocator.free(allocations[123]);
            allocator.free(allocations[95]);

            // Free four contiguous slot (allocator must merge)
            allocator.free(allocations[151]);
            allocator.free(allocations[152]);
            allocator.free(allocations[153]);
            allocator.free(allocations[154]);

            allocations[243] = allocator.allocate(1024 * 1024);
            allocations[5] = allocator.allocate(1024 * 1024);
            allocations[123] = allocator.allocate(1024 * 1024);
            allocations[95] = allocator.allocate(1024 * 1024);
            allocations[151] = allocator.allocate(1024 * 1024 * 4); // 4x larger
            REQUIRE(allocations[243].offset != Allocation::NO_SPACE);
            REQUIRE(allocations[5].offset != Allocation::NO_SPACE);
            REQUIRE(allocations[123].offset != Allocation::NO_SPACE);
            REQUIRE(allocations[95].offset != Allocation::NO_SPACE);
            REQUIRE(allocations[151].offset != Allocation::NO_SPACE);

            for (uint32 i = 0; i < 256; i++)
            {
                if (i < 152 || i > 154)
                    allocator.free(allocations[i]);
            }

            StorageReport report2 = allocator.storageReport();
            REQUIRE(report2.totalFreeSpace == 1024 * 1024 * 256);
            REQUIRE(report2.largestFreeRegion == 1024 * 1024 * 256);

            // End: Validate that allocator has no fragmentation left. Should be 100% clean.
            Allocation validateAll = allocator.allocate(1024 * 1024 * 256);
            REQUIRE(validateAll.offset == 0);
            allocator.free(validateAll);
        }
    }

    TEST_CASE("storageReportFull and large allocations", "[offsetAllocator]")
    {
        Allocator allocator(0xffffffffu);

        // Exercises findLowestSetBitAfter(..., 31) path and oversized requests
        Allocation tooBig1 = allocator.allocate(0xf0000001u);
        REQUIRE(tooBig1.offset == Allocation::NO_SPACE);

        Allocation tooBig2 = allocator.allocate(0xffffffffu);
        REQUIRE(tooBig2.offset == Allocation::NO_SPACE);

        Allocation big = allocator.allocate(0xf0000000u);
        REQUIRE(big.offset == 0);
        REQUIRE(allocator.allocationSize(big) == 0xf0000000u);

        StorageReportFull full = allocator.storageReportFull();
        uint32 totalCount = 0;
        uint32 prevSize = 0;
        for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
        {
            if (i > 0)
            {
                REQUIRE(full.freeRegions[i].size >= prevSize);
            }
            if (i >= 240)
            {
                REQUIRE(full.freeRegions[i].size == 0xffffffffu);
                REQUIRE(full.freeRegions[i].count == 0);
            }
            prevSize = full.freeRegions[i].size;
            totalCount += full.freeRegions[i].count;
        }
        REQUIRE(totalCount == 1);

        allocator.free(big);

        StorageReportFull fullAfter = allocator.storageReportFull();
        uint32 totalCountAfter = 0;
        for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
        {
            totalCountAfter += fullAfter.freeRegions[i].count;
        }
        REQUIRE(totalCountAfter == 1);
        REQUIRE(fullAfter.freeRegions[239].size == 0xf0000000u);
        REQUIRE(fullAfter.freeRegions[239].count == 1);
    }

    TEST_CASE("allocations reach the last usable offset without wrapping", "[offsetAllocator]")
    {
        constexpr uint32 capacity = std::numeric_limits<uint32>::max();
        Allocator allocator(capacity, 32);
        std::vector<Allocation> blocks;
        uint32 offset = 0;
        // Descending powers of two fill UINT32_MAX using exactly representable sizes.
        for (uint32 size = 1u << 31; size != 0; size >>= 1)
        {
            Allocation block = allocator.allocate(size);
            REQUIRE(block.offset == offset);
            REQUIRE(allocator.allocationSize(block) == size);
            blocks.push_back(block);
            offset += size;
        }
        REQUIRE(blocks.back().offset == capacity - 1);
        REQUIRE(allocator.allocate(1).offset == Allocation::NO_SPACE);

        for (Allocation block : blocks)
            allocator.free(block);
        REQUIRE(allocator.storageReport().totalFreeSpace == capacity);
        REQUIRE(allocator.storageReport().largestFreeRegion == 0xf0000000u);
    }

    TEST_CASE("reset rebuilds a fragmented pool with all node slots occupied", "[offsetAllocator][reset]")
    {
        Allocator allocator(128, 4);
        Allocation first = allocator.allocate(32);
        Allocation middle = allocator.allocate(32);
        Allocation last = allocator.allocate(32);
        REQUIRE(first.offset == 0);
        REQUIRE(middle.offset == 32);
        REQUIRE(last.offset == 64);
        allocator.free(middle);
        const uint32 bin32 = OffsetAllocator::SmallFloat::uintToFloatRoundDown(32);
        REQUIRE(allocator.storageReportFull().freeRegions[bin32].count == 2);

        allocator.reset();
        REQUIRE(allocator.allocationSize(first) == 0);
        REQUIRE(allocator.allocationSize(last) == 0);
        REQUIRE(allocator.storageReport().totalFreeSpace == 128);
        REQUIRE(allocator.storageReport().largestFreeRegion == 128);
        REQUIRE(allocator.storageReportFull().freeRegions[bin32].count == 0);

        for (uint32 i = 0; i < 4; ++i)
            REQUIRE(allocator.allocate(32).offset == i * 32);
    }

    static void requireNoSpace(Allocation allocation)
    {
        REQUIRE(allocation.offset == Allocation::NO_SPACE);
        REQUIRE(allocation.metadata == Allocation::NO_METADATA);
    }

    TEST_CASE("exact fits in a shared bin do not depend on free order", "[offsetAllocator]")
    {
        for (bool largerFirst : {false, true})
        {
            Allocator allocator(34, 3);
            Allocation large = allocator.allocate(17);
            Allocation guard = allocator.allocate(1);
            Allocation small = allocator.allocate(16);
            REQUIRE(large.offset == 0);
            REQUIRE(guard.offset == 17);
            REQUIRE(small.offset == 18);

            allocator.free(largerFirst ? large : small);
            allocator.free(largerFirst ? small : large);
            requireNoSpace(allocator.allocate(15));
            Allocation a = allocator.allocate(16);
            REQUIRE(a.offset == small.offset);
            Allocation b = allocator.allocate(17);
            REQUIRE(b.offset == large.offset);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            allocator.free(a);
            allocator.free(b);
            allocator.free(guard);
            REQUIRE(allocator.storageReport().totalFreeSpace == 34);
            REQUIRE(allocator.allocate(32).offset == 0);
        }
    }

    TEST_CASE("removing shared-bin entries preserves other exact fits", "[offsetAllocator]")
    {
        // Two copies of each size, all in [1024, 1152). Guards prevent coalescing.
        constexpr uint32 distinct = 32;
        constexpr uint32 count = 2 * distinct;
        constexpr uint32 poolSize = 128 * 1024;
        Allocator allocator(poolSize, 2 * count + 1);
        Allocation blocks[count];
        Allocation guards[count];
        for (uint32 i = 0; i < count; ++i)
        {
            blocks[i] = allocator.allocate(1024 + 4 * (i % distinct));
            guards[i] = allocator.allocate(1);
            REQUIRE(blocks[i].offset != Allocation::NO_SPACE);
            REQUIRE(guards[i].offset != Allocation::NO_SPACE);
        }
        for (Allocation block : blocks)
            allocator.free(block);

        const uint32 bin = OffsetAllocator::SmallFloat::uintToFloatRoundDown(1024);
        requireNoSpace(allocator.allocate(1025));
        Allocation replacements[count];
        for (uint32 i = 0; i < count; ++i)
        {
            // Remove both copies together to exercise equal-size list updates.
            uint32 index = ((i / 2) * 13) % distinct;
            uint32 size = 1024 + 4 * index;
            Allocation block = allocator.allocate(size);
            REQUIRE(allocator.allocationSize(block) == size);
            REQUIRE((block.offset == blocks[index].offset || block.offset == blocks[index + distinct].offset));
            REQUIRE(allocator.storageReportFull().freeRegions[bin].count == count - i - 1);
            if (i % 2 != 0) REQUIRE(block.offset != replacements[i - 1].offset);
            replacements[i] = block;
        }
        for (uint32 i = 0; i < count; ++i)
        {
            allocator.free(replacements[i]);
            allocator.free(guards[i]);
        }
        REQUIRE(allocator.allocate(poolSize).offset == 0);
    }

    TEST_CASE("existing holes survive repeated transitions to exact fits", "[offsetAllocator]")
    {
        Allocator pool(2048, 17);
        Allocation small = pool.allocate(17);
        Allocation guard = pool.allocate(1);
        REQUIRE(small.offset == 0);
        REQUIRE(guard.offset == 17);
        pool.free(small);

        // This hole predates the index. Splits must cover it by the time the
        // final spare is used, even after coalescing recycles the node IDs.
        for (int pass = 0; pass < 8; ++pass)
        {
            Allocation blocks[14];
            for (auto& block : blocks)
            {
                block = pool.allocate(64);
                REQUIRE(block.offset != Allocation::NO_SPACE);
            }
            requireNoSpace(pool.allocate(16));
            requireNoSpace(pool.allocate(0xffffffffu));
            small = pool.allocate(17);
            REQUIRE(small.offset == 0);
            pool.free(small);
            for (int i = 0; i < 14; i += 2) pool.free(blocks[i]);
            for (int i = 1; i < 14; i += 2) pool.free(blocks[i]);
            REQUIRE(pool.storageReport().totalFreeSpace == 2047);
        }
        pool.free(guard);
        REQUIRE(pool.allocate(2048).offset == 0);
    }

    TEST_CASE("equal-size groups stay intact across a two-sided merge and two splits", "[offsetAllocator]")
    {
        Allocator pool(8192, 17);
        Allocation blocks[16];
        for (uint32 i = 0; i < 16; ++i)
        {
            blocks[i] = pool.allocate(i % 2 ? 1 : 257);
            REQUIRE(blocks[i].offset != Allocation::NO_SPACE);
        }
        // Node 14 lies inside the equal-size group when freeing guard 5
        // retires slots 13..16. Nodes 4 and 6 merge into a 515-byte hole.
        for (int i : {2, 14, 0, 4, 6}) pool.free(blocks[i]);
        pool.free(blocks[5]);
        REQUIRE(pool.allocate(300).offset == blocks[4].offset);
        REQUIRE(pool.allocate(128).offset == blocks[4].offset + 300);
        requireNoSpace(pool.allocate(256));

        std::vector<uint32> offsets;
        for (int i = 0; i < 3; ++i) offsets.push_back(pool.allocate(257).offset);
        std::sort(offsets.begin(), offsets.end());
        REQUIRE(offsets[0] == blocks[0].offset);
        REQUIRE(offsets[1] == blocks[2].offset);
        REQUIRE(offsets[2] == blocks[14].offset);
        requireNoSpace(pool.allocate(257));
    }

    TEST_CASE("exact-size pages separate prefix boundaries and recycle after moves", "[offsetAllocator]")
    {
        // With 39 slots the direct directory ends just before 39 * 256.
        constexpr uint32 sizes[] = {0, 1, 2, 3, 4, 255, 256, 257, 39 * 256 - 1, 39 * 256, 16383, 16384, 16385,
                                    65535, 65536, 65537, 1048575, 1048576, 1048577};
        constexpr uint32 count = sizeof(sizes) / sizeof(sizes[0]);
        Allocator pool(1u << 24, 2 * count + 1);
        Allocation holes[count];
        for (uint32 i = 0; i < count; ++i)
        {
            holes[i] = pool.allocate(sizes[i]);
            REQUIRE(holes[i].offset != Allocation::NO_SPACE);
            REQUIRE(pool.allocate(1).offset != Allocation::NO_SPACE);
        }
        for (auto hole : holes) pool.free(hole);
        Allocator moved(std::move(pool));
        for (uint32 pass = 0; pass < 8; ++pass)
        {
            requireNoSpace(moved.allocate(512));
            requireNoSpace(moved.allocate(16392));
            requireNoSpace(moved.allocate(65538));
            requireNoSpace(moved.allocate(65536 + 256));
            requireNoSpace(moved.allocate(1048576 + 16384));
            for (uint32 i = 0; i < count; ++i)
            {
                uint32 j = (i * 7 + pass) % count;
                Allocation block = moved.allocate(sizes[j]);
                REQUIRE(block.offset == holes[j].offset);
                holes[j] = block;
            }
            for (auto hole : holes) moved.free(hole);
        }
        moved.reset();
        REQUIRE(moved.allocate(1u << 24).offset == 0);
    }

    TEST_CASE("maxAllocs edge cases", "[offsetAllocator]")
    {
        SECTION("maxAllocs == 0")
        {
            Allocator allocator(128, 0);
            requireNoSpace(allocator.allocate(16));
            REQUIRE(allocator.allocate(0).offset == Allocation::NO_SPACE);

            StorageReport report = allocator.storageReport();
            REQUIRE(report.totalFreeSpace == 0);
            REQUIRE(report.largestFreeRegion == 0);

            StorageReportFull full = allocator.storageReportFull();
            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                REQUIRE(full.freeRegions[i].count == 0);
            }

            allocator.reset();

            StorageReport report2 = allocator.storageReport();
            REQUIRE(report2.totalFreeSpace == 0);
            REQUIRE(report2.largestFreeRegion == 0);

            StorageReportFull full2 = allocator.storageReportFull();
            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                REQUIRE(full2.freeRegions[i].count == 0);
            }

            REQUIRE(allocator.allocate(16).offset == Allocation::NO_SPACE);
        }

        SECTION("maxAllocs == 1")
        {
            Allocator allocator(128, 1);

            requireNoSpace(allocator.allocate(50));
            // A failed split leaves the entire region available for an exact fit.
            REQUIRE(allocator.storageReport().totalFreeSpace == 128);
            REQUIRE(allocator.storageReport().largestFreeRegion == 128);
            StorageReportFull fullBefore = allocator.storageReportFull();
            uint32 bin128 = OffsetAllocator::SmallFloat::uintToFloatRoundDown(128);
            REQUIRE(fullBefore.freeRegions[bin128].count == 1);

            Allocation exact = allocator.allocate(128);
            REQUIRE(exact.offset == 0);
            REQUIRE(allocator.allocationSize(exact) == 128);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            allocator.free(exact);
            REQUIRE(allocator.storageReport().totalFreeSpace == 128);
            REQUIRE(allocator.storageReport().largestFreeRegion == 128);
            REQUIRE(allocator.storageReportFull().freeRegions[bin128].count == 1);

            Allocation exact2 = allocator.allocate(128);
            REQUIRE(exact2.offset == 0);
            allocator.free(exact2);
        }

        SECTION("maxAllocs == 2")
        {
            Allocator allocator(128, 2);

            Allocation a = allocator.allocate(64);
            REQUIRE(a.offset == 0);
            Allocation b = allocator.allocate(64);
            REQUIRE(b.offset == 64);

            requireNoSpace(allocator.allocate(1));
            REQUIRE(allocator.allocate(0).offset == Allocation::NO_SPACE);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            allocator.free(a);
            allocator.free(b);
            REQUIRE(allocator.storageReport().totalFreeSpace == 128);

            Allocation full = allocator.allocate(128);
            REQUIRE(full.offset == 0);
            allocator.free(full);
        }

        SECTION("maxAllocs == 4")
        {
            Allocator allocator(128, 4);

            Allocation a[4];
            for (uint32 i = 0; i < 4; i++)
            {
                a[i] = allocator.allocate(32);
                REQUIRE(a[i].offset == i * 32);
                REQUIRE(allocator.allocationSize(a[i]) == 32);
            }

            REQUIRE(allocator.allocate(1).offset == Allocation::NO_SPACE);
            REQUIRE(allocator.allocate(0).offset == Allocation::NO_SPACE);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            for (uint32 i = 0; i < 4; i++)
            {
                allocator.free(a[i]);
            }
            REQUIRE(allocator.storageReport().totalFreeSpace == 128);

            for (uint32 i = 0; i < 4; i++)
            {
                a[i] = allocator.allocate(32);
                REQUIRE(a[i].offset != Allocation::NO_SPACE);
            }
            for (uint32 i = 0; i < 4; i++)
            {
                allocator.free(a[i]);
            }

            Allocation full = allocator.allocate(128);
            REQUIRE(full.offset == 0);
            allocator.free(full);
        }
    }

    TEST_CASE("NodeIndex capacity and sentinel", "[offsetAllocator][16bit]")
    {
        SECTION("default-constructed Allocation sentinel")
        {
            Allocator allocator(1024, 64);
            Allocation empty{};
            REQUIRE(Allocation::NO_METADATA == std::numeric_limits<NodeIndex>::max());
            requireNoSpace(empty);
            REQUIRE(allocator.allocationSize(empty) == 0);

#ifndef DEBUG
            allocator.free(empty);
            REQUIRE(allocator.storageReport().totalFreeSpace == 1024);
#endif
        }

#ifdef USE_16_BIT_NODE_INDICES
        SECTION("oversized capacity is clamped before reserving node indices")
        {
            Allocator allocator(65536, 65536);
            for (uint32 i = 0; i < 65534; ++i)
            {
                Allocation block = allocator.allocate(1);
                REQUIRE(block.offset == i);
                REQUIRE(block.metadata != Allocation::NO_METADATA);
            }
            // The last valid node describes two bytes and cannot be split.
            requireNoSpace(allocator.allocate(1));
            Allocation last = allocator.allocate(2);
            REQUIRE(last.offset == 65534);
            REQUIRE(last.metadata != Allocation::NO_METADATA);
            REQUIRE(allocator.allocationSize(last) == 2);
            allocator.free(last);
            REQUIRE(allocator.storageReport().totalFreeSpace == 2);
            REQUIRE(allocator.allocate(2).offset == 65534);
        }
#endif

        SECTION("all default node slots are usable without a sentinel collision")
        {
#ifdef USE_16_BIT_NODE_INDICES
            constexpr uint32 count = 65535;
#else
            constexpr uint32 count = 128 * 1024;
#endif
            constexpr uint32 chunkSize = 16;
            Allocator allocator(count * chunkSize);

            std::vector<Allocation> allocs(count);
            for (uint32 i = 0; i < count; i++)
            {
                allocs[i] = allocator.allocate(chunkSize);
                REQUIRE(allocs[i].offset == i * chunkSize);
                REQUIRE(allocator.allocationSize(allocs[i]) == chunkSize);
            }

            REQUIRE(allocator.allocate(chunkSize).offset == Allocation::NO_SPACE);
            REQUIRE(allocator.allocate(0).offset == Allocation::NO_SPACE);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            // Free odd slots without releasing a metadata slot.
            for (uint32 i = 1; i < count; i += 2)
            {
                allocator.free(allocs[i]);
            }
            REQUIRE(allocator.storageReport().totalFreeSpace == (count / 2) * chunkSize);
            REQUIRE(allocator.storageReport().largestFreeRegion == chunkSize);
            uint32 binChunk = OffsetAllocator::SmallFloat::uintToFloatRoundDown(chunkSize);
            REQUIRE(allocator.storageReportFull().freeRegions[binChunk].count == count / 2);

            for (uint32 i = 1; i < count; i += 2)
            {
                allocs[i] = allocator.allocate(chunkSize);
                REQUIRE(allocs[i].offset != Allocation::NO_SPACE);
                REQUIRE(allocator.allocationSize(allocs[i]) == chunkSize);
            }

            for (uint32 i = 0; i < count; i++)
            {
                allocator.free(allocs[i]);
            }

            StorageReport report = allocator.storageReport();
            REQUIRE(report.totalFreeSpace == count * chunkSize);
            uint32 expectedLargest = OffsetAllocator::SmallFloat::floatToUint(
                OffsetAllocator::SmallFloat::uintToFloatRoundDown(count * chunkSize));
            REQUIRE(report.largestFreeRegion == expectedLargest);

            Allocation large = allocator.allocate(expectedLargest);
            REQUIRE(large.offset == 0);
            allocator.free(large);
            REQUIRE(allocator.storageReport().totalFreeSpace == count * chunkSize);
        }
    }

    TEST_CASE("move semantics and moved-from safety", "[offsetAllocator][move]")
    {
        static_assert(std::is_nothrow_move_constructible_v<Allocator>,
                      "Allocator must be nothrow move constructible");
        static_assert(std::is_nothrow_move_assignable_v<Allocator>,
                      "Allocator must be nothrow move assignable");
        static_assert(!std::is_copy_constructible_v<Allocator>,
                      "Allocator must not be copy constructible");
        static_assert(!std::is_copy_assignable_v<Allocator>,
                      "Allocator must not be copy assignable");

        auto verifyMovedFromSafe = [](Allocator& movedFrom, Allocation oldAlloc)
        {
            StorageReport r = movedFrom.storageReport();
            REQUIRE(r.totalFreeSpace == 0);
            REQUIRE(r.largestFreeRegion == 0);

            StorageReportFull full = movedFrom.storageReportFull();
            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                REQUIRE(full.freeRegions[i].count == 0);
            }

            REQUIRE(movedFrom.allocate(16).offset == Allocation::NO_SPACE);
            REQUIRE(movedFrom.allocationSize(Allocation{}) == 0);
            REQUIRE(movedFrom.allocationSize(oldAlloc) == 0);

#ifndef DEBUG
            movedFrom.free(Allocation{});
#endif

            movedFrom.reset();
            StorageReport rAfterReset = movedFrom.storageReport();
            REQUIRE(rAfterReset.totalFreeSpace == 0);
            REQUIRE(rAfterReset.largestFreeRegion == 0);
            REQUIRE(movedFrom.allocate(16).offset == Allocation::NO_SPACE);
        };

        SECTION("move constructor")
        {
            Allocator src(1024, 64);
            Allocation a1 = src.allocate(100);
            Allocation a2 = src.allocate(200);
            REQUIRE(a1.offset == 0);
            REQUIRE(a2.offset == 100);

            Allocator dst(std::move(src));
            verifyMovedFromSafe(src, a1);

            REQUIRE(dst.allocationSize(a1) == 100);
            REQUIRE(dst.allocationSize(a2) == 200);
            REQUIRE(dst.storageReport().totalFreeSpace == 1024 - 300);

            dst.free(a1);
            dst.free(a2);
            REQUIRE(dst.storageReport().totalFreeSpace == 1024);

            Allocation full = dst.allocate(1024);
            REQUIRE(full.offset == 0);
            dst.free(full);
        }

        SECTION("move assignment into non-empty allocator")
        {
            Allocator dst(512, 32);
            Allocation d1 = dst.allocate(50);
            REQUIRE(d1.offset == 0);

            Allocator src(1024, 64);
            Allocation s1 = src.allocate(100);
            Allocation s2 = src.allocate(200);

            dst = std::move(src);
            verifyMovedFromSafe(src, s1);

            REQUIRE(dst.allocationSize(s1) == 100);
            REQUIRE(dst.allocationSize(s2) == 200);
            REQUIRE(dst.storageReport().totalFreeSpace == 1024 - 300);

            dst.free(s1);
            dst.free(s2);
            REQUIRE(dst.storageReport().totalFreeSpace == 1024);

            Allocation full = dst.allocate(1024);
            REQUIRE(full.offset == 0);
            dst.free(full);
        }

        SECTION("move assignment preserves exact fits when no spare node remains")
        {
            Allocator src(64, 2);
            Allocation first = src.allocate(32);
            REQUIRE(first.offset == 0);

            Allocator dst(8, 1);
            dst = std::move(src);
            requireNoSpace(dst.allocate(16));
            Allocation second = dst.allocate(32);
            REQUIRE(second.offset == 32);
            REQUIRE(dst.allocationSize(second) == 32);

            src = std::move(dst);
            src.free(first);
            src.free(second);
            REQUIRE(src.storageReport().totalFreeSpace == 64);
            src.reset();
            REQUIRE(src.allocate(64).offset == 0);
        }

        SECTION("self move assignment")
        {
            Allocator a(1024, 64);
            Allocation x = a.allocate(128);
            REQUIRE(x.offset == 0);

            Allocator* p = &a;
            a = std::move(*p);

            REQUIRE(a.allocationSize(x) == 128);
            REQUIRE(a.storageReport().totalFreeSpace == 1024 - 128);

            Allocation y = a.allocate(256);
            REQUIRE(y.offset == 128);

            a.free(x);
            a.free(y);
            REQUIRE(a.storageReport().totalFreeSpace == 1024);

            Allocation full = a.allocate(1024);
            REQUIRE(full.offset == 0);
            a.free(full);
        }
    }

    TEST_CASE("Allocator(0) and allocate(0) edge cases", "[offsetAllocator]")
    {
        SECTION("Allocator(0)")
        {
            Allocator allocator(0, 16);
            StorageReport r0 = allocator.storageReport();
            REQUIRE(r0.totalFreeSpace == 0);
            REQUIRE(r0.largestFreeRegion == 0);

            Allocation a = allocator.allocate(0);
            REQUIRE(a.offset == 0);
            REQUIRE(allocator.allocationSize(a) == 0);

            Allocation b = allocator.allocate(0);
            REQUIRE(b.offset == Allocation::NO_SPACE);

            allocator.free(a);

            Allocation c = allocator.allocate(0);
            REQUIRE(c.offset == 0);
            allocator.free(c);
        }

        SECTION("consecutive allocate(0) on normal allocator")
        {
            Allocator allocator(256, 32);

            auto checkOrder = [&](const int order[4])
            {
                Allocation z[4];
                for (int i = 0; i < 4; i++)
                {
                    z[i] = allocator.allocate(0);
                    REQUIRE(z[i].offset == 0);
                    REQUIRE(allocator.allocationSize(z[i]) == 0);
                }
                REQUIRE(allocator.storageReport().totalFreeSpace == 256);

                for (int i = 0; i < 4; i++)
                {
                    allocator.free(z[order[i]]);
                }

                StorageReport r = allocator.storageReport();
                REQUIRE(r.totalFreeSpace == 256);
                REQUIRE(r.largestFreeRegion == 256);

                Allocation full = allocator.allocate(256);
                REQUIRE(full.offset == 0);
                allocator.free(full);
            };

            const int fifo[4] = {0, 1, 2, 3};
            const int lifo[4] = {3, 2, 1, 0};
            const int mid[4] = {1, 2, 0, 3};
            checkOrder(fifo);
            checkOrder(lifo);
            checkOrder(mid);
        }

        SECTION("allocate(0) on full allocator returns NO_SPACE")
        {
            Allocator allocator(256, 16);
            Allocation full = allocator.allocate(256);
            REQUIRE(full.offset == 0);
            REQUIRE(allocator.storageReport().totalFreeSpace == 0);

            REQUIRE(allocator.allocate(0).offset == Allocation::NO_SPACE);

            allocator.free(full);
            REQUIRE(allocator.storageReport().totalFreeSpace == 256);
        }
    }

#ifndef DEBUG
    TEST_CASE("release-mode defensive safety", "[offsetAllocator][release]")
    {
        SECTION("free default-constructed Allocation")
        {
            Allocator allocator(256, 16);
            allocator.free(Allocation{});
            REQUIRE(allocator.storageReport().totalFreeSpace == 256);

            Allocation a = allocator.allocate(128);
            REQUIRE(a.offset == 0);
            allocator.free(a);
            REQUIRE(allocator.storageReport().totalFreeSpace == 256);
        }

        SECTION("double-free does not inflate free space or corrupt freelist")
        {
            Allocator allocator(256, 16);
            Allocation a = allocator.allocate(64);
            Allocation b = allocator.allocate(64);
            REQUIRE(a.offset == 0);
            REQUIRE(b.offset == 64);

            allocator.free(a);
            StorageReport afterFirst = allocator.storageReport();
            StorageReportFull fullAfterFirst = allocator.storageReportFull();
            REQUIRE(afterFirst.totalFreeSpace == 192);

            allocator.free(a);
            StorageReport afterSecond = allocator.storageReport();
            StorageReportFull fullAfterSecond = allocator.storageReportFull();
            REQUIRE(afterSecond.totalFreeSpace == afterFirst.totalFreeSpace);
            REQUIRE(afterSecond.largestFreeRegion == afterFirst.largestFreeRegion);
            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                REQUIRE(fullAfterSecond.freeRegions[i].count == fullAfterFirst.freeRegions[i].count);
            }

            allocator.free(b);
            REQUIRE(allocator.storageReport().totalFreeSpace == 256);
            Allocation full = allocator.allocate(256);
            REQUIRE(full.offset == 0);
            allocator.free(full);
        }

        SECTION("out-of-bounds metadata is rejected safely")
        {
            constexpr uint32 maxAllocs = 16;
            Allocator allocator(256, maxAllocs);

            Allocation oob1{};
            oob1.offset = 0;
            oob1.metadata = static_cast<NodeIndex>(maxAllocs);

            Allocation oob2{};
            oob2.offset = 0;
            oob2.metadata = static_cast<NodeIndex>(maxAllocs + 100);

            REQUIRE(allocator.allocationSize(oob1) == 0);
            REQUIRE(allocator.allocationSize(oob2) == 0);

            allocator.free(oob1);
            allocator.free(oob2);

            REQUIRE(allocator.storageReport().totalFreeSpace == 256);
            Allocation full = allocator.allocate(256);
            REQUIRE(full.offset == 0);
            allocator.free(full);
        }
    }
#endif

    TEST_CASE("allocationSize validation", "[offsetAllocator]")
    {
        Allocator allocator(2 * 1024 * 1024, 64);

        REQUIRE(allocator.allocationSize(Allocation{}) == 0);

        const uint32 sizes[] = {0, 1, 17, 1337, 1024 * 1024};
        for (uint32 s : sizes)
        {
            Allocation a = allocator.allocate(s);
            REQUIRE(a.offset != Allocation::NO_SPACE);
            REQUIRE(allocator.allocationSize(a) == s);
            allocator.free(a);
            REQUIRE(allocator.allocationSize(a) == 0);
        }

        Allocation x = allocator.allocate(123);
        Allocation y = allocator.allocate(456);
        REQUIRE(allocator.allocationSize(x) == 123);
        REQUIRE(allocator.allocationSize(y) == 456);
        allocator.free(x);
        REQUIRE(allocator.allocationSize(x) == 0);
        REQUIRE(allocator.allocationSize(y) == 456);
        allocator.free(y);
        REQUIRE(allocator.allocationSize(y) == 0);
    }

    TEST_CASE("coalescing and bin-list edge cases", "[offsetAllocator]")
    {
        SECTION("prev-only merge")
        {
            Allocator allocator(1024, 32);
            Allocation a = allocator.allocate(256);
            Allocation b = allocator.allocate(256);
            Allocation c = allocator.allocate(256);
            Allocation d = allocator.allocate(256);
            REQUIRE(d.offset == 768);

            allocator.free(a);
            allocator.free(b); // merges only with prev (a)
            REQUIRE(allocator.storageReport().totalFreeSpace == 512);
            REQUIRE(allocator.storageReport().largestFreeRegion == 512);

            Allocation ab = allocator.allocate(512);
            REQUIRE(ab.offset == 0);

            allocator.free(ab);
            allocator.free(c);
            allocator.free(d);
            REQUIRE(allocator.storageReport().totalFreeSpace == 1024);
        }

        SECTION("next-only merge")
        {
            Allocator allocator(1024, 32);
            Allocation a = allocator.allocate(256);
            Allocation b = allocator.allocate(256);
            Allocation c = allocator.allocate(256);
            Allocation d = allocator.allocate(256);
            REQUIRE(d.offset == 768);

            allocator.free(c);
            allocator.free(b); // merges only with next (c)
            REQUIRE(allocator.storageReport().totalFreeSpace == 512);
            REQUIRE(allocator.storageReport().largestFreeRegion == 512);

            Allocation bc = allocator.allocate(512);
            REQUIRE(bc.offset == 256);

            allocator.free(a);
            allocator.free(bc);
            allocator.free(d);
            REQUIRE(allocator.storageReport().totalFreeSpace == 1024);
        }

        SECTION("both prev and next merge in same bin (both insertion orders)")
        {
            for (int order = 0; order < 2; order++)
            {
                constexpr uint32 poolSize = 4096;
                Allocator allocator(poolSize, 64);

                Allocation g0 = allocator.allocate(16);
                Allocation p = allocator.allocate(1024);
                Allocation m = allocator.allocate(1024);
                Allocation n = allocator.allocate(1024);
                Allocation g1 = allocator.allocate(256);
                constexpr uint32 trailingFree = poolSize - 16 - 3072 - 256; // 752 (bin 704, separate from bin 1024)
                REQUIRE(allocator.storageReport().totalFreeSpace == trailingFree);

                if (order == 0)
                {
                    allocator.free(p);
                    allocator.free(n); // n at head, p immediately after in same bin
                }
                else
                {
                    allocator.free(n);
                    allocator.free(p); // p at head, n immediately after in same bin
                }

                uint32 bin1024 = OffsetAllocator::SmallFloat::uintToFloatRoundDown(1024);
                REQUIRE(allocator.storageReportFull().freeRegions[bin1024].count == 2);

                allocator.free(m); // merges with both p and n

                REQUIRE(allocator.storageReportFull().freeRegions[bin1024].count == 0);
                REQUIRE(allocator.storageReport().totalFreeSpace == 3072 + trailingFree);
                REQUIRE(allocator.storageReport().largestFreeRegion == 3072);

                Allocation merged = allocator.allocate(3072);
                REQUIRE(merged.offset == p.offset);

                allocator.free(g0);
                allocator.free(merged);
                allocator.free(g1);

                REQUIRE(allocator.storageReport().totalFreeSpace == poolSize);
                REQUIRE(allocator.storageReport().largestFreeRegion == poolSize);
            }
        }

        SECTION("head, middle, and tail removal from multi-node bin")
        {
            // Layout: [A][G0][W0] [B][G1][W1] [C][G2][W2] [D][G3][W3] [E][G4][W4] [trailingFree]
            // Walls keep each block[i]+guard[i] merge isolated from block[i+1].
            constexpr uint32 blockSize = 1024;
            constexpr uint32 guardSize = 256; // 1024 + 256 = 1280 leaves bin 1024 ([1024, 1152))
            constexpr uint32 wallSize = 16;
            constexpr uint32 stride = blockSize + guardSize + wallSize;
            constexpr uint32 poolSize = 8192;
            constexpr uint32 trailingFree = poolSize - 5 * stride; // 1712 (bin 1536, separate from bin 1024)
            Allocator allocator(poolSize, 64);

            Allocation blocks[5];
            Allocation guards[5];
            Allocation walls[5];
            for (int i = 0; i < 5; i++)
            {
                blocks[i] = allocator.allocate(blockSize);
                guards[i] = allocator.allocate(guardSize);
                walls[i] = allocator.allocate(wallSize);
                REQUIRE(blocks[i].offset == static_cast<uint32>(i) * stride);
            }
            REQUIRE(allocator.storageReport().totalFreeSpace == trailingFree);

            // Push all 5 into same bin: list order is E -> D -> C -> B -> A
            uint32 bin = OffsetAllocator::SmallFloat::uintToFloatRoundDown(blockSize);
            for (int i = 0; i < 5; i++)
            {
                allocator.free(blocks[i]);
            }
            REQUIRE(allocator.storageReportFull().freeRegions[bin].count == 5);

            // Remove head (E) by coalescing with G4
            allocator.free(guards[4]);
            REQUIRE(allocator.storageReportFull().freeRegions[bin].count == 4);
            REQUIRE(allocator.storageReport().totalFreeSpace == trailingFree + 5 * blockSize + guardSize);

            // Remove middle (C) by coalescing with G2
            allocator.free(guards[2]);
            REQUIRE(allocator.storageReportFull().freeRegions[bin].count == 3);
            REQUIRE(allocator.storageReport().totalFreeSpace == trailingFree + 5 * blockSize + 2 * guardSize);

            // Remove tail (A) by coalescing with G0
            allocator.free(guards[0]);
            REQUIRE(allocator.storageReportFull().freeRegions[bin].count == 2);
            REQUIRE(allocator.storageReport().totalFreeSpace == trailingFree + 5 * blockSize + 3 * guardSize);

            // Clean up remaining guards and walls
            allocator.free(guards[1]);
            allocator.free(guards[3]);
            for (int i = 0; i < 5; i++)
            {
                allocator.free(walls[i]);
            }

            StorageReport finalReport = allocator.storageReport();
            REQUIRE(finalReport.totalFreeSpace == poolSize);
            REQUIRE(finalReport.largestFreeRegion == poolSize);

            Allocation all = allocator.allocate(poolSize);
            REQUIRE(all.offset == 0);
            allocator.free(all);
        }
    }

    static void runFuzzScenario(uint32 poolSize, uint32 maxAllocs, uint32 ops, uint32 seed, bool heavyZeroSize)
    {
        Allocator allocator(poolSize, maxAllocs);
        std::mt19937 rng(seed);

        struct LiveAlloc
        {
            Allocation alloc;
            uint32 size;
        };

        std::vector<LiveAlloc> active;
        uint32 usedBytes = 0;

        auto verifyInvariants = [&]()
        {
            uint32 expectedFree = poolSize - usedBytes;
            StorageReport report = allocator.storageReport();
            StorageReportFull full = allocator.storageReportFull();
            uint64_t minSum = 0;
            uint64_t maxSum = 0;
            uint32 totalCount = 0;
            uint32 highestNonEmptyBin = OffsetAllocator::NUM_LEAF_BINS;

            for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
            {
                uint32 binFloor = OffsetAllocator::SmallFloat::floatToUint(i);
                REQUIRE(full.freeRegions[i].size == binFloor);

                if (i >= 240)
                {
                    REQUIRE(binFloor == 0xffffffffu);
                    REQUIRE(full.freeRegions[i].count == 0);
                    continue;
                }

                uint32 count = full.freeRegions[i].count;
                if (count > 0)
                {
                    uint32 binCeil = (i < 239)
                        ? (OffsetAllocator::SmallFloat::floatToUint(i + 1) - 1)
                        : 0xffffffffu;
                    minSum += static_cast<uint64_t>(count) * binFloor;
                    maxSum += static_cast<uint64_t>(count) * binCeil;
                    totalCount += count;
                    highestNonEmptyBin = i;
                }
            }

            REQUIRE(active.size() + totalCount <= maxAllocs);
            REQUIRE(report.totalFreeSpace == expectedFree);
            REQUIRE(totalCount <= active.size() + 1);
            REQUIRE(minSum <= expectedFree);
            REQUIRE(expectedFree <= maxSum);
            if (totalCount == 0)
            {
                REQUIRE(report.largestFreeRegion == 0);
            }
            else
            {
                REQUIRE(highestNonEmptyBin < 240);
                REQUIRE(report.largestFreeRegion == OffsetAllocator::SmallFloat::floatToUint(highestNonEmptyBin));
            }
            REQUIRE(report.largestFreeRegion <= report.totalFreeSpace);

            // Zero-sized allocations can share an offset, but still need distinct nodes.
            std::vector<bool> liveNodes(maxAllocs, false);
            std::vector<std::pair<uint32, uint32>> ranges;
            ranges.reserve(active.size());
            for (const LiveAlloc& item : active)
            {
                REQUIRE(item.alloc.metadata < maxAllocs);
                REQUIRE(!liveNodes[item.alloc.metadata]);
                liveNodes[item.alloc.metadata] = true;
                REQUIRE(allocator.allocationSize(item.alloc) == item.size);
                REQUIRE(item.alloc.offset <= poolSize);
                REQUIRE(item.size <= poolSize - item.alloc.offset);
                if (item.size > 0)
                {
                    ranges.emplace_back(item.alloc.offset, item.alloc.offset + item.size);
                }
            }
            std::sort(ranges.begin(), ranges.end());
            for (std::size_t i = 1; i < ranges.size(); i++)
            {
                REQUIRE(ranges[i - 1].second <= ranges[i].first);
            }
        };

        for (uint32 step = 0; step < ops; step++)
        {
            uint32 roll = rng() % 100;
            bool doAlloc = active.empty() || (roll < 55);

            if (doAlloc)
            {
                uint32 size = 0;
                uint32 sizeRoll = rng() % 100;
                if (heavyZeroSize && sizeRoll < 40)
                {
                    size = 0;
                }
                else if (sizeRoll < 10)
                {
                    size = 0;
                }
                else if (sizeRoll < 50)
                {
                    size = 1 + (rng() % std::max<uint32>(1, std::min<uint32>(64, poolSize)));
                }
                else if (sizeRoll < 85)
                {
                    size = 1 + (rng() % std::max<uint32>(1, poolSize / 8 + 1));
                }
                else
                {
                    size = 1 + (rng() % std::max<uint32>(1, poolSize));
                }

                Allocation a = allocator.allocate(size);
                if (a.offset != Allocation::NO_SPACE)
                {
                    REQUIRE(a.offset <= poolSize);
                    REQUIRE(size <= poolSize - a.offset);
                    REQUIRE(allocator.allocationSize(a) == size);

                    if (size > 0)
                    {
                        uint32 end = a.offset + size;
                        for (const LiveAlloc& existing : active)
                        {
                            if (existing.size > 0)
                            {
                                uint32 exEnd = existing.alloc.offset + existing.size;
                                bool overlaps = (a.offset < exEnd) && (existing.alloc.offset < end);
                                REQUIRE(!overlaps);
                            }
                        }
                    }

                    active.push_back({a, size});
                    usedBytes += size;
                }
            }
            else
            {
                std::size_t idx = rng() % active.size();
                LiveAlloc chosen = active[idx];
                REQUIRE(allocator.allocationSize(chosen.alloc) == chosen.size);
                allocator.free(chosen.alloc);
                REQUIRE(allocator.allocationSize(chosen.alloc) == 0);
                usedBytes -= chosen.size;
                active[idx] = active.back();
                active.pop_back();
            }

            if ((step % 250) == 0)
            {
                verifyInvariants();
            }
        }

        verifyInvariants();

        // Free everything in shuffled order and verify complete coalescing
        std::shuffle(active.begin(), active.end(), rng);
        for (const LiveAlloc& item : active)
        {
            REQUIRE(allocator.allocationSize(item.alloc) == item.size);
            allocator.free(item.alloc);
            usedBytes -= item.size;
        }
        active.clear();
        REQUIRE(usedBytes == 0);

        StorageReport endReport = allocator.storageReport();
        REQUIRE(endReport.totalFreeSpace == poolSize);
        REQUIRE(endReport.largestFreeRegion == poolSize);

        StorageReportFull endFull = allocator.storageReportFull();
        uint32 endNodeCount = 0;
        for (uint32 i = 0; i < OffsetAllocator::NUM_LEAF_BINS; i++)
        {
            endNodeCount += endFull.freeRegions[i].count;
        }
        REQUIRE(endNodeCount == (poolSize == 0 ? 0u : 1u));

        Allocation checkAll = allocator.allocate(poolSize);
        REQUIRE(checkAll.offset == 0);
        allocator.free(checkAll);
    }

    TEST_CASE("deterministic randomized stress fuzz", "[offsetAllocator][fuzz]")
    {
        SECTION("normal pool")
        {
            runFuzzScenario(1024 * 1024, 4096, 20000, 0xC0FFEE01u, false);
        }

        SECTION("small pool")
        {
            runFuzzScenario(256, 128, 15000, 0xC0FFEE02u, false);
        }

        SECTION("maxAllocs-constrained pool")
        {
            runFuzzScenario(4096, 16, 10000, 0xC0FFEE03u, false);
        }

        SECTION("zero-size heavy mix")
        {
            runFuzzScenario(1024, 256, 10000, 0xC0FFEE04u, true);
        }
    }

    TEST_CASE("in-place split keeps free node across same-bin and splits across cross-bin boundaries", "[offsetAllocator][inplace]")
    {
        // Bin 32 covers [64, 72); bin 33 covers [72, 80).
        // Pool size 72 gives a same-bin remainder for size 0..8 and cross-bin for size 9+.
        Allocator pool(72, 8);
        Allocation z = pool.allocate(0);
        REQUIRE(z.offset == 0);
        REQUIRE(pool.allocationSize(z) == 0);

        // Remainder 64 stays in bin 32 (exact binFloor == 64).
        Allocation a = pool.allocate(8);
        REQUIRE(a.offset == 0);
        REQUIRE(pool.allocationSize(a) == 8);
        REQUIRE(pool.storageReport().totalFreeSpace == 64);
        REQUIRE(pool.storageReport().largestFreeRegion == 64);

        // Remainder 63 crosses below binFloor (64 - 1 == 63 -> bin 31).
        Allocation b = pool.allocate(1);
        REQUIRE(b.offset == 8);
        REQUIRE(pool.allocationSize(b) == 1);
        REQUIRE(pool.storageReport().totalFreeSpace == 63);
        REQUIRE(pool.storageReport().largestFreeRegion == 60);

        pool.free(b);
        pool.free(a);
        pool.free(z);
        REQUIRE(pool.storageReport().totalFreeSpace == 72);
        Allocation all = pool.allocate(72);
        REQUIRE(all.offset == 0);
        pool.free(all);
    }

    TEST_CASE("in-place coalesce handles prev-only, next-only, both-sides, and cross-bin", "[offsetAllocator][inplace]")
    {
        // Bin 32 covers [64, 72). Create holes inside bin 32 with small adjacent blocks.
        SECTION("prev-only and next-only same-bin")
        {
            Allocator pool(256, 16);
            Allocation g0 = pool.allocate(1);
            Allocation h = pool.allocate(64);
            Allocation r = pool.allocate(3);   // 64 + 3 = 67 (still bin 32)
            Allocation l = pool.allocate(2);   // 2 + 67 = 69 (still bin 32)
            Allocation wall = pool.allocate(1);
            REQUIRE(l.offset == 68);
            REQUIRE(wall.offset == 70);

            // Free right neighbor first then free h: prev-only? Wait: h is at 1..65, r at 65..68.
            pool.free(h);
            pool.free(r); // merges with prev (h) -> 67, same bin 32
            REQUIRE(pool.storageReport().totalFreeSpace == 256 - 1 - 2 - 1);
            REQUIRE(pool.allocationSize(r) == 0);
#ifndef DEBUG
            pool.free(r); // double-free after in-place prev coalesce must be ignored
            REQUIRE(pool.storageReport().totalFreeSpace == 256 - 1 - 2 - 1);
#endif
            pool.free(l); // merges with prev -> 69, same bin 32
            pool.free(g0); // merges with next -> 70, same bin 32
#ifndef DEBUG
            pool.free(g0); // double-free after in-place next coalesce must be ignored
            REQUIRE(pool.storageReport().totalFreeSpace == 256 - 1);
#endif
            pool.free(wall);
            REQUIRE(pool.storageReport().totalFreeSpace == 256);
            Allocation all = pool.allocate(256);
            REQUIRE(all.offset == 0);
            pool.free(all);
        }

        SECTION("both-sides same-bin and cross-bin")
        {
            Allocator pool(256, 16);
            Allocation g0 = pool.allocate(1);
            Allocation p = pool.allocate(64);  // bin 32
            Allocation m = pool.allocate(2);   // 64 + 2 + 2 = 68 (bin 32, sameBin as prev & next)
            Allocation n = pool.allocate(2);
            Allocation w = pool.allocate(4);   // +4 = 72 (crosses into bin 33!)
            Allocation g1 = pool.allocate(1);
            pool.free(p);
            pool.free(n);
            pool.free(m); // both-sides same-bin via prev
            REQUIRE(pool.allocationSize(m) == 0);
#ifndef DEBUG
            pool.free(m); // double-free after both-sides in-place coalesce
#endif
            REQUIRE(pool.storageReport().totalFreeSpace == 256 - 1 - 4 - 1);
            pool.free(w); // crosses into bin 33 (72)
            pool.free(g0);
            pool.free(g1);
            REQUIRE(pool.storageReport().totalFreeSpace == 256);
            REQUIRE(pool.allocate(256).offset == 0);
        }

        SECTION("both-sides same-bin via next when prev is smaller")
        {
            Allocator pool(256, 16);
            Allocation g0 = pool.allocate(1);
            Allocation p = pool.allocate(2);   // bin 2
            Allocation m = pool.allocate(2);   // mid
            Allocation n = pool.allocate(64);  // bin 32 -> total 68 stays in bin 32!
            Allocation g1 = pool.allocate(1);
            pool.free(p);
            pool.free(n);
            pool.free(m); // both-sides same-bin via next
            REQUIRE(pool.storageReport().totalFreeSpace == 256 - 2);
            pool.free(g0);
            pool.free(g1);
            REQUIRE(pool.storageReport().totalFreeSpace == 256);
            REQUIRE(pool.allocate(256).offset == 0);
        }
    }

    TEST_CASE("exact-fit table handles full-group overflow and cross-group deletion", "[offsetAllocator][exact]")
    {
        // 30 distinct sizes in [1024, 1054) + 30 1-byte guards => 60 slots (30 free regions).
        // With maxDistinct = 30, minSlots = 46 => m_numGroups = 3 (48 slots, forced group overflow).
        constexpr uint32 count = 30;
        std::vector<uint32> sizes(count);
        uint32 capacity = 0;
        for (uint32 i = 0; i < count; ++i)
        {
            sizes[i] = 1024u + i;
            capacity += sizes[i] + 1u;
        }
        // End on a bin boundary so the final block can be taken without a split.
        std::swap(sizes.front(), sizes.back());
        Allocator pool(capacity, 2 * count);
        std::vector<Allocation> holes(count), guards(count);
        for (uint32 i = 0; i < count; ++i)
        {
            holes[i] = pool.allocate(sizes[i]);
            guards[i] = pool.allocate(1);
            REQUIRE(holes[i].offset != Allocation::NO_SPACE);
            REQUIRE(guards[i].offset != Allocation::NO_SPACE);
        }
        REQUIRE(pool.storageReport().totalFreeSpace == 0);

        // Repeat with several different free/refill permutations to stress group shifts.
        std::mt19937 rng(0x5EED1234u);
        for (int pass = 0; pass < 8; ++pass)
        {
            std::vector<uint32> freeOrder(count), allocOrder(count);
            for (uint32 i = 0; i < count; ++i) freeOrder[i] = allocOrder[i] = i;
            std::shuffle(freeOrder.begin(), freeOrder.end(), rng);
            std::shuffle(allocOrder.begin(), allocOrder.end(), rng);

            for (uint32 idx : freeOrder) pool.free(holes[idx]);
            REQUIRE(pool.storageReport().totalFreeSpace == capacity - count);
            requireNoSpace(pool.allocate(1024u + count)); // miss must return NO_SPACE

            for (uint32 idx : allocOrder)
            {
                Allocation b = pool.allocate(sizes[idx]);
                REQUIRE(b.offset == holes[idx].offset);
                REQUIRE(pool.allocationSize(b) == sizes[idx]);
                holes[idx] = b;
            }
            REQUIRE(pool.storageReport().totalFreeSpace == 0);
        }

        for (uint32 i = 0; i < count; ++i)
        {
            pool.free(holes[i]);
            pool.free(guards[i]);
        }
        REQUIRE(pool.storageReport().totalFreeSpace == capacity);
    }

    TEST_CASE("exact-fit index handles zero-to-one spare oscillation and hysteresis rebuild", "[offsetAllocator][exact]")
    {
        // maxAllocs = 128 => shrink threshold = max(16, 128/16) = 16.
        constexpr uint32 n = 64;
        constexpr uint32 base = 131072u;
        uint32 capacity = 0;
        std::vector<uint32> sizes(n);
        for (uint32 i = 0; i < n; ++i)
        {
            sizes[i] = base + i;
            capacity += sizes[i] + 1u;
        }
        // End on a bin boundary so the final block can be taken without a split.
        std::swap(sizes.front(), sizes.back());
        Allocator pool(capacity, 2 * n);
        std::vector<Allocation> holes(n), guards(n);
        for (uint32 i = 0; i < n; ++i)
        {
            holes[i] = pool.allocate(sizes[i]);
            guards[i] = pool.allocate(1);
            REQUIRE(holes[i].offset != Allocation::NO_SPACE);
            REQUIRE(guards[i].offset != Allocation::NO_SPACE);
        }

        // Cycle 1: activate index at 0 spares, oscillate between 0 and 2 spares.
        for (int iter = 0; iter < 16; ++iter)
        {
            uint32 a = (iter * 7) % n;
            uint32 b = (iter * 11 + 3) % n;
            if (a == b) b = (b + 1) % n;
            pool.free(holes[a]);
            pool.free(holes[b]);
            // Trigger exact-fit lookup across non-head sizes while active.
            Allocation ra = pool.allocate(sizes[a]);
            Allocation rb = pool.allocate(sizes[b]);
            REQUIRE(ra.offset == holes[a].offset);
            REQUIRE(rb.offset == holes[b].offset);
            holes[a] = ra;
            holes[b] = rb;
        }

        // Free a contiguous prefix (indices 0..19, 19 guards merged => >= 19 spares > shrink threshold 16).
        for (uint32 i = 0; i < 20; ++i)
        {
            pool.free(holes[i]);
            if (i < 19) pool.free(guards[i]);
        }
        // Refill the contiguous prefix back to 0 spares (ending on guards[19] boundary).
        for (uint32 i = 0; i < 20; ++i)
        {
            uint32 sz = (i == 19) ? sizes[19] : sizes[i];
            holes[i] = pool.allocate(sz);
            REQUIRE(holes[i].offset != Allocation::NO_SPACE);
            if (i < 19)
            {
                guards[i] = pool.allocate(1);
                REQUIRE(guards[i].offset != Allocation::NO_SPACE);
            }
        }
        // Exercise exact-fit lookup across all 64 distinct sizes after rebuild.
        for (uint32 i = 0; i < n; ++i) pool.free(holes[i]);
        for (uint32 i = n; i > 0; --i)
        {
            Allocation r = pool.allocate(sizes[i - 1]);
            REQUIRE(r.offset == holes[i - 1].offset);
            holes[i - 1] = r;
        }
        for (uint32 i = 0; i < n; ++i)
        {
            pool.free(holes[i]);
            pool.free(guards[i]);
        }
        REQUIRE(pool.storageReport().totalFreeSpace == capacity);
    }
}
