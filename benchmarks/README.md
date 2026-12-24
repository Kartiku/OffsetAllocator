# OffsetAllocator benchmark

This suite compares three builds across both 32-bit and 16-bit `NodeIndex` modes:

- `original`: commit `3610a7377088b1e8c8f1525f458c96038a4e6fc0`
- `compact`: commit `3781e93826f0a521aae99829af8b377adfe14af9` (4-level paged radix index)
- `current`: working copy (240-bin `uint64_t[4]` + word-summary bitmap, cache-line-0 object layout, in-place split/coalesce, single-allocation interleaved 16-slot SIMD SwissTable with lazy-with-hysteresis activation)

## Summary

- **Memory (11/11 scenarios, both 32-bit and 16-bit)**: `current` strictly beats both `original` and `compact` on `heap_bytes`, `object_bytes`, `total_bytes`, and `heap_allocs` (**1** allocation vs 2 in `original` and 5 in `compact`).
  - 32-bit `object_bytes`: **1,040 B** vs 1,096 B (`original`, −5.1%) vs 2,128 B (`compact`, −51.1%).
  - 16-bit `object_bytes`: **560 B** vs 584 B (`original`, −4.1%) vs 1,104 B (`compact`, −49.3%).
  - 32-bit `heap_bytes`: **−9.4% to −24.6%** vs `original` (e.g., default 128 MiB / 131,072 slots: **3,268,688 B** vs 4,194,304 B).
  - 16-bit `heap_bytes`: **−13.6% to −26.9%** vs `original`.
- **32-bit timing (21 samples)**: `current` beats `original` on **24/26 shared rows** (with `oom_reject` at 3.24 vs 3.20 ns and `shallow serial_pair` at 22.82 vs 22.77 ns).
  - On `linear*` workloads: **−24.2% to −44.8%** vs `original`.
  - On `mixed` / `high_occ_mixed`: **−6.8% to −11.5%** vs `original`, **−14.8% to −61.4%** vs `compact`.
  - On `distinct`: **−7.9% / −38.9% / −10.6%** vs `original`, **−67.1% / −21.0% / −69.5%** vs `compact`.
  - On steady-state `exhausted` exact fits: **7.69 / 5.89 / 14.93 ns** vs `compact` **27.88 / 26.56 / 36.62 ns**.
- **Tradeoff — lazy vs incremental indexing**: `current` activates the SwissTable lazily on the first non-head exact-fit miss at `m_spare == 0` and deactivates with hysteresis when `m_spare > max(16, maxAllocs / 16)`. That yields zero indexing overhead during normal allocation and amortized O(1) under `0 <-> 1` spare oscillation, at the cost of a one-time O(free regions) build on that first miss (reflected in `distinct_full allocate` 38.21 vs 29.49 ns and `duplicate_full allocate` 29.41 vs 17.92 ns). During our tuning sweep, a bounded incremental variant (`OA_GROW_RATE=128`, no build spike) scored 24.76 / 17.10 / 28.82 ns on `distinct_full`, 16.26 / 17.62 / 28.76 ns on `duplicate_full`, and 17.31 / 11.56 / 31.20 ns on `strided_full`, but regressed `distinct allocate` to 21.59 ns vs 11.45 ns (`original`).

## Metadata memory

### 32-bit `NodeIndex` (`sizeof(Allocator)`: original = 1,096 B, compact = 2,128 B, current = 1,040 B)

| Scenario | Pool bytes | Slots | Original | Compact | Current | Heap vs orig |
|---|---:|---:|---:|---:|---:|---:|
| tiny | 4,096 | 64 | 2,048 | 3,170 | 1,856 | -9.4% |
| linear | 1,048,576 | 8,196 | 262,272 | 230,198 | 204,464 | -22.0% |
| small_pool_many_slots | 65,536 | 16,384 | 524,288 | 400,200 | 395,216 | -24.6% |
| non_pow2_slots | 134,217,728 | 10,924 | 349,568 | 510,296 | 303,216 | -13.3% |
| mixed | 134,217,728 | 24,576 | 786,432 | 881,640 | 682,064 | -13.3% |
| gpu_256m | 268,435,456 | 65,535 | 2,097,120 | 1,981,990 | 1,695,800 | -19.1% |
| default | 134,217,728 | 131,072 | 4,194,304 | 3,437,544 | 3,268,688 | -22.1% |
| distinct | 2,281,709,568 | 49,156 | 1,572,992 | 2,211,796 | 1,364,144 | -13.3% |
| distinct_full | 2,281,709,568 | 32,768 | 1,048,576 | 1,687,380 | 909,392 | -13.3% |
| maximum | 4,294,967,295 | 131,072 | 4,194,304 | 4,762,786 | 3,637,328 | -13.3% |
| few_slots | 4,294,967,295 | 52 | 1,664 | 20,148 | 1,488 | -10.6% |

### 16-bit `NodeIndex` (`sizeof(Allocator)`: original = 584 B, compact = 1,104 B, current = 560 B)

| Scenario | Pool bytes | Slots | Original | Compact | Current | Heap vs orig |
|---|---:|---:|---:|---:|---:|---:|
| tiny | 4,096 | 64 | 1,408 | 2,402 | 1,216 | -13.6% |
| linear | 1,048,576 | 8,196 | 180,312 | 158,830 | 135,792 | -24.7% |
| small_pool_many_slots | 65,536 | 16,384 | 360,448 | 267,672 | 263,344 | -26.9% |
| non_pow2_slots | 134,217,728 | 10,924 | 240,328 | 379,208 | 199,408 | -17.0% |
| mixed | 134,217,728 | 24,576 | 540,672 | 619,488 | 448,560 | -17.0% |
| gpu_256m | 268,435,456 | 65,535 | 1,441,770 | 1,365,022 | 1,122,336 | -22.2% |
| default | 134,217,728 | 65,535 | 1,441,770 | 1,274,832 | 1,122,336 | -22.2% |
| distinct | 2,281,709,568 | 49,156 | 1,081,432 | 1,621,924 | 897,136 | -17.0% |
| distinct_full | 2,281,709,568 | 32,768 | 720,896 | 1,294,164 | 598,064 | -17.0% |
| maximum | 4,294,967,295 | 65,535 | 1,441,770 | 2,186,306 | 1,196,064 | -17.0% |
| few_slots | 4,294,967,295 | 52 | 1,144 | 19,524 | 976 | -14.7% |

`allocatorMemory.cpp` verifies that both normal allocation/free pairs and exhausted (`m_spare == 0`) exact-fit refill/coalesce cycles perform zero additional heap allocations and zero additional bytes requested.

## Timing results (32-bit, 21 samples)

Median nanoseconds per operation on Windows x64, Clang 23.1.3, `-std=c++20 -O3 -march=native -DNDEBUG`, pinned to CPU 4, rotated launch order, 1 warm-up discarded. Brackets show `[Q1, Q3]`. Negative percentages mean `current` is faster.

| Workload | Operation | Original | Compact | Current [Q1, Q3] | vs Original | vs Compact |
|---|---|---:|---:|---:|---:|---:|
| deep | allocate | 10.92 | 13.95 | 9.21 [8.85, 10.89] | -15.7% | -34.0% |
| deep | free | 12.01 | 14.08 | 11.04 [10.91, 11.32] | -8.1% | -21.5% |
| deep | serial_pair | 23.14 | 24.70 | 22.77 [22.68, 23.09] | -1.6% | -7.8% |
| distinct | allocate | 12.06 | 33.75 | 11.11 [10.85, 11.56] | -7.9% | -67.1% |
| distinct | free | 14.20 | 10.97 | 8.67 [8.42, 10.39] | -38.9% | -21.0% |
| distinct | merge_both | 10.41 | 30.54 | 9.31 [9.18, 9.65] | -10.6% | -69.5% |
| distinct_full | allocate | — | 29.49 | 38.21 [37.35, 39.79] | — | +29.6% |
| distinct_full | free | — | 18.28 | 8.48 [8.37, 8.92] | — | -53.6% |
| distinct_full | merge_both | — | 46.27 | 14.75 [14.49, 15.12] | — | -68.1% |
| duplicate_full | allocate | — | 17.92 | 29.41 [28.42, 30.90] | — | +64.1% |
| duplicate_full | free | — | 18.44 | 8.50 [8.32, 8.96] | — | -53.9% |
| duplicate_full | merge_both | — | 38.49 | 14.52 [14.21, 15.83] | — | -62.3% |
| equal | allocate | 11.72 | 10.20 | 10.88 [10.58, 11.22] | -7.2% | +6.6% |
| equal | free | 21.10 | 12.55 | 11.98 [9.22, 16.64] | -43.2% | -4.6% |
| equal | merge_both | 10.39 | 12.37 | 9.26 [9.15, 9.42] | -10.8% | -25.1% |
| exhausted | allocate | — | 27.88 | 7.69 [7.45, 8.15] | — | -72.4% |
| exhausted | free | — | 26.56 | 5.89 [5.78, 6.07] | — | -77.8% |
| exhausted | serial_pair | — | 36.62 | 14.93 [14.82, 14.99] | — | -59.2% |
| high_occ_mixed | allocate | 11.58 | 27.98 | 10.79 [10.68, 11.08] | -6.8% | -61.4% |
| high_occ_mixed | free | 19.58 | 34.32 | 18.12 [17.86, 18.49] | -7.5% | -47.2% |
| linear | allocate | 11.26 | 10.78 | 7.63 [7.50, 8.08] | -32.2% | -29.2% |
| linear | free | 8.10 | 11.58 | 4.50 [4.39, 4.61] | -44.5% | -61.2% |
| linear_fifo | allocate | 10.68 | 12.05 | 7.74 [7.57, 8.10] | -27.5% | -35.8% |
| linear_fifo | free | 7.84 | 13.65 | 4.33 [4.22, 4.48] | -44.8% | -68.3% |
| linear_random | allocate | 10.07 | 12.68 | 7.63 [7.55, 7.73] | -24.2% | -39.8% |
| linear_random | free | 18.61 | 28.22 | 16.03 [15.78, 16.29] | -13.9% | -43.2% |
| mixed | allocate | 11.78 | 13.97 | 10.43 [10.38, 10.57] | -11.5% | -25.4% |
| mixed | free | 18.73 | 19.94 | 16.99 [16.74, 17.30] | -9.3% | -14.8% |
| oom_reject | allocate_fail | 3.20 | 3.23 | 3.24 [3.21, 3.25] | +1.2% | +0.4% |
| realistic_gpu | allocate | 11.93 | 13.27 | 11.68 [11.58, 11.71] | -2.1% | -12.0% |
| realistic_gpu | free | 14.41 | 15.67 | 13.96 [13.89, 14.18] | -3.1% | -10.9% |
| shallow | allocate | 11.53 | 13.89 | 9.20 [9.02, 9.64] | -20.2% | -33.8% |
| shallow | free | 12.87 | 14.25 | 11.23 [11.14, 11.46] | -12.8% | -21.2% |
| shallow | serial_pair | 22.77 | 25.04 | 22.82 [22.47, 23.07] | +0.2% | -8.9% |
| strided_full | allocate | — | 38.21 | 23.95 [23.51, 25.47] | — | -37.3% |
| strided_full | free | — | 14.10 | 6.17 [6.06, 6.42] | — | -56.3% |
| strided_full | merge_both | — | 69.39 | 17.22 [17.04, 17.51] | — | -75.2% |

## Timing results (16-bit, 15 samples)

| Workload | Operation | Original | Compact | Current | vs Original |
|---|---|---:|---:|---:|---:|
| deep | allocate | 10.66 | 13.24 | 10.11 | -5.2% |
| deep | free | 10.41 | 13.84 | 11.26 | +8.2% |
| deep | serial_pair | 24.51 | 27.33 | 25.07 | +2.3% |
| distinct | allocate | 11.15 | 34.18 | 10.90 | -2.2% |
| distinct | free | 11.99 | 10.42 | 7.91 | -34.1% |
| distinct | merge_both | 10.98 | 32.83 | 10.93 | -0.4% |
| distinct_full | allocate | — | 26.86 | 32.90 | — |
| distinct_full | free | — | 16.40 | 8.01 | — |
| distinct_full | merge_both | — | 48.91 | 15.90 | — |
| duplicate_full | allocate | — | 17.21 | 27.50 | — |
| duplicate_full | free | — | 16.47 | 8.31 | — |
| duplicate_full | merge_both | — | 37.54 | 15.35 | — |
| equal | allocate | 8.26 | 8.26 | 8.12 | -1.7% |
| equal | free | 12.77 | 10.43 | 7.94 | -37.9% |
| equal | merge_both | 10.98 | 14.09 | 10.70 | -2.6% |
| exhausted | allocate | — | 27.89 | 9.00 | — |
| exhausted | free | — | 26.24 | 6.09 | — |
| exhausted | serial_pair | — | 40.41 | 18.21 | — |
| high_occ_mixed | allocate | 11.36 | 28.28 | 11.36 | +0.1% |
| high_occ_mixed | free | 17.33 | 32.76 | 16.42 | -5.3% |
| linear | allocate | 9.98 | 11.85 | 9.07 | -9.2% |
| linear | free | 8.40 | 12.41 | 4.45 | -47.0% |
| linear_fifo | allocate | 9.94 | 13.35 | 9.03 | -9.2% |
| linear_fifo | free | 8.65 | 15.04 | 4.78 | -44.8% |
| linear_random | allocate | 9.68 | 13.96 | 9.26 | -4.4% |
| linear_random | free | 17.85 | 28.40 | 16.35 | -8.4% |
| mixed | allocate | 11.68 | 14.39 | 11.14 | -4.6% |
| mixed | free | 17.30 | 20.09 | 16.14 | -6.7% |
| oom_reject | allocate_fail | 2.79 | 3.24 | 3.20 | +14.7% |
| realistic_gpu | allocate | 11.38 | 13.42 | 11.56 | +1.6% |
| realistic_gpu | free | 14.35 | 15.68 | 14.02 | -2.3% |
| shallow | allocate | 10.72 | 13.42 | 10.29 | -4.1% |
| shallow | free | 10.66 | 14.16 | 11.85 | +11.2% |
| shallow | serial_pair | 24.66 | 27.48 | 25.28 | +2.5% |
| strided_full | allocate | — | 33.70 | 23.32 | — |
| strided_full | free | — | 13.77 | 5.73 | — |
| strided_full | merge_both | — | 64.43 | 18.19 | — |

## Workloads

- **linear / linear_fifo / linear_random**: 8,192 contiguous 64-byte blocks in a 1 MiB pool (`8,196` slots), freed in LIFO, FIFO, and deterministic shuffled orders.
- **mixed**: 8,192 live allocations in a 128 MiB pool (`24,576` slots), replacing 512 random slots per round × 256 rounds, sizes 16..8,192 B (multiples of 16).
- **realistic_gpu**: 4,096 live allocations in a 2 GiB pool (`16,384` slots), log-uniform 256-byte-aligned sizes spanning 256 B to ~4 MiB, replacing 512 random slots per round × 256 rounds.
- **high_occ_mixed**: 11,000 live allocations in a 128 MiB pool (`16,384` slots), replacing 512 random slots per round × 256 rounds, sizes 16..4,096 B (multiples of 16).
- **oom_reject**: fragmented pool near capacity repeatedly rejecting oversized requests (`NO_SPACE`).
- **equal / distinct**: alternating holes and 1-byte guards (`32,768` equal 64 B holes in 32-bit / `16,384` in 16-bit; `16,384` distinct sizes in `[131072, 147456)`). Shuffled free, refill at bin floor, then alternating-guard two-sided merges.
- **distinct_full / duplicate_full / strided_full**: exact-fit only (`m_spare == 0`) with 16,384 distinct sizes, 64 distinct × 256 copies, and 4,096 strided (`4096 + i * 256`) sizes respectively. Shuffled exact-size refill and two-sided merges.
- **shallow / deep / exhausted**: 24 guarded background holes and a `3B` (or `B` when exhausted) tail, testing `2B` split/merge (or `B` exact fit) across 64 pools and a single dependent `serial_pair` stream.

## Reproduce

### Multi-version comparison (`run.ps1`)

```powershell
./benchmarks/run.ps1 -Memory -Bits 32 -Versions original,compact,current | Set-Content -Encoding utf8NoBOM memory32.csv
./benchmarks/run.ps1 -Memory -Bits 16 -Versions original,compact,current | Set-Content -Encoding utf8NoBOM memory16.csv
./benchmarks/run.ps1 -Samples 21 -Cpu 4 -Bits 32 -Versions original,compact,current | Set-Content -Encoding utf8NoBOM timings32.csv
./benchmarks/run.ps1 -Samples 15 -Cpu 4 -Bits 16 -Versions original,compact,current | Set-Content -Encoding utf8NoBOM timings16.csv
```

`-Versions` also accepts `tree` and `paged` when the corresponding Git objects or snapshots are available.

### Standalone single-build run (CMake)

```powershell
cmake -S . -B build
cmake --build build --config Release

# Timing benchmarks (pass `exact` to include exhausted/exact-fit workloads)
./build/Release/offsetAllocatorBench.exe exact
./build/Release/offsetAllocatorBench16.exe exact

# Heap-metadata benchmarks (pass `exact` to also check zero heap allocs at 0 spares)
./build/Release/offsetAllocatorMemory.exe exact
./build/Release/offsetAllocatorMemory16.exe exact
```

On Windows, passing a numeric CPU index before `exact` (e.g., `offsetAllocatorBench.exe 4 exact`, as `run.ps1` does) verifies that the process is pinned to that CPU. Passing `exact` directly runs without requiring affinity pinning.
