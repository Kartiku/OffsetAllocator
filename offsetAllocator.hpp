#pragma once
// (C) Sebastian Aaltonen 2023
// MIT License (see file: LICENSE)
#include <cstddef>
#include <cstdint>

//#define USE_16_BIT_NODE_INDICES

namespace OffsetAllocator
{
    typedef unsigned char uint8;
    typedef unsigned short uint16;
    typedef unsigned int uint32;

    // 16-bit node indices reduce metadata storage. Offsets remain 32-bit.
#ifdef USE_16_BIT_NODE_INDICES
    typedef uint16 NodeIndex;
#else
    typedef uint32 NodeIndex;
#endif

    static constexpr uint32 NUM_TOP_BINS = 32;
    static constexpr uint32 BINS_PER_LEAF = 8;
    static constexpr uint32 TOP_BINS_INDEX_SHIFT = 3;
    static constexpr uint32 LEAF_BINS_INDEX_MASK = 0x7;
    static constexpr uint32 NUM_LEAF_BINS = NUM_TOP_BINS * BINS_PER_LEAF;
    static constexpr uint32 NUM_USED_BINS = 240;

    struct Allocation
    {
        static constexpr uint32 NO_SPACE = 0xffffffff;
        static constexpr NodeIndex NO_METADATA = static_cast<NodeIndex>(~NodeIndex(0));

        uint32 offset = NO_SPACE;
        NodeIndex metadata = NO_METADATA; // internal: node index
    };

    struct StorageReport
    {
        uint32 totalFreeSpace;    // Includes regions that can only be reused whole.
        uint32 largestFreeRegion; // Lower bound rounded down to a bin size.
    };

    struct StorageReportFull
    {
        struct Region
        {
            uint32 size;
            uint32 count;
        };

        Region freeRegions[NUM_LEAF_BINS];
    };

    class Allocator
    {
    public:
        // maxAllocs is clamped to the number of non-sentinel node indices.
#ifdef USE_16_BIT_NODE_INDICES
        Allocator(uint32 size, uint32 maxAllocs = 65535);
#else
        Allocator(uint32 size, uint32 maxAllocs = 128 * 1024);
#endif
        Allocator(const Allocator&) = delete;
        Allocator& operator=(const Allocator&) = delete;
        Allocator(Allocator &&other) noexcept;
        Allocator& operator=(Allocator &&other) noexcept;
        ~Allocator();
        void reset();

        Allocation allocate(uint32 size);
        void free(Allocation allocation);

        uint32 allocationSize(Allocation allocation) const;
        StorageReport storageReport() const;
        StorageReportFull storageReportFull() const;

    private:
        struct Node
        {
            static constexpr NodeIndex unused = Allocation::NO_METADATA;

            uint32 dataOffset = 0;
            uint32 dataSize = 0;
            NodeIndex prev = unused;
            NodeIndex next = unused; // Bin list or unused node stack
            NodeIndex neighborPrev = unused;
            NodeIndex neighborNext = unused;
            // A real list link never points to itself. Spare nodes have a
            // self prev and a stack next. Live nodes have two self links.
            bool isFree(NodeIndex idx) const { return prev != idx; }
            bool isUsed(NodeIndex idx) const { return next == idx; }
        };

        struct ExactGroup
        {
            uint8 ctrl[16];
            NodeIndex slots[16];
        };

        ExactGroup* exactGroups() const
        {
            return reinterpret_cast<ExactGroup*>(m_nodes + m_maxAllocs);
        }
        uint32 hashGroup(uint32 h) const;
        NodeIndex exactInsertHead(uint32 size, NodeIndex idx);
        bool exactRemoveHead(uint32 size, NodeIndex idx, NodeIndex replacement);
        NodeIndex exactTake(uint32 size);
        void buildExactIndex();
        bool removeFromIndex(NodeIndex idx);
        Allocation allocateExact(uint32 size);
        void insertNodeFast(NodeIndex nodeIndex, uint32 size, uint32 dataOffset);
        void insertNodeIndexed(NodeIndex nodeIndex, uint32 size, uint32 dataOffset);
        void unlinkNodeSlow(NodeIndex nodeIndex, uint32 binIndex);
        void releaseNode(NodeIndex nodeIndex);
        void linkBefore(NodeIndex idx, uint32 binIndex, NodeIndex next);
        void detachFromBin(NodeIndex idx, uint32 binIndex);

        // Bytes 0..63: hottest fields packed into a single 64-byte cache line.
        Node* m_nodes;
        uint64_t m_usedBins[4];
        uint32 m_usedWords;
        uint32 m_freeStorage;
        uint32 m_spare;
        uint32 m_maxAllocs;
        NodeIndex m_freeHead;
        uint8 m_exactActive;
        // Cooler control fields.
        uint32 m_shrinkSpare;
        uint32 m_size;
        uint32 m_numGroups;
        uint32 m_hashSalt;
        NodeIndex m_binHeads[NUM_USED_BINS];
    };
}
