// (C) Sebastian Aaltonen 2023
// MIT License (see file: LICENSE)

#include "offsetAllocator.hpp"

#ifdef DEBUG
#include <assert.h>
#define ASSERT(x) assert(x)
//#define DEBUG_VERBOSE
#else
#define ASSERT(x)
#endif

#ifdef DEBUG_VERBOSE
#include <stdio.h>
#endif

#ifdef _MSC_VER
#include <intrin.h>
#endif

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#define OA_USE_SSE2 1
#else
#define OA_USE_SSE2 0
#endif

#if defined(__clang__) || defined(__GNUC__)
#define OA_NOINLINE __attribute__((noinline))
#define OA_FORCEINLINE inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define OA_NOINLINE __declspec(noinline)
#define OA_FORCEINLINE __forceinline
#else
#define OA_NOINLINE
#define OA_FORCEINLINE inline
#endif

#include <cstring>
#include <new>
#include <utility>

namespace OffsetAllocator
{
    OA_FORCEINLINE uint32 lzcnt_nonzero(uint32 v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanReverse(&retVal, v);
        return 31 - retVal;
#else
        return __builtin_clz(v);
#endif
    }

    OA_FORCEINLINE uint32 tzcnt_nonzero(uint32 v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanForward(&retVal, v);
        return retVal;
#else
        return __builtin_ctz(v);
#endif
    }

    OA_FORCEINLINE uint32 lzcnt64_nonzero(uint64_t v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanReverse64(&retVal, v);
        return 63 - retVal;
#else
        return static_cast<uint32>(__builtin_clzll(v));
#endif
    }

    OA_FORCEINLINE uint32 tzcnt64_nonzero(uint64_t v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanForward64(&retVal, v);
        return retVal;
#else
        return static_cast<uint32>(__builtin_ctzll(v));
#endif
    }

    inline uint32 isqrt64(uint64_t n)
    {
        if (n == 0) return 0;
        uint32 shift = (63u - lzcnt64_nonzero(n)) & ~1u;
        uint64_t x = uint64_t(1) << (shift >> 1);
        for (;;) {
            uint64_t y = (x + n / x) >> 1;
            if (y >= x) return static_cast<uint32>(x);
            x = y;
        }
    }

    OA_FORCEINLINE uint32 hashSize(uint32 s, uint32 salt)
    {
        uint32 h = s ^ salt;
        h *= 0x85ebca6bu;
        h ^= h >> 13;
        h *= 0xc2b2ae35u;
        h ^= h >> 16;
        return h;
    }

    OA_FORCEINLINE uint8 hashTag(uint32 h)
    {
        return static_cast<uint8>((h & 0x7fu) | 0x80u);
    }

    OA_FORCEINLINE uint32 groupMatchMask(const uint8* ctrl, uint8 tag)
    {
#if OA_USE_SSE2
        __m128i g = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ctrl));
        __m128i t = _mm_set1_epi8(static_cast<char>(tag));
        return static_cast<uint32>(_mm_movemask_epi8(_mm_cmpeq_epi8(g, t)));
#else
        uint32 mask = 0;
        for (uint32 i = 0; i < 16; ++i)
            if (ctrl[i] == tag) mask |= 1u << i;
        return mask;
#endif
    }

    OA_FORCEINLINE uint32 groupEmptyMask(const uint8* ctrl)
    {
#if OA_USE_SSE2
        __m128i g = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ctrl));
        return static_cast<uint32>(_mm_movemask_epi8(_mm_cmpeq_epi8(g, _mm_setzero_si128())));
#else
        uint32 mask = 0;
        for (uint32 i = 0; i < 16; ++i)
            if (ctrl[i] == 0) mask |= 1u << i;
        return mask;
#endif
    }

    namespace SmallFloat
    {
        static constexpr uint32 MANTISSA_BITS = 3;
        static constexpr uint32 MANTISSA_VALUE = 1u << MANTISSA_BITS;
        static constexpr uint32 MANTISSA_MASK = MANTISSA_VALUE - 1;

        uint32 uintToFloatRoundUp(uint32 size)
        {
            uint32 exp = 0;
            uint32 mantissa = 0;

            if (size < MANTISSA_VALUE)
            {
                mantissa = size;
            }
            else
            {
                uint32 leadingZeros = lzcnt_nonzero(size);
                uint32 highestSetBit = 31 - leadingZeros;

                uint32 mantissaStartBit = highestSetBit - MANTISSA_BITS;
                exp = mantissaStartBit + 1;
                mantissa = (size >> mantissaStartBit) & MANTISSA_MASK;

                uint32 lowBitsMask = (1u << mantissaStartBit) - 1u;

                if ((size & lowBitsMask) != 0)
                    mantissa++;
            }

            return (exp << MANTISSA_BITS) + mantissa;
        }

        uint32 uintToFloatRoundDown(uint32 size)
        {
            uint32 exp = 0;
            uint32 mantissa = 0;

            if (size < MANTISSA_VALUE)
            {
                mantissa = size;
            }
            else
            {
                uint32 leadingZeros = lzcnt_nonzero(size);
                uint32 highestSetBit = 31 - leadingZeros;

                uint32 mantissaStartBit = highestSetBit - MANTISSA_BITS;
                exp = mantissaStartBit + 1;
                mantissa = (size >> mantissaStartBit) & MANTISSA_MASK;
            }

            return (exp << MANTISSA_BITS) | mantissa;
        }

        uint32 floatToUint(uint32 floatValue)
        {
            uint32 exponent = floatValue >> MANTISSA_BITS;
            uint32 mantissa = floatValue & MANTISSA_MASK;
            if (exponent == 0)
            {
                return mantissa;
            }
            else
            {
                uint32 shift = exponent - 1;
                if (shift >= 29) // floatValue >= 240 -> mathematical value >= 2^32
                    return 0xffffffffu;
                return (mantissa | MANTISSA_VALUE) << shift;
            }
        }

        // Valid only for binIndex < NUM_USED_BINS (0..239).
        OA_FORCEINLINE uint32 floatToUintFast(uint32 floatValue)
        {
            uint32 exponent = floatValue >> MANTISSA_BITS;
            uint32 mantissa = floatValue & MANTISSA_MASK;
            if (exponent == 0) return mantissa;
            return (mantissa | MANTISSA_VALUE) << (exponent - 1);
        }

        OA_FORCEINLINE bool sameBin(uint32 oldSize, uint32 newSize)
        {
            // Sizes in [0, 7] have 1-element bins; normalized bins share top 4 bits.
            uint32 s = (oldSize < MANTISSA_VALUE) ? 0u : (28u - lzcnt_nonzero(oldSize));
            return ((oldSize ^ newSize) >> s) == 0u;
        }
    }

    // Utility functions
    uint32 findLowestSetBitAfter(uint32 bitMask, uint32 startBitIndex)
    {
        if (startBitIndex >= 32) return Allocation::NO_SPACE;
        uint32 bitsAfter = bitMask & (~0u << startBitIndex);
        if (bitsAfter == 0) return Allocation::NO_SPACE;
        return tzcnt_nonzero(bitsAfter);
    }

    static inline uint32 computeNumGroups(uint32 size, uint32 capacity)
    {
        // At most ceil(capacity/2) free regions can exist simultaneously,
        // and k distinct sizes require at least k*(k-1)/2 total units.
        uint32 regions = capacity / 2 + (capacity & 1);
        uint32 sizeBound = 1u + isqrt64(uint64_t(2) * size);
        uint32 maxDistinct = regions < sizeBound ? regions : sizeBound;
        if (maxDistinct <= 1) return 0;
        // Max load factor <= 66.7% with 16-slot interleaved SIMD groups.
        uint32 minSlots = maxDistinct + (maxDistinct >> 1) + 1u;
        return (minSlots + 15u) >> 4;
    }

    OA_FORCEINLINE uint32 Allocator::hashGroup(uint32 h) const
    {
        return static_cast<uint32>((uint64_t(h) * m_numGroups) >> 32);
    }

    OA_FORCEINLINE NodeIndex Allocator::exactInsertHead(uint32 size, NodeIndex idx)
    {
        if (m_numGroups == 0) return Node::unused;
        ExactGroup* groups = exactGroups();
        uint32 h = hashSize(size, m_hashSalt);
        uint8 tag = hashTag(h);
        uint32 g = hashGroup(h);
        for (;;)
        {
            ExactGroup& grp = groups[g];
            uint32 match = groupMatchMask(grp.ctrl, tag);
            while (match != 0)
            {
                uint32 b = tzcnt_nonzero(match);
                match &= match - 1;
                NodeIndex cur = grp.slots[b];
                if (m_nodes[cur].dataSize == size)
                {
                    grp.slots[b] = idx;
                    return cur;
                }
            }
            uint32 empty = groupEmptyMask(grp.ctrl);
            if (empty != 0)
            {
                uint32 b = tzcnt_nonzero(empty);
                grp.ctrl[b] = tag;
                grp.slots[b] = idx;
                return Node::unused;
            }
            if (++g == m_numGroups) g = 0;
        }
    }

    OA_NOINLINE bool Allocator::exactRemoveHead(uint32 size, NodeIndex idx, NodeIndex replacement)
    {
        if (m_numGroups == 0) return false;
        ExactGroup* groups = exactGroups();
        uint32 h = hashSize(size, m_hashSalt);
        uint8 tag = hashTag(h);
        uint32 g = hashGroup(h);
        for (;;)
        {
            ExactGroup& grp = groups[g];
            uint32 match = groupMatchMask(grp.ctrl, tag);
            while (match != 0)
            {
                uint32 b = tzcnt_nonzero(match);
                match &= match - 1;
                NodeIndex cur = grp.slots[b];
                if (cur == idx)
                {
                    if (replacement != Node::unused)
                    {
                        grp.slots[b] = replacement;
                        return true;
                    }
                    if (groupEmptyMask(grp.ctrl) != 0)
                    {
                        grp.ctrl[b] = 0;
                        return true;
                    }
                    // Rare full-group deletion: backward-shift across groups.
                    uint32 holeG = g;
                    uint32 holeB = b;
                    uint32 scanG = (holeG + 1 == m_numGroups) ? 0 : holeG + 1;
                    for (;;)
                    {
                        ExactGroup& scanGrp = groups[scanG];
                        uint32 scanEmpty = groupEmptyMask(scanGrp.ctrl);
                        uint32 occ = (~scanEmpty) & 0xffffu;
                        while (occ != 0)
                        {
                            uint32 sb = tzcnt_nonzero(occ);
                            occ &= occ - 1;
                            NodeIndex moved = scanGrp.slots[sb];
                            uint32 home = hashGroup(hashSize(m_nodes[moved].dataSize, m_hashSalt));
                            uint32 distScan = (scanG >= home) ? (scanG - home) : (scanG + m_numGroups - home);
                            uint32 distHole = (holeG >= home) ? (holeG - home) : (holeG + m_numGroups - home);
                            if (distHole < distScan)
                            {
                                ExactGroup& holeGrp = groups[holeG];
                                holeGrp.ctrl[holeB] = scanGrp.ctrl[sb];
                                holeGrp.slots[holeB] = moved;
                                holeG = scanG;
                                holeB = sb;
                                break;
                            }
                        }
                        if (scanEmpty != 0)
                        {
                            groups[holeG].ctrl[holeB] = 0;
                            return true;
                        }
                        if (++scanG == m_numGroups) scanG = 0;
                    }
                }
                if (m_nodes[cur].dataSize == size) return false;
            }
            if (groupEmptyMask(grp.ctrl) != 0)
            {
                ASSERT(false);
                return false;
            }
            if (++g == m_numGroups) g = 0;
        }
    }

    // Single-probe find + remove/replace, inlined into allocateExact.
    OA_FORCEINLINE NodeIndex Allocator::exactTake(uint32 size)
    {
        if (m_numGroups == 0) return Node::unused;
        ExactGroup* groups = exactGroups();
        uint32 h = hashSize(size, m_hashSalt);
        uint8 tag = hashTag(h);
        uint32 g = hashGroup(h);
        for (;;)
        {
            ExactGroup& grp = groups[g];
            uint32 match = groupMatchMask(grp.ctrl, tag);
            while (match != 0)
            {
                uint32 b = tzcnt_nonzero(match);
                match &= match - 1;
                NodeIndex cur = grp.slots[b];
                if (m_nodes[cur].dataSize == size)
                {
                    NodeIndex next = m_nodes[cur].next;
                    if (next != Node::unused && m_nodes[next].dataSize == size)
                    {
                        grp.slots[b] = next;
                        return cur;
                    }
                    if (groupEmptyMask(grp.ctrl) != 0)
                    {
                        grp.ctrl[b] = 0;
                        return cur;
                    }
                    // Rare full-group deletion: backward-shift across groups.
                    uint32 holeG = g;
                    uint32 holeB = b;
                    uint32 scanG = (holeG + 1 == m_numGroups) ? 0 : holeG + 1;
                    for (;;)
                    {
                        ExactGroup& scanGrp = groups[scanG];
                        uint32 scanEmpty = groupEmptyMask(scanGrp.ctrl);
                        uint32 occ = (~scanEmpty) & 0xffffu;
                        while (occ != 0)
                        {
                            uint32 sb = tzcnt_nonzero(occ);
                            occ &= occ - 1;
                            NodeIndex moved = scanGrp.slots[sb];
                            uint32 home = hashGroup(hashSize(m_nodes[moved].dataSize, m_hashSalt));
                            uint32 distScan = (scanG >= home) ? (scanG - home) : (scanG + m_numGroups - home);
                            uint32 distHole = (holeG >= home) ? (holeG - home) : (holeG + m_numGroups - home);
                            if (distHole < distScan)
                            {
                                ExactGroup& holeGrp = groups[holeG];
                                holeGrp.ctrl[holeB] = scanGrp.ctrl[sb];
                                holeGrp.slots[holeB] = moved;
                                holeG = scanG;
                                holeB = sb;
                                break;
                            }
                        }
                        if (scanEmpty != 0)
                        {
                            groups[holeG].ctrl[holeB] = 0;
                            return cur;
                        }
                        if (++scanG == m_numGroups) scanG = 0;
                    }
                }
            }
            if (groupEmptyMask(grp.ctrl) != 0) return Node::unused;
            if (++g == m_numGroups) g = 0;
        }
    }

    OA_NOINLINE void Allocator::buildExactIndex()
    {
        if (m_numGroups > 0)
        {
            ExactGroup* groups = exactGroups();
            for (uint32 g = 0; g < m_numGroups; ++g)
            {
                std::memset(groups[g].ctrl, 0, 16);
            }
        }
        uint32 words = m_usedWords;
        while (words != 0)
        {
            uint32 w = tzcnt_nonzero(words);
            words &= words - 1;
            uint64_t mask = m_usedBins[w];
            while (mask != 0)
            {
                uint32 b = tzcnt64_nonzero(mask);
                mask &= mask - 1;
                uint32 binIndex = (w << 6) | b;
                NodeIndex cur = m_binHeads[binIndex];
                if (m_nodes[cur].next == Node::unused)
                {
                    exactInsertHead(m_nodes[cur].dataSize, cur);
                    continue;
                }
                while (cur != Node::unused)
                {
                    NodeIndex nextCur = m_nodes[cur].next;
                    NodeIndex head = exactInsertHead(m_nodes[cur].dataSize, cur);
                    if (head != Node::unused && nextCur != head)
                    {
                        detachFromBin(cur, binIndex);
                        linkBefore(cur, binIndex, head);
                    }
                    cur = nextCur;
                }
            }
        }
        m_exactActive = 1;
        uint32 thresh = m_maxAllocs >> 4;
        m_shrinkSpare = thresh > 16u ? thresh : 16u;
    }

    Allocator::Allocator(uint32 size, uint32 maxAllocs) :
        m_nodes(nullptr),
        m_maxAllocs(maxAllocs > Node::unused ? Node::unused : maxAllocs),
        m_size(size),
        m_numGroups(0),
        m_hashSalt(0)
    {
        reset();
    }

    Allocator::Allocator(Allocator &&other) noexcept : m_nodes(nullptr)
    {
        *this = std::move(other);
    }

    Allocator& Allocator::operator=(Allocator &&other) noexcept
    {
        if (this == &other) return *this;

        ::operator delete(m_nodes);
        m_nodes = other.m_nodes;
        std::memcpy(m_usedBins, other.m_usedBins, sizeof(m_usedBins));
        m_usedWords = other.m_usedWords;
        m_freeStorage = other.m_freeStorage;
        m_spare = other.m_spare;
        m_maxAllocs = other.m_maxAllocs;
        m_freeHead = other.m_freeHead;
        m_exactActive = other.m_exactActive;
        m_shrinkSpare = other.m_shrinkSpare;
        m_size = other.m_size;
        m_numGroups = other.m_numGroups;
        m_hashSalt = other.m_hashSalt;
        std::memcpy(m_binHeads, other.m_binHeads, sizeof(m_binHeads));

        other.m_nodes = nullptr;
        other.m_size = 0;
        other.m_maxAllocs = 0;
        other.m_numGroups = 0;
        other.reset();
        return *this;
    }

    void Allocator::reset()
    {
        m_freeStorage = 0;
        m_freeHead = Node::unused;
        m_usedBins[0] = m_usedBins[1] = m_usedBins[2] = m_usedBins[3] = 0;
        m_usedWords = 0;
        std::memset(m_binHeads, 0xff, sizeof(m_binHeads));

        ::operator delete(m_nodes);
        m_nodes = nullptr;
        m_exactActive = 0;
        m_spare = 0;
        m_numGroups = 0;
        m_shrinkSpare = 0xffffffffu;
        if (m_maxAllocs == 0)
            return;

        m_numGroups = computeNumGroups(m_size, m_maxAllocs);
        std::size_t bytes = std::size_t(m_maxAllocs) * sizeof(Node)
                          + std::size_t(m_numGroups) * sizeof(ExactGroup);
        m_nodes = static_cast<Node*>(::operator new(bytes));
        m_hashSalt = m_size ^ (m_maxAllocs * 0x9e3779b1u)
                   ^ static_cast<uint32>(reinterpret_cast<uintptr_t>(m_nodes) >> 4);

        m_spare = m_maxAllocs - 1;
        m_freeStorage = m_size;
        for (uint32 i = m_maxAllocs - 1; i > 0; --i)
        {
            m_nodes[i].prev = static_cast<NodeIndex>(i);
            m_nodes[i].next = m_freeHead;
            m_freeHead = static_cast<NodeIndex>(i);
        }
        m_nodes[0].neighborPrev = Node::unused;
        m_nodes[0].neighborNext = Node::unused;
        insertNodeFast(0, m_size, 0);
    }

    Allocator::~Allocator()
    {
        ::operator delete(m_nodes);
    }

    OA_NOINLINE Allocation Allocator::allocateExact(uint32 size)
    {
        if (!m_nodes || size > m_size) return {};
        uint32 binIndex = SmallFloat::uintToFloatRoundDown(size);
        NodeIndex nodeIndex = m_binHeads[binIndex];
        if (nodeIndex == Node::unused) return {};

        if (m_nodes[nodeIndex].dataSize == size)
        {
            Node& node = m_nodes[nodeIndex];
            NodeIndex next = node.next;
            if (m_exactActive)
            {
                bool same = next != Node::unused && m_nodes[next].dataSize == size;
                exactRemoveHead(size, nodeIndex, same ? next : Node::unused);
            }
            m_binHeads[binIndex] = next;
            if (next != Node::unused)
            {
                m_nodes[next].prev = Node::unused;
            }
            else
            {
                uint32 w = binIndex >> 6;
                if ((m_usedBins[w] &= ~(1ULL << (binIndex & 63))) == 0)
                    m_usedWords &= ~(1u << w);
            }
            m_freeStorage -= size;
            node.prev = node.next = nodeIndex;
            return {.offset = node.dataOffset, .metadata = nodeIndex};
        }

        if (!m_exactActive) [[unlikely]]
            buildExactIndex();
        nodeIndex = exactTake(size);
        if (nodeIndex == Node::unused) return {};

        Node& node = m_nodes[nodeIndex];
        NodeIndex prev = node.prev;
        NodeIndex next = node.next;
        if (prev == Node::unused)
        {
            m_binHeads[binIndex] = next;
            if (next == Node::unused)
            {
                uint32 w = binIndex >> 6;
                if ((m_usedBins[w] &= ~(1ULL << (binIndex & 63))) == 0)
                    m_usedWords &= ~(1u << w);
            }
        }
        else
        {
            m_nodes[prev].next = next;
        }
        if (next != Node::unused) m_nodes[next].prev = prev;

        m_freeStorage -= size;
        node.prev = node.next = nodeIndex;
        return {.offset = node.dataOffset, .metadata = nodeIndex};
    }

    OA_FORCEINLINE void Allocator::insertNodeFast(NodeIndex nodeIndex, uint32 size, uint32 dataOffset)
    {
        uint32 binIndex = SmallFloat::uintToFloatRoundDown(size);
        Node& node = m_nodes[nodeIndex];
        node.dataOffset = dataOffset;
        node.dataSize = size;
        NodeIndex head = m_binHeads[binIndex];
        node.prev = Node::unused;
        node.next = head;
        if (head != Node::unused)
        {
            m_nodes[head].prev = nodeIndex;
        }
        else
        {
            uint32 w = binIndex >> 6;
            m_usedBins[w] |= 1ULL << (binIndex & 63);
            m_usedWords |= 1u << w;
        }
        m_binHeads[binIndex] = nodeIndex;
    }

    OA_NOINLINE void Allocator::insertNodeIndexed(NodeIndex nodeIndex, uint32 size, uint32 dataOffset)
    {
        uint32 binIndex = SmallFloat::uintToFloatRoundDown(size);
        Node& node = m_nodes[nodeIndex];
        node.dataOffset = dataOffset;
        node.dataSize = size;
        NodeIndex head = exactInsertHead(size, nodeIndex);
        NodeIndex next = (head != Node::unused) ? head : m_binHeads[binIndex];
        if (next == Node::unused)
        {
            uint32 w = binIndex >> 6;
            m_usedBins[w] |= 1ULL << (binIndex & 63);
            m_usedWords |= 1u << w;
        }
        linkBefore(nodeIndex, binIndex, next);
    }

    Allocation Allocator::allocate(uint32 size)
    {
        if (m_freeHead == Node::unused) [[unlikely]]
            return allocateExact(size);

        uint32 minBin = SmallFloat::uintToFloatRoundUp(size);
        if (minBin >= NUM_USED_BINS) [[unlikely]] return {};

        uint32 w = minBin >> 6;
        uint64_t mask = m_usedBins[w] & (~0ULL << (minBin & 63));
        if (mask == 0)
        {
            uint32 wordsAfter = m_usedWords & (~0u << (w + 1));
            if (wordsAfter == 0) [[unlikely]] return {};
            w = tzcnt_nonzero(wordsAfter);
            mask = m_usedBins[w];
        }
        uint32 binIndex = (w << 6) | tzcnt64_nonzero(mask);
        NodeIndex nodeIndex = m_binHeads[binIndex];
        Node& node = m_nodes[nodeIndex];
        uint32 remainder = node.dataSize - size;

        if (remainder == 0)
        {
            if (m_exactActive) [[unlikely]]
                removeFromIndex(nodeIndex);
            NodeIndex next = node.next;
            m_binHeads[binIndex] = next;
            if (next != Node::unused)
            {
                m_nodes[next].prev = Node::unused;
            }
            else
            {
                if ((m_usedBins[w] &= ~(1ULL << (binIndex & 63))) == 0)
                    m_usedWords &= ~(1u << w);
            }
            m_freeStorage -= size;
            node.prev = node.next = nodeIndex;
            return {.offset = node.dataOffset, .metadata = nodeIndex};
        }

        // In-place split: if the remainder stays in the same bin, keep the
        // free node linked in place and hand a fresh node to the caller.
        if (!m_exactActive && remainder >= SmallFloat::floatToUintFast(binIndex))
        {
            NodeIndex allocIdx = m_freeHead;
            m_freeHead = m_nodes[allocIdx].next;
            Node& allocNode = m_nodes[allocIdx];
            uint32 offset = node.dataOffset;
            NodeIndex prevNeighbor = node.neighborPrev;
            allocNode.dataOffset = offset;
            allocNode.dataSize = size;
            allocNode.prev = allocIdx;
            allocNode.next = allocIdx;
            allocNode.neighborPrev = prevNeighbor;
            allocNode.neighborNext = nodeIndex;
            if (prevNeighbor != Node::unused) m_nodes[prevNeighbor].neighborNext = allocIdx;
            node.neighborPrev = allocIdx;
            node.dataOffset = offset + size;
            node.dataSize = remainder;

            m_freeStorage -= size;
            --m_spare;
            return {.offset = offset, .metadata = allocIdx};
        }

        if (m_exactActive) [[unlikely]]
            removeFromIndex(nodeIndex);

        NodeIndex next = node.next;
        m_binHeads[binIndex] = next;
        if (next != Node::unused)
        {
            m_nodes[next].prev = Node::unused;
        }
        else
        {
            if ((m_usedBins[w] &= ~(1ULL << (binIndex & 63))) == 0)
                m_usedWords &= ~(1u << w);
        }

        m_freeStorage -= size;
        uint32 offset = node.dataOffset;
        node.dataSize = size;
        node.prev = node.next = nodeIndex;

        NodeIndex newNodeIndex = m_freeHead;
        m_freeHead = m_nodes[newNodeIndex].next;
        if (m_exactActive) [[unlikely]]
            insertNodeIndexed(newNodeIndex, remainder, offset + size);
        else
            insertNodeFast(newNodeIndex, remainder, offset + size);

        NodeIndex oldNext = node.neighborNext;
        if (oldNext != Node::unused) m_nodes[oldNext].neighborPrev = newNodeIndex;
        m_nodes[newNodeIndex].neighborPrev = nodeIndex;
        m_nodes[newNodeIndex].neighborNext = oldNext;
        node.neighborNext = newNodeIndex;
        --m_spare;
        return {.offset = offset, .metadata = nodeIndex};
    }

    void Allocator::free(Allocation allocation)
    {
        ASSERT(allocation.metadata != Allocation::NO_METADATA);
        if (allocation.metadata >= m_maxAllocs) [[unlikely]] return;

        NodeIndex nodeIndex = allocation.metadata;
        Node& node = m_nodes[nodeIndex];

        ASSERT(node.isUsed(nodeIndex));
        if (!node.isUsed(nodeIndex)) [[unlikely]] return;

        uint32 offset = node.dataOffset;
        uint32 size = node.dataSize;
        m_freeStorage += size;

        NodeIndex neighborPrev = node.neighborPrev;
        NodeIndex neighborNext = node.neighborNext;
        bool mergePrev = (neighborPrev != Node::unused) && m_nodes[neighborPrev].isFree(neighborPrev);
        bool mergeNext = (neighborNext != Node::unused) && m_nodes[neighborNext].isFree(neighborNext);

        if (!mergePrev && !mergeNext)
        {
            if (m_exactActive) [[unlikely]]
                insertNodeIndexed(nodeIndex, size, offset);
            else
                insertNodeFast(nodeIndex, size, offset);
            return;
        }

        if (mergeNext && !mergePrev)
        {
            Node& nextNode = m_nodes[neighborNext];
            ASSERT(nextNode.neighborPrev == nodeIndex);
            uint32 newSize = size + nextNode.dataSize;
            if (!m_exactActive && SmallFloat::sameBin(nextNode.dataSize, newSize))
            {
                nextNode.dataOffset = offset;
                nextNode.dataSize = newSize;
                nextNode.neighborPrev = neighborPrev;
                if (neighborPrev != Node::unused) m_nodes[neighborPrev].neighborNext = neighborNext;
                ++m_spare;
                node.prev = nodeIndex;
                node.next = m_freeHead;
                m_freeHead = nodeIndex;
                return;
            }
            size = newSize;
            NodeIndex nextNext = nextNode.neighborNext;
            releaseNode(neighborNext);
            neighborNext = nextNext;
        }
        else if (mergePrev && !mergeNext)
        {
            Node& prevNode = m_nodes[neighborPrev];
            ASSERT(prevNode.neighborNext == nodeIndex);
            uint32 newSize = prevNode.dataSize + size;
            if (!m_exactActive && SmallFloat::sameBin(prevNode.dataSize, newSize))
            {
                prevNode.dataSize = newSize;
                prevNode.neighborNext = neighborNext;
                if (neighborNext != Node::unused) m_nodes[neighborNext].neighborPrev = neighborPrev;
                ++m_spare;
                node.prev = nodeIndex;
                node.next = m_freeHead;
                m_freeHead = nodeIndex;
                return;
            }
            offset = prevNode.dataOffset;
            size = newSize;
            NodeIndex prevPrev = prevNode.neighborPrev;
            releaseNode(neighborPrev);
            neighborPrev = prevPrev;
        }
        else
        {
            Node& prevNode = m_nodes[neighborPrev];
            Node& nextNode = m_nodes[neighborNext];
            ASSERT(prevNode.neighborNext == nodeIndex);
            ASSERT(nextNode.neighborPrev == nodeIndex);
            uint32 totalSize = prevNode.dataSize + size + nextNode.dataSize;
            if (!m_exactActive && SmallFloat::sameBin(prevNode.dataSize, totalSize))
            {
                NodeIndex nextNext = nextNode.neighborNext;
                releaseNode(neighborNext);
                prevNode.dataSize = totalSize;
                prevNode.neighborNext = nextNext;
                if (nextNext != Node::unused) m_nodes[nextNext].neighborPrev = neighborPrev;
                ++m_spare;
                node.prev = nodeIndex;
                node.next = m_freeHead;
                m_freeHead = nodeIndex;
                return;
            }
            if (!m_exactActive && SmallFloat::sameBin(nextNode.dataSize, totalSize))
            {
                uint32 newOffset = prevNode.dataOffset;
                NodeIndex prevPrev = prevNode.neighborPrev;
                releaseNode(neighborPrev);
                nextNode.dataOffset = newOffset;
                nextNode.dataSize = totalSize;
                nextNode.neighborPrev = prevPrev;
                if (prevPrev != Node::unused) m_nodes[prevPrev].neighborNext = neighborNext;
                ++m_spare;
                node.prev = nodeIndex;
                node.next = m_freeHead;
                m_freeHead = nodeIndex;
                return;
            }
            offset = prevNode.dataOffset;
            size = totalSize;
            NodeIndex prevPrev = prevNode.neighborPrev;
            NodeIndex nextNext = nextNode.neighborNext;
            releaseNode(neighborPrev);
            releaseNode(neighborNext);
            neighborPrev = prevPrev;
            neighborNext = nextNext;
        }

        if (m_spare > m_shrinkSpare) [[unlikely]]
        {
            m_exactActive = 0;
            m_shrinkSpare = 0xffffffffu;
        }

        if (m_exactActive) [[unlikely]]
            insertNodeIndexed(nodeIndex, size, offset);
        else
            insertNodeFast(nodeIndex, size, offset);

        node.neighborNext = neighborNext;
        node.neighborPrev = neighborPrev;
        if (neighborNext != Node::unused) m_nodes[neighborNext].neighborPrev = nodeIndex;
        if (neighborPrev != Node::unused) m_nodes[neighborPrev].neighborNext = nodeIndex;
    }

    OA_NOINLINE bool Allocator::removeFromIndex(NodeIndex idx)
    {
        const Node& node = m_nodes[idx];
        bool same = node.next != Node::unused && m_nodes[node.next].dataSize == node.dataSize;
        bool wasHead = exactRemoveHead(node.dataSize, idx, same ? node.next : Node::unused);
        return same && !wasHead;
    }

    void Allocator::linkBefore(NodeIndex idx, uint32 binIndex, NodeIndex next)
    {
        Node& node = m_nodes[idx];
        NodeIndex head = m_binHeads[binIndex];
        NodeIndex prev = (next == head) ? Node::unused : m_nodes[next].prev;
        node.prev = prev;
        node.next = next;
        if (prev == Node::unused) m_binHeads[binIndex] = idx;
        else m_nodes[prev].next = idx;
        if (next != Node::unused) m_nodes[next].prev = idx;
    }

    void Allocator::detachFromBin(NodeIndex idx, uint32 binIndex)
    {
        Node& node = m_nodes[idx];
        NodeIndex next = node.next;
        if (node.prev == Node::unused) m_binHeads[binIndex] = next;
        else m_nodes[node.prev].next = next;
        if (next != Node::unused) m_nodes[next].prev = node.prev;
    }

    OA_NOINLINE void Allocator::unlinkNodeSlow(NodeIndex nodeIndex, uint32 binIndex)
    {
        if (m_exactActive) [[unlikely]] removeFromIndex(nodeIndex);
        Node& node = m_nodes[nodeIndex];
        NodeIndex prev = node.prev;
        NodeIndex next = node.next;
        if (prev == Node::unused)
        {
            m_binHeads[binIndex] = next;
            if (next == Node::unused)
            {
                uint32 w = binIndex >> 6;
                if ((m_usedBins[w] &= ~(1ULL << (binIndex & 63))) == 0)
                    m_usedWords &= ~(1u << w);
            }
        }
        else
        {
            m_nodes[prev].next = next;
        }
        if (next != Node::unused) m_nodes[next].prev = prev;
    }

    OA_FORCEINLINE void Allocator::releaseNode(NodeIndex nodeIndex)
    {
        Node& node = m_nodes[nodeIndex];
        if (!m_exactActive && node.prev != Node::unused) [[likely]]
        {
            NodeIndex next = node.next;
            m_nodes[node.prev].next = next;
            if (next != Node::unused) m_nodes[next].prev = node.prev;
        }
        else
        {
            unlinkNodeSlow(nodeIndex, SmallFloat::uintToFloatRoundDown(node.dataSize));
        }
        ++m_spare;
        node.prev = nodeIndex;
        node.next = m_freeHead;
        m_freeHead = nodeIndex;
    }

    uint32 Allocator::allocationSize(Allocation allocation) const
    {
        if (allocation.metadata >= m_maxAllocs) [[unlikely]] return 0;
        if (!m_nodes[allocation.metadata].isUsed(allocation.metadata)) return 0;

        return m_nodes[allocation.metadata].dataSize;
    }

    StorageReport Allocator::storageReport() const
    {
        uint32 largestFreeRegion = 0;
        if (m_usedWords != 0)
        {
            uint32 w = 31u - lzcnt_nonzero(m_usedWords);
            uint32 binIndex = (w << 6) | (63u - lzcnt64_nonzero(m_usedBins[w]));
            largestFreeRegion = SmallFloat::floatToUint(binIndex);
            ASSERT(m_freeStorage >= largestFreeRegion);
        }
        return {.totalFreeSpace = m_freeStorage, .largestFreeRegion = largestFreeRegion};
    }

    StorageReportFull Allocator::storageReportFull() const
    {
        StorageReportFull report;
        for (uint32 i = 0; i < NUM_USED_BINS; ++i)
        {
            uint32 count = 0;
            NodeIndex nodeIndex = m_binHeads[i];
            while (nodeIndex != Node::unused)
            {
                nodeIndex = m_nodes[nodeIndex].next;
                ++count;
            }
            report.freeRegions[i] = { .size = SmallFloat::floatToUint(i), .count = count };
        }
        for (uint32 i = NUM_USED_BINS; i < NUM_LEAF_BINS; ++i)
        {
            report.freeRegions[i] = { .size = 0xffffffffu, .count = 0 };
        }
        return report;
    }
}
