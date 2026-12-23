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

#include <cmath>
#include <cstring>
#include <utility>

namespace OffsetAllocator
{
    inline uint32 lzcnt_nonzero(uint32 v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanReverse(&retVal, v);
        return 31 - retVal;
#else
        return __builtin_clz(v);
#endif
    }

    inline uint32 tzcnt_nonzero(uint32 v)
    {
#ifdef _MSC_VER
        unsigned long retVal;
        _BitScanForward(&retVal, v);
        return retVal;
#else
        return __builtin_ctz(v);
#endif
    }

    namespace SmallFloat
    {
        static constexpr uint32 MANTISSA_BITS = 3;
        static constexpr uint32 MANTISSA_VALUE = 1u << MANTISSA_BITS;
        static constexpr uint32 MANTISSA_MASK = MANTISSA_VALUE - 1;
    
        // Bin sizes follow floating point (exponent + mantissa) distribution (piecewise linear log approx)
        // This ensures that for each size class, the average overhead percentage stays the same
        uint32 uintToFloatRoundUp(uint32 size)
        {
            uint32 exp = 0;
            uint32 mantissa = 0;
            
            if (size < MANTISSA_VALUE)
            {
                // Denorm: 0..(MANTISSA_VALUE-1)
                mantissa = size;
            }
            else
            {
                // Normalized: Hidden high bit always 1. Not stored. Just like float.
                uint32 leadingZeros = lzcnt_nonzero(size);
                uint32 highestSetBit = 31 - leadingZeros;
                
                uint32 mantissaStartBit = highestSetBit - MANTISSA_BITS;
                exp = mantissaStartBit + 1;
                mantissa = (size >> mantissaStartBit) & MANTISSA_MASK;
                
                uint32 lowBitsMask = (1u << mantissaStartBit) - 1u;
                
                // Round up!
                if ((size & lowBitsMask) != 0)
                    mantissa++;
            }
            
            return (exp << MANTISSA_BITS) + mantissa; // + allows mantissa->exp overflow for round up
        }

        uint32 uintToFloatRoundDown(uint32 size)
        {
            uint32 exp = 0;
            uint32 mantissa = 0;
            
            if (size < MANTISSA_VALUE)
            {
                // Denorm: 0..(MANTISSA_VALUE-1)
                mantissa = size;
            }
            else
            {
                // Normalized: Hidden high bit always 1. Not stored. Just like float.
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
                // Denorms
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
    }

    // Utility functions
    uint32 findLowestSetBitAfter(uint32 bitMask, uint32 startBitIndex)
    {
        if (startBitIndex >= 32) return Allocation::NO_SPACE;
        uint32 bitsAfter = bitMask & (~0u << startBitIndex);
        if (bitsAfter == 0) return Allocation::NO_SPACE;
        return tzcnt_nonzero(bitsAfter);
    }

    // A 12:6:6:6:2 split keeps sparse leaves small. Only the last four
    // entries need full node indices. All other links are 16-bit page IDs.
    struct Allocator::SizeIndex
    {
        static constexpr uint16 noPage = 0xffff;
        struct Branch
        {
            uint16 slots[64];
            uint16 count = 0;
        };
        struct Leaf
        {
            NodeIndex slots[4];
            bool empty() const
            {
                return (slots[0] & slots[1] & slots[2] & slots[3]) == Node::unused;
            }
        };

        // Empty pages store the next available ID in their first slot.
        // Taking and returning a page never needs to clear an array.
        template<class Page>
        struct Pool
        {
            std::unique_ptr<Page[]> pages;
            uint16 first = 0;

            explicit Pool(uint32 count) : pages(new Page[count])
            {
                ASSERT(count <= noPage);
                for (uint32 i = 0; i < count; ++i)
                {
                    std::memset(pages[i].slots, 0xff, sizeof(pages[i].slots));
                    pages[i].slots[0] = i + 1 == count ? noPage : static_cast<uint16>(i + 1);
                }
            }

            uint16 take()
            {
                ASSERT(first != noPage);
                uint16 id = first;
                first = static_cast<uint16>(pages[id].slots[0]);
                std::memset(&pages[id].slots[0], 0xff, sizeof(pages[id].slots[0]));
                return id;
            }

            void release(uint16& id)
            {
                pages[id].slots[0] = first;
                first = id;
                id = noPage;
            }
        };

        std::unique_ptr<uint16[]> directory;
        Pool<Branch> branches;
        Pool<Leaf> leaves;
        uint32 directPages;

        // k occupied prefixes of width W require at least W*k*(k-1)/2
        // units of storage and at least k-1 separating live nodes. Even
        // UINT32_MAX needs at most 46,341 leaves and 6,609 branch pages.
        static uint32 pageBound(uint32 size, uint32 capacity, uint32 shift)
        {
            uint32 bound = 1 + static_cast<uint32>(std::sqrt(2.0 * (size >> shift)));
            uint32 regions = capacity / 2 + capacity % 2;
            return bound < regions ? bound : regions;
        }

        // Skip two levels for common sizes. Each direct entry covers 256
        // sizes and costs two bytes. Cap this shortcut at 8 KiB and one
        // entry per node so even small allocators stay small.
        int firstLevel(uint32 size) const { return (size >> 8) < directPages ? 2 : 0; }

        uint32 directorySlot(uint32 size) const
        {
            return firstLevel(size) == 2 ? size >> 8 : directPages + (size >> 20);
        }

        SizeIndex(uint32 size, uint32 capacity) :
            branches(pageBound(size, capacity, 20) + pageBound(size, capacity, 14)
                     + pageBound(size, capacity, 8)),
            leaves(pageBound(size, capacity, 2)),
            directPages(capacity < 4096 ? capacity : 4096)
        {
            uint32 count = directorySlot(size) + 1;
            directory.reset(new uint16[count]);
            std::memset(directory.get(), 0xff, sizeof(uint16) * count);
        }

        NodeIndex find(uint32 size) const
        {
            uint16 id = directory[directorySlot(size)];
            for (int i = firstLevel(size); i < 3; ++i)
            {
                if (id == noPage) return Node::unused;
                id = branches.pages[id].slots[(size >> (14 - 6 * i)) & 63];
            }
            return id == noPage ? Node::unused : leaves.pages[id].slots[size & 3];
        }

        NodeIndex& head(uint32 size)
        {
            uint16& root = directory[directorySlot(size)];
            if (root == noPage) root = branches.take();
            uint16 id = root;
            for (int i = firstLevel(size); i < 3; ++i)
            {
                Branch& page = branches.pages[id];
                uint16& child = page.slots[(size >> (14 - 6 * i)) & 63];
                if (child == noPage)
                {
                    child = i == 2 ? leaves.take() : branches.take();
                    ++page.count;
                }
                id = child;
            }
            return leaves.pages[id].slots[size & 3];
        }

        // Only removing the first node of a group changes the table.
        bool removeHead(uint32 size, NodeIndex idx, NodeIndex replacement)
        {
            uint16* path[4];
            int start = firstLevel(size);
            path[start] = &directory[directorySlot(size)];
            for (int i = start; i < 3; ++i)
            {
                Branch& page = branches.pages[*path[i]];
                path[i + 1] = &page.slots[(size >> (14 - 6 * i)) & 63];
            }
            Leaf& leaf = leaves.pages[*path[3]];
            NodeIndex& entry = leaf.slots[size & 3];
            if (entry != idx) return false;
            entry = replacement;
            if (replacement != Node::unused || !leaf.empty()) return true;

            leaves.release(*path[3]);
            for (int i = 2; i >= start; --i)
            {
                if (--branches.pages[*path[i]].count != 0) break;
                branches.release(*path[i]);
            }
            return true;
        }
    };

    Allocator::Allocator(uint32 size, uint32 maxAllocs) :
        m_size(size),
        m_maxAllocs(maxAllocs > Node::unused ? Node::unused : maxAllocs),
        m_nodes(nullptr)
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

        m_exact = std::move(other.m_exact);
        m_spare = other.m_spare;
        m_indexed = other.m_indexed;
        m_size = other.m_size;
        m_maxAllocs = other.m_maxAllocs;
        m_freeStorage = other.m_freeStorage;
        m_usedBinsTop = other.m_usedBinsTop;
        m_nodes = std::move(other.m_nodes);
        m_freeHead = other.m_freeHead;
        std::memcpy(m_usedBins, other.m_usedBins, sizeof(m_usedBins));
        std::memcpy(m_bins, other.m_bins, sizeof(m_bins));

        other.m_size = 0;
        other.m_maxAllocs = 0;
        other.reset();
        return *this;
    }

    void Allocator::reset()
    {
        m_freeStorage = 0;
        m_usedBinsTop = 0;
        m_freeHead = Node::unused;
        std::memset(m_usedBins, 0, sizeof(m_usedBins));
        for (Bin& bin : m_bins)
            bin = {};

        m_nodes.reset();
        m_exact.reset();
        m_indexed = 0;
        m_spare = 0;
        if (m_maxAllocs == 0)
            return;

        m_exact = std::make_unique<SizeIndex>(m_size, m_maxAllocs);
        m_spare = m_maxAllocs - 1;
        // Node 0 holds the initial region. Unused nodes form an intrusive stack.
        m_nodes.reset(new Node[m_maxAllocs]);
        m_freeStorage = m_size;
        for (uint32 i = m_maxAllocs - 1; i > 0; --i)
        {
            m_nodes[i].prev = static_cast<NodeIndex>(i);
            m_nodes[i].next = m_freeHead;
            m_freeHead = static_cast<NodeIndex>(i);
        }
        insertNodeIntoBin(0, m_size, 0);
        if (m_spare == 0) resizeIndex(m_maxAllocs);
    }

    Allocator::~Allocator() = default;

    // One split covers up to four more slots. Coalescing returns at most
    // two spares and retires two slots per spare. Only duplicates need to
    // move in the bin list when a slot crosses the index boundary.
    void Allocator::resizeIndex(uint32 target)
    {
        ASSERT((target > m_indexed ? target - m_indexed : m_indexed - target) <= 4);
        while (m_indexed < target)
        {
            NodeIndex idx = static_cast<NodeIndex>(m_indexed++);
            Node& node = m_nodes[idx];
            if (!node.isFree(idx)) continue;
            NodeIndex& head = m_exact->head(node.dataSize);
            if (head != Node::unused && node.next != head)
            {
                Bin& bin = m_bins[SmallFloat::uintToFloatRoundDown(node.dataSize)];
                detachFromBin(idx, bin);
                linkBefore(idx, bin, head);
            }
            head = idx;
        }
        while (m_indexed > target)
        {
            NodeIndex idx = static_cast<NodeIndex>(--m_indexed);
            Node& node = m_nodes[idx];
            if (node.isFree(idx) && removeFromIndex(idx))
            {
                Bin& bin = m_bins[SmallFloat::uintToFloatRoundDown(node.dataSize)];
                detachFromBin(idx, bin);
                linkBefore(idx, bin, bin.head);
            }
        }
    }

    Allocation Allocator::allocate(uint32 size)
    {
        uint32 binIndex;
        NodeIndex nodeIndex;
        if (m_freeHead == Node::unused) [[unlikely]]
        {
            if (!m_exact || size > m_size) return {};
            binIndex = SmallFloat::uintToFloatRoundDown(size);
            nodeIndex = m_bins[binIndex].head;
            if (nodeIndex == Node::unused) return {};
            if (m_nodes[nodeIndex].dataSize != size)
            {
                nodeIndex = m_exact->find(size);
                if (nodeIndex == Node::unused) return {};
            }
        }
        else
        {
            // Rounding up guarantees every node in the chosen bin is large enough.
            uint32 minBin = SmallFloat::uintToFloatRoundUp(size);
            uint32 top = minBin >> TOP_BINS_INDEX_SHIFT;
            uint32 leaf = findLowestSetBitAfter(m_usedBins[top], minBin & LEAF_BINS_INDEX_MASK);
            if (leaf == Allocation::NO_SPACE)
            {
                top = findLowestSetBitAfter(m_usedBinsTop, top + 1);
                if (top == Allocation::NO_SPACE) return {};
                leaf = tzcnt_nonzero(m_usedBins[top]);
            }
            binIndex = (top << TOP_BINS_INDEX_SHIFT) | leaf;
            nodeIndex = m_bins[binIndex].head;
        }

        unlinkNode(nodeIndex, binIndex);
        m_freeStorage -= size;
#ifdef DEBUG_VERBOSE
        printf("Free storage: %u (-%u) (allocate)\n", m_freeStorage, size);
#endif
        Node& node = m_nodes[nodeIndex];
        uint32 remainder = node.dataSize - size;
        node.dataSize = size;
        node.prev = node.next = nodeIndex;
        if (remainder > 0)
        {
            ASSERT(m_freeHead != Node::unused);
            NodeIndex newNodeIndex = m_freeHead;
            m_freeHead = m_nodes[newNodeIndex].next;
            insertNodeIntoBin(newNodeIndex, remainder, node.dataOffset + size);

            // Link nodes next to each other so that we can merge them later if both are free
            // And update the old next neighbor to point to the new node (in middle)
            if (node.neighborNext != Node::unused) m_nodes[node.neighborNext].neighborPrev = newNodeIndex;
            m_nodes[newNodeIndex].neighborPrev = nodeIndex;
            m_nodes[newNodeIndex].neighborNext = node.neighborNext;
            node.neighborNext = newNodeIndex;
            --m_spare;
            if (4ull * m_spare < m_maxAllocs - m_indexed) resizeIndex(m_maxAllocs - 4 * m_spare);
        }
        
        return {.offset = node.dataOffset, .metadata = nodeIndex};
    }
    
    void Allocator::free(Allocation allocation)
    {
        ASSERT(allocation.metadata != Allocation::NO_METADATA);
        if (!m_nodes || allocation.metadata == Allocation::NO_METADATA || allocation.metadata >= m_maxAllocs) return;
        
        NodeIndex nodeIndex = allocation.metadata;
        Node& node = m_nodes[nodeIndex];
        
        // Double delete check
        ASSERT(node.isUsed(nodeIndex));
        if (!node.isUsed(nodeIndex)) return;
        
        // Merge with neighbors...
        uint32 offset = node.dataOffset;
        uint32 size = node.dataSize;
        m_freeStorage += size;
#ifdef DEBUG_VERBOSE
        printf("Free storage: %u (+%u) (free)\n", m_freeStorage, size);
#endif
        
        if ((node.neighborPrev != Node::unused) && m_nodes[node.neighborPrev].isFree(node.neighborPrev))
        {
            // Previous (contiguous) free node: Change offset to previous node offset. Sum sizes
            Node& prevNode = m_nodes[node.neighborPrev];
            offset = prevNode.dataOffset;
            size += prevNode.dataSize;
            
            ASSERT(prevNode.neighborNext == nodeIndex);
            releaseNode(node.neighborPrev);
            node.neighborPrev = prevNode.neighborPrev;
        }
        
        if ((node.neighborNext != Node::unused) && m_nodes[node.neighborNext].isFree(node.neighborNext))
        {
            // Next (contiguous) free node: Offset remains the same. Sum sizes.
            Node& nextNode = m_nodes[node.neighborNext];
            size += nextNode.dataSize;
            
            ASSERT(nextNode.neighborPrev == nodeIndex);
            releaseNode(node.neighborNext);
            node.neighborNext = nextNode.neighborNext;
        }

        NodeIndex neighborNext = node.neighborNext;
        NodeIndex neighborPrev = node.neighborPrev;
        
        if (m_indexed && m_spare > (m_maxAllocs - m_indexed) / 2)
            resizeIndex(m_spare > m_maxAllocs / 2 ? 0 : m_maxAllocs - 2 * m_spare);
        insertNodeIntoBin(nodeIndex, size, offset);
        node.neighborNext = neighborNext;
        node.neighborPrev = neighborPrev;
        if (neighborNext != Node::unused) m_nodes[neighborNext].neighborPrev = nodeIndex;
        if (neighborPrev != Node::unused) m_nodes[neighborPrev].neighborNext = nodeIndex;
    }

    void Allocator::insertNodeIntoBin(NodeIndex nodeIndex, uint32 size, uint32 dataOffset)
    {
        uint32 binIndex = SmallFloat::uintToFloatRoundDown(size);
        Bin& bin = m_bins[binIndex];
        if (bin.count++ == 0)
        {
            uint32 top = binIndex >> TOP_BINS_INDEX_SHIFT;
            m_usedBins[top] |= static_cast<uint8>(1u << (binIndex & LEAF_BINS_INDEX_MASK));
            m_usedBinsTop |= 1u << top;
        }

        Node& node = m_nodes[nodeIndex];
        node.dataOffset = dataOffset;
        node.dataSize = size;
        NodeIndex next = bin.head;
        if (nodeIndex < m_indexed) [[unlikely]]
        {
            NodeIndex& head = m_exact->head(size);
            if (head != Node::unused) next = head;
            head = nodeIndex;
        }
        linkBefore(nodeIndex, bin, next);
    }

    // Indexed nodes of the same size form a contiguous group in the bin.
    // Return true if the retiring node would leave a gap inside that group.
    bool Allocator::removeFromIndex(NodeIndex idx)
    {
        const Node& node = m_nodes[idx];
        bool same = node.next < m_indexed && m_nodes[node.next].dataSize == node.dataSize;
        bool wasHead = m_exact->removeHead(node.dataSize, idx, same ? node.next : Node::unused);
        return same && !wasHead;
    }

    void Allocator::linkBefore(NodeIndex idx, Bin& bin, NodeIndex next)
    {
        Node& node = m_nodes[idx];
        NodeIndex prev = next == bin.head ? Node::unused : m_nodes[next].prev;
        node.prev = prev;
        node.next = next;
        if (prev == Node::unused) bin.head = idx;
        else m_nodes[prev].next = idx;
        if (next != Node::unused) m_nodes[next].prev = idx;
    }

    void Allocator::detachFromBin(NodeIndex idx, Bin& bin)
    {
        Node& node = m_nodes[idx];
        NodeIndex next = node.next;
        // The index, if active, is updated by the caller.
        if (node.prev == Node::unused) bin.head = next;
        else m_nodes[node.prev].next = next;
        if (next != Node::unused) m_nodes[next].prev = node.prev;
    }

    void Allocator::unlinkNode(NodeIndex nodeIndex, uint32 binIndex)
    {
        if (nodeIndex < m_indexed) [[unlikely]] removeFromIndex(nodeIndex);
        detachFromBin(nodeIndex, m_bins[binIndex]);
        if (--m_bins[binIndex].count == 0)
        {
            uint32 top = binIndex >> TOP_BINS_INDEX_SHIFT;
            m_usedBins[top] &= static_cast<uint8>(~(1u << (binIndex & LEAF_BINS_INDEX_MASK)));
            if (m_usedBins[top] == 0) m_usedBinsTop &= ~(1u << top);
        }
    }

    void Allocator::releaseNode(NodeIndex nodeIndex)
    {
        Node& node = m_nodes[nodeIndex];
        unlinkNode(nodeIndex, SmallFloat::uintToFloatRoundDown(node.dataSize));
        ++m_spare;
        node.prev = nodeIndex;
        node.next = m_freeHead;
        m_freeHead = nodeIndex;
    }

    uint32 Allocator::allocationSize(Allocation allocation) const
    {
        if (!m_nodes || allocation.metadata == Allocation::NO_METADATA || allocation.metadata >= m_maxAllocs) return 0;
        if (!m_nodes[allocation.metadata].isUsed(allocation.metadata)) return 0;

        return m_nodes[allocation.metadata].dataSize;
    }

    StorageReport Allocator::storageReport() const
    {
        uint32 largestFreeRegion = 0;
        if (m_usedBinsTop)
        {
            uint32 top = 31 - lzcnt_nonzero(m_usedBinsTop);
            uint32 leaf = 31 - lzcnt_nonzero(m_usedBins[top]);
            largestFreeRegion = SmallFloat::floatToUint((top << TOP_BINS_INDEX_SHIFT) | leaf);
            ASSERT(m_freeStorage >= largestFreeRegion);
        }
        return {.totalFreeSpace = m_freeStorage, .largestFreeRegion = largestFreeRegion};
    }

    StorageReportFull Allocator::storageReportFull() const
    {
        StorageReportFull report;
        for (uint32 i = 0; i < NUM_LEAF_BINS; i++)
        {
            report.freeRegions[i] = { .size = SmallFloat::floatToUint(i), .count = m_bins[i].count };
        }
        return report;
    }
}
