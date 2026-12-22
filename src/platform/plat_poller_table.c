#include "platform/plat_poller_table.h"

#include <stdlib.h>
#include <string.h>

#include "platform/plat_poller.h"

ErrCode poller_table_init(PollerTable *table, size_t capacity) {
    if (table == NULL || capacity == 0 || capacity > (size_t)PLAT_POLLER_MAX_FD) {
        return ERR_INVALID_ARG;
    }
    *table = (PollerTable){0};
    table->capacity = capacity;
    return ERR_OK;
}

static ErrCode poller_table_grow(PollerTable *table, size_t need) {
    if (need <= table->len) {
        return ERR_OK;
    }
    size_t len = (table->len == 0) ? 64u : table->len;
    while (len < need) {
        len *= 2u;
    }
    if (len > (size_t)PLAT_POLLER_MAX_FD) {
        len = (size_t)PLAT_POLLER_MAX_FD;
    }
    if (len > SIZE_MAX / sizeof(PollerEntry)) {
        return ERR_OUT_OF_MEMORY;
    }
    PollerEntry *grown = realloc(table->entries, len * sizeof(PollerEntry));
    if (grown == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memset(&grown[table->len], 0, (len - table->len) * sizeof(PollerEntry));
    table->entries = grown;
    table->len = len;
    return ERR_OK;
}

const PollerEntry *poller_table_find(const PollerTable *table, int fd) {
    if (fd < 0 || (size_t)fd >= table->len || !table->entries[fd].is_registered) {
        return NULL;
    }
    return &table->entries[fd];
}

ErrCode poller_table_insert(PollerTable *table, int fd, uint32_t events, uint32_t slot) {
    if (fd < 0 || fd >= PLAT_POLLER_MAX_FD) {
        return (fd < 0) ? ERR_INVALID_ARG : ERR_LIMIT_REACHED;
    }
    if (poller_table_find(table, fd) != NULL) {
        return ERR_ALREADY_EXISTS;
    }
    if (table->count >= table->capacity) {
        return ERR_LIMIT_REACHED;
    }
    ErrCode err = poller_table_grow(table, (size_t)fd + 1u);
    if (err != ERR_OK) {
        return err;
    }
    table->entries[fd] = (PollerEntry){.is_registered = true, .events = (uint8_t)events, .slot = slot};
    table->count++;
    return ERR_OK;
}

void poller_table_update(PollerTable *table, int fd, uint32_t events, uint32_t slot) {
    if (poller_table_find(table, fd) == NULL) {
        return;
    }
    table->entries[fd].events = (uint8_t)events;
    table->entries[fd].slot = slot;
}

void poller_table_erase(PollerTable *table, int fd) {
    if (poller_table_find(table, fd) == NULL) {
        return;
    }
    table->entries[fd] = (PollerEntry){0};
    table->count--;
}

void poller_table_free(PollerTable *table) {
    if (table == NULL) {
        return;
    }
    free(table->entries);
    *table = (PollerTable){0};
}
