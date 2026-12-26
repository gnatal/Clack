#include "platform/plat_mem.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <malloc/malloc.h>
#include <sys/resource.h>
#elif defined(_WIN32)
#include <windows.h>
#include <malloc.h>
#include <psapi.h>
#elif defined(__linux__)
#include <malloc.h>
#include <sys/resource.h>
#else
#include <sys/resource.h>
#endif

#define PLAT_MEM_SMAPS_MAX_BYTES 4096u

static bool plat_mem_kb_after(const char *text, const char *key, uint64_t *out_kb) {
    size_t key_len = strlen(key);
    const char *line = text;
    while (line != NULL && *line != '\0') {
        if (strncmp(line, key, key_len) == 0) {
            errno = 0;
            char *end = NULL;
            unsigned long long kb = strtoull(line + key_len, &end, 10);
            if (errno != 0 || end == line + key_len) {
                return false;
            }
            *out_kb = (uint64_t)kb;
            return true;
        }
        line = strchr(line, '\n');
        if (line != NULL) {
            line++;
        }
    }
    return false;
}

bool plat_mem_parse_smaps_rollup(const char *text, uint64_t *out_private_bytes) {
    if (text == NULL || out_private_bytes == NULL) {
        return false;
    }
    uint64_t dirty_kb = 0;
    uint64_t swap_kb = 0;
    bool has_dirty = plat_mem_kb_after(text, "Private_Dirty:", &dirty_kb);
    bool has_swap = plat_mem_kb_after(text, "Swap:", &swap_kb);
    if (!has_dirty && !has_swap) {
        return false;
    }
    const uint64_t cap_kb = UINT64_C(1) << 40;
    if (dirty_kb > cap_kb || swap_kb > cap_kb) {
        return false;
    }
    *out_private_bytes = (dirty_kb + swap_kb) * 1024u;
    return true;
}

#if defined(__APPLE__)
static bool plat_mem_is_malloc_tag(unsigned int tag) {
    switch (tag) {
    case VM_MEMORY_MALLOC:
    case VM_MEMORY_MALLOC_SMALL:
    case VM_MEMORY_MALLOC_LARGE:
    case VM_MEMORY_MALLOC_HUGE:
    case VM_MEMORY_MALLOC_TINY:
    case VM_MEMORY_MALLOC_LARGE_REUSABLE:
    case VM_MEMORY_MALLOC_LARGE_REUSED:
    case VM_MEMORY_MALLOC_NANO:
    case VM_MEMORY_MALLOC_MEDIUM:
        return true;
    default:
        return false;
    }
}

static bool plat_mem_malloc_dirty(uint64_t *out_bytes) {
    mach_vm_address_t addr = 0;
    uint64_t pages = 0;
    bool has_any = false;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info = {0};
        mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t object = MACH_PORT_NULL;
        kern_return_t kr = mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO,
                                          (vm_region_info_t)&info, &count, &object);
        if (kr != KERN_SUCCESS) {
            break;
        }
        if (plat_mem_is_malloc_tag(info.user_tag)) {
            pages += (uint64_t)info.pages_dirtied + (uint64_t)info.pages_swapped_out;
            has_any = true;
        }
        if (size == 0 || addr > UINT64_MAX - size) {
            break;
        }
        addr += size;
    }
    *out_bytes = pages * (uint64_t)vm_page_size;
    return has_any;
}

static void plat_mem_query_os(PlatMemStats *out) {
    struct mach_task_basic_info basic = {0};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&basic, &count) == KERN_SUCCESS) {
        out->rss_bytes = basic.resident_size;
        out->has_rss = true;
    }
    task_vm_info_data_t vm = {0};
    count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) == KERN_SUCCESS) {
        out->footprint_bytes = vm.phys_footprint;
        out->has_footprint = true;
    }
    malloc_statistics_t stats = {0};
    malloc_zone_statistics(NULL, &stats);
    out->heap_in_use_bytes = stats.size_in_use;
    out->has_heap = true;
    out->has_heap_dirty = plat_mem_malloc_dirty(&out->heap_dirty_bytes);
}
#elif defined(_WIN32)
static void plat_mem_query_os(PlatMemStats *out) {
    PROCESS_MEMORY_COUNTERS_EX counters = {0};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&counters, sizeof(counters))) {
        out->rss_bytes = counters.WorkingSetSize;
        out->has_rss = true;
        out->footprint_bytes = counters.PrivateUsage;
        out->has_footprint = true;
    }
    _HEAPINFO info = {0};
    uint64_t in_use = 0;
    int status = _heapwalk(&info);
    while (status == _HEAPOK) {
        if (info._useflag == _USEDENTRY) {
            in_use += info._size;
        }
        status = _heapwalk(&info);
    }
    if (status == _HEAPEND) {
        out->heap_in_use_bytes = in_use;
        out->has_heap = true;
    }
    if (out->has_heap) {
        out->heap_dirty_bytes = out->heap_in_use_bytes;
        out->has_heap_dirty = true;
    } else {
        out->heap_dirty_bytes = out->footprint_bytes;
        out->has_heap_dirty = out->has_footprint;
    }
}
#elif defined(__linux__)
static void plat_mem_query_linux_status_rss(PlatMemStats *out) {
    FILE *file = fopen("/proc/self/status", "r");
    if (file == NULL) {
        return;
    }
    char text[PLAT_MEM_SMAPS_MAX_BYTES + 1] = {0};
    size_t len = fread(text, 1, PLAT_MEM_SMAPS_MAX_BYTES, file);
    fclose(file);
    text[len] = '\0';
    uint64_t rss_kb = 0;
    if (plat_mem_kb_after(text, "VmRSS:", &rss_kb) && rss_kb < (UINT64_C(1) << 40)) {
        out->rss_bytes = rss_kb * 1024u;
        out->has_rss = true;
    }
}

static void plat_mem_query_linux_files(PlatMemStats *out) {
    FILE *file = fopen("/proc/self/smaps_rollup", "r");
    if (file != NULL) {
        char text[PLAT_MEM_SMAPS_MAX_BYTES + 1] = {0};
        size_t len = fread(text, 1, PLAT_MEM_SMAPS_MAX_BYTES, file);
        fclose(file);
        text[len] = '\0';
        uint64_t rss_kb = 0;
        if (plat_mem_kb_after(text, "Rss:", &rss_kb) && rss_kb < (UINT64_C(1) << 40)) {
            out->rss_bytes = rss_kb * 1024u;
            out->has_rss = true;
        }
        out->has_footprint = plat_mem_parse_smaps_rollup(text, &out->footprint_bytes);
    }
    if (!out->has_rss) {
        plat_mem_query_linux_status_rss(out);
    }
}

static void plat_mem_query_os(PlatMemStats *out) {
    plat_mem_query_linux_files(out);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    struct mallinfo2 info = mallinfo2();
    out->heap_in_use_bytes = (uint64_t)info.uordblks + (uint64_t)info.hblkhd;
    out->has_heap = true;
#endif
    if (out->has_heap) {
        out->heap_dirty_bytes = out->heap_in_use_bytes;
        out->has_heap_dirty = true;
    } else {
        out->heap_dirty_bytes = out->footprint_bytes;
        out->has_heap_dirty = out->has_footprint;
    }
}
#else
static void plat_mem_query_os(PlatMemStats *out) {
    (void)out;
}
#endif

void plat_mem_query(PlatMemStats *out) {
    if (out == NULL) {
        return;
    }
    PlatMemStats fresh = {0};
    plat_mem_query_os(&fresh);
    *out = fresh;
}

bool plat_proc_cpu_ns(uint64_t *out_cpu_ns) {
    if (out_cpu_ns == NULL) {
        return false;
    }
#if defined(_WIN32)
    FILETIME created = {0};
    FILETIME exited = {0};
    FILETIME kernel = {0};
    FILETIME user = {0};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        return false;
    }
    ULARGE_INTEGER k = {.LowPart = kernel.dwLowDateTime, .HighPart = kernel.dwHighDateTime};
    ULARGE_INTEGER u = {.LowPart = user.dwLowDateTime, .HighPart = user.dwHighDateTime};
    *out_cpu_ns = (k.QuadPart + u.QuadPart) * 100ull;
    return true;
#else
    struct rusage ru = {0};
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return false;
    }
    uint64_t user_ns = (uint64_t)ru.ru_utime.tv_sec * 1000000000ull + (uint64_t)ru.ru_utime.tv_usec * 1000ull;
    uint64_t sys_ns = (uint64_t)ru.ru_stime.tv_sec * 1000000000ull + (uint64_t)ru.ru_stime.tv_usec * 1000ull;
    *out_cpu_ns = user_ns + sys_ns;
    return true;
#endif
}
