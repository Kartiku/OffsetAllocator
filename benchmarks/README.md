# OffsetAllocator benchmark

The compact allocator reduced heap metadata by **41.2%** for a 128 MiB pool with the default slot count and by **57.9%** for the maximum 32-bit pool. Mixed allocation took 0.80 ns longer and mixed free took 0.72 ns less than the previous paged version.

The largest tradeoff appears when a bin contains thousands of distinct sizes. In that test, compact allocation took 32.77 ns versus 23.95 ns for the previous paged version. A two-sided merge took 30.16 ns versus 20.34 ns. With no spare slots, the same merge took 44.72 ns versus 28.53 ns.

## Metadata memory

The table shows MiB requested from the heap during construction. A separate executable counts calls to global C++ allocation operators. These figures exclude heap bookkeeping, process overhead, and the allocator object itself. The object occupies 1,096 bytes in the original, 2,112 in the tree, and 2,128 in each paged version. Exact byte counts are available from the memory benchmark.

| Pool | Slots | Original | Tree | Previous paged | Compact | Heap saved vs paged |
|---|---:|---:|---:|---:|---:|---:|
| 1 MiB | 8,196 | 0.250 | 0.250 | 0.377 | 0.220 | 41.7% |
| 128 MiB mixed | 24,576 | 0.750 | 0.750 | 1.920 | 0.841 | 56.2% |
| 128 MiB default | 131,072 | 4.000 | 4.000 | 5.576 | 3.278 | 41.2% |
| Distinct holes | 49,156 | 1.500 | 1.500 | 6.219 | 2.109 | 66.1% |
| Distinct, no spare slots | 32,768 | 1.000 | 1.000 | 5.657 | 1.609 | 71.6% |
| 4 GiB minus 1 byte | 131,072 | 4.000 | 4.000 | 10.785 | 4.542 | 57.9% |
| 4 GiB minus 1 byte | 52 | 0.002 | 0.002 | 0.303 | 0.019 | 93.7% |

The measurements use 32-bit node indices. The compact version uses 24 bytes per node, down from 28 bytes plus 8 bytes of separate links in the paged version. With 16-bit indices these values are 16 bytes and 20 plus 4 bytes respectively. Exact-size groups reuse existing bin links. A sparse directory uses 16-bit page IDs and four full-width node indices per leaf. The number of pages depends on both pool size and slot count.

The maximum page count follows from the total size of free regions. For k distinct size prefixes of width W, even the smallest possible set needs at least W × k × (k − 1) / 2 units. The number of prefixes also cannot exceed the number of free regions. Reserving pages using these bounds keeps heap allocation out of `allocate` and `free`. The memory benchmark checks that 32 allocation/free pairs cause no additional heap requests.

## Timing results

Median nanoseconds per operation across 21 runs on an AMD Ryzen 9 5950X, Windows x64, Clang 23.1.3, 32-bit node indices. Brackets show the 25th and 75th percentiles across runs. Positive percentages indicate that the compact version took longer. Each sample averages many calls, so these are throughput measurements. They do not bound individual call latency.

| Workload | Operation | Original | Tree | Previous paged | Compact [Q1, Q3] | Time change vs paged |
|---|---|---:|---:|---:|---:|---:|
| Linear | Allocate | 9.83 | 10.58 | 9.96 | 10.32 [10.17, 10.35] | +3.6% |
| Linear | Free | 7.92 | 10.31 | 10.53 | 11.04 [11.02, 11.09] | +4.9% |
| Mixed | Allocate | 11.43 | 34.91 | 12.71 | 13.51 [13.47, 13.54] | +6.3% |
| Mixed | Free | 18.04 | 34.27 | 19.85 | 19.13 [19.03, 19.23] | -3.6% |
| Equal holes | Allocate | 10.32 | 11.06 | 10.62 | 9.74 [9.64, 9.90] | -8.3% |
| Equal holes | Free | 16.10 | 12.27 | 11.36 | 11.75 [11.47, 11.99] | +3.5% |
| Equal holes | Merge both sides | 10.26 | 13.89 | 12.63 | 12.17 [12.04, 12.21] | -3.6% |
| Distinct holes | Allocate | 11.40 | 67.20 | 23.95 | 32.77 [32.64, 32.93] | +36.8% |
| Distinct holes | Free | 13.21 | 39.38 | 10.28 | 10.16 [10.12, 10.33] | -1.2% |
| Distinct holes | Merge both sides | 10.23 | 137.32 | 20.34 | 30.16 [30.00, 30.34] | +48.2% |
| Distinct, no spare slots | Allocate | — | 52.56 | 25.33 | 27.91 [27.66, 28.10] | +10.2% |
| Distinct, no spare slots | Free | — | 39.70 | 23.23 | 17.25 [17.20, 17.47] | -25.7% |
| Distinct, no spare slots | Merge both sides | — | 139.67 | 28.53 | 44.72 [44.56, 44.88] | +56.7% |
| Shallow path | Allocate | 11.14 | 22.41 | 12.53 | 13.91 [13.73, 14.01] | +11.0% |
| Shallow path | Free | 12.17 | 25.34 | 14.12 | 14.00 [13.90, 14.27] | -0.8% |
| Shallow path | Serial pair | 22.84 | 38.95 | 24.93 | 24.51 [24.28, 24.94] | -1.7% |
| Deep path | Allocate | 10.69 | 55.48 | 12.48 | 12.91 [12.71, 13.09] | +3.4% |
| Deep path | Free | 12.34 | 58.59 | 13.97 | 12.96 [12.83, 13.08] | -7.2% |
| Deep path | Serial pair | 22.98 | 95.64 | 24.71 | 24.54 [24.42, 24.96] | -0.7% |
| Deep, no spare slots | Allocate | — | 42.38 | 23.47 | 27.39 [27.28, 27.65] | +16.7% |
| Deep, no spare slots | Free | — | 47.25 | 16.51 | 25.90 [25.63, 25.98] | +56.8% |
| Deep, no spare slots | Serial pair | — | 79.66 | 25.54 | 36.45 [36.35, 36.79] | +42.7% |

The original rejects all allocations at the node limit, so those cells are blank. In the compact implementation, the exact-size index uses at most three intermediate pages and one leaf after the directory. A split or merge adjusts at most four slots of index coverage. Neither operation scans a bin, including when all metadata is occupied.

## Workloads

- **Linear** allocates 8,192 contiguous 64-byte blocks, then frees them in reverse order.
- **Mixed** keeps 8,192 live allocations in a 128 MiB pool, replacing 512 random slots per batch. Sizes are uniform multiples of 16 from 16 to 8,192 bytes. Requests and slot choices are identical across builds. Placement can diverge.
- **Fragmentation** fills the pool with alternating blocks and one-byte guards, then frees the blocks in shuffled order. There is no free tail. The benchmark refills every hole at the bin floor, verifies all original offsets, restores the holes, then frees alternating guards to merge both sides. Equal holes are 64 bytes each. The distinct case uses every size from 131,072 to 147,455 once. A wider bin starts at 262,144 or above, where 16,384 different regions would exceed the 32-bit pool.
- **Distinct with no spare slots** uses the same layout with exactly 32,768 metadata slots. Refills request every original size once in shuffled order. This exercises the fully active index. Each returned size and the set of offsets are checked.
- **Path depth** uses 24 guarded background holes and a tail of 3B, where B is 2²⁷ bytes. A 2B allocation inserts a B remainder and freeing it removes that remainder. Consecutive sizes B+1 through B+24 produce 5 steps in the tree. Sizes B+2ⁱ in increasing order for i from 0 through 23 produce 24. A deeper successful path would need at least 26 distinct nodes in a bin of width at least 2²⁵, each at least 2²⁸ bytes, exceeding the pool. The exhausted variant uses a B tail and exactly 49 metadata slots. The allocation and free batches use 64 pools. A serial pair is one dependent allocation and free on a single pool.

## Reproduce

From the repository root in PowerShell 7 with Clang on Windows, run

```powershell
./benchmarks/run.ps1 -Samples 21 -Cpu 4 | Set-Content -Encoding utf8NoBOM timings.csv
./benchmarks/run.ps1 -Memory | Set-Content -Encoding utf8NoBOM memory.csv
```

- The four builds are the original commit `3610a73`, the tree (source and header blobs `051ffe4` and `95d2f7f`), the previous paged version (`d31da02` and `293d983`), and the compact working copy (`4336005` and `c6f04d8`). The CSV labels are `original`, `tree`, `paged`, and `current`, respectively.
- The script looks for baseline source copies in `benchmarks/snapshots/{original,tree,paged}` before reading Git objects. The benchmark archive includes those copies because the intermediate blobs may be absent in another clone.
- All builds use separate translation units, `-std=c++20 -O3 -march=native -DNDEBUG`, and no LTO. The script rotates launch order, discards one warm-up run per build, and checks processor affinity in each executable.
- The harness uses `steady_clock` around batches of calls. Each run measures 131,072 operations per row, or 65,536 for two-sided merges. Setup, request generation, sorting, and validation are outside the timed loops, except for accumulating an offset check in the serial pair. The CSV records nanoseconds per call or per pair.
