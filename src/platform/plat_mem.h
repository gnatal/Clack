#ifndef CLACK_PLATFORM_PLAT_MEM_H
#define CLACK_PLATFORM_PLAT_MEM_H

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

void plat_mem_query(PlatMemStats *out);

bool plat_proc_cpu_ns(uint64_t *out_cpu_ns);

bool plat_mem_parse_smaps_rollup(const char *text, uint64_t *out_private_bytes);

#endif
