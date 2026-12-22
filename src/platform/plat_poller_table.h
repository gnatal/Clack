#ifndef CLACK_PLATFORM_PLAT_POLLER_TABLE_H
#define CLACK_PLATFORM_PLAT_POLLER_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct {
    bool is_registered;
    uint8_t events;
    uint32_t slot;
} PollerEntry;

typedef struct {
    PollerEntry *entries;
    size_t len;
    size_t count;
    size_t capacity;
} PollerTable;

ErrCode poller_table_init(PollerTable *table, size_t capacity);
const PollerEntry *poller_table_find(const PollerTable *table, int fd);
ErrCode poller_table_insert(PollerTable *table, int fd, uint32_t events, uint32_t slot);
void poller_table_update(PollerTable *table, int fd, uint32_t events, uint32_t slot);
void poller_table_erase(PollerTable *table, int fd);
void poller_table_free(PollerTable *table);

#endif
