#pragma once
// (C) Sebastian Aaltonen 2023
// MIT License (see file: LICENSE)
#include <memory>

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
        struct Bin;
        void insertNodeIntoBin(NodeIndex nodeIndex, uint32 size, uint32 dataOffset);
        void unlinkNode(NodeIndex nodeIndex, uint32 binIndex);
        void releaseNode(NodeIndex nodeIndex);
        void linkBefore(NodeIndex idx, Bin& bin, NodeIndex next);
        bool removeFromIndex(NodeIndex idx);
        void detachFromBin(NodeIndex idx, Bin& bin);
        void resizeIndex(uint32 target);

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
    
        uint32 m_size;
        uint32 m_maxAllocs;
        uint32 m_freeStorage;

        uint32 m_usedBinsTop;
        uint8 m_usedBins[NUM_TOP_BINS];
        struct Bin
        {
            NodeIndex head = Node::unused;
            NodeIndex count = 0;
        };
        Bin m_bins[NUM_LEAF_BINS];
                
        std::unique_ptr<Node[]> m_nodes;
        NodeIndex m_freeHead;
        uint32 m_spare;
        uint32 m_indexed;
        struct SizeIndex;
        std::unique_ptr<SizeIndex> m_exact;
    };
}
