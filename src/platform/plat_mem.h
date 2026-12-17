#ifndef CLACK_PLATFORM_PLAT_MEM_H
#define CLACK_PLATFORM_PLAT_MEM_H

// Process memory figures for the Part 22 benchmarks (--bench-startup).
//
// The numbers mean different things per OS, so each is named for what it
// measures rather than for an OS API:
//   rss_bytes          Resident pages, shared ones included (fonts, GPU
//                      driver and system libraries inflate it).
//   footprint_bytes    What the OS charges this process for: macOS
//                      phys_footprint, Linux Private_Dirty + swap from
//                      /proc/self/smaps_rollup, Windows PrivateUsage
//                      (private bytes).
//   heap_in_use_bytes  Bytes handed out by malloc and not yet freed (macOS
//                      malloc zones, glibc mallinfo2, Windows CRT heap walk).
//                      Counts calloc'd pages never touched, so it overstates
//                      what is resident.
//   heap_dirty_bytes   Dirty (written) plus swapped pages of the malloc heap:
//                      macOS sums the MALLOC_* VM regions like vmmap does;
//                      Linux and Windows have no per-heap figure and report
//                      the private dirty footprint instead. This is the
//                      "CPU heap" of the Part 22 target: it excludes GPU
//                      memory, IOSurfaces and mapped files.
// A figure the platform cannot report is 0 and its has_* flag is false.

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t rss_bytes;
    uint64_t footprint_bytes;
    uint64_t heap_in_use_bytes;
    uint64_t heap_dirty_bytes;
    bool has_rss;
    bool has_footprint;
    bool has_heap;
    bool has_heap_dirty;
} PlatMemStats;

// Fills *out (zeroed first). Never fails outright: unknown figures stay 0.
void plat_mem_query(PlatMemStats *out);

// Parses the "Private_Dirty:" and "Swap:" lines of a Linux smaps_rollup
// text into bytes. Pure; exposed for tests on every OS. Returns false when
// neither line is present.
bool plat_mem_parse_smaps_rollup(const char *text, uint64_t *out_private_bytes);

#endif
