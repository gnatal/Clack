#include "platform/plat_pollset.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_poller.h"

typedef struct {
    uint64_t key;
    uint32_t events;
    uint32_t generation;
    size_t index;
    size_t dense_slot;
    bool is_registered;
} PollSetEntry;

struct PlatPollSet {
    PlatPoller *poller;
    PollSetEntry *entries;
    size_t entries_len;
    int *dense;
    size_t dense_count;
    size_t capacity;
    uint32_t generation;
    PlatPollerEvent *ready;
    size_t ready_cap;
};

const char *plat_pollset_backend(void) {
    return plat_poller_backend();
}

ErrCode plat_pollset_create(size_t capacity, PlatPollSet **out_set) {
    if (out_set == NULL || capacity == 0 || capacity > SIZE_MAX / (2u * sizeof(PlatPollerEvent))) {
        return ERR_INVALID_ARG;
    }
    PlatPollSet *set = calloc(1, sizeof(*set));
    if (set == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    set->capacity = capacity;
    set->ready_cap = capacity * 2u;
    set->dense = calloc(capacity, sizeof(*set->dense));
    set->ready = calloc(set->ready_cap, sizeof(*set->ready));
    ErrCode err = ERR_OUT_OF_MEMORY;
    if (set->dense != NULL && set->ready != NULL) {
        err = plat_poller_create(capacity, &set->poller);
    }
    if (err != ERR_OK) {
        plat_pollset_destroy(&set);
        return err;
    }
    *out_set = set;
    return ERR_OK;
}

static ErrCode pollset_grow(PlatPollSet *set, int fd) {
    size_t need = (size_t)fd + 1u;
    if (need <= set->entries_len) {
        return ERR_OK;
    }
    if (fd >= PLAT_POLLER_MAX_FD) {
        return ERR_LIMIT_REACHED;
    }
    size_t len = (set->entries_len == 0) ? 64u : set->entries_len;
    while (len < need) {
        len *= 2u;
    }
    PollSetEntry *grown = realloc(set->entries, len * sizeof(PollSetEntry));
    if (grown == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memset(&grown[set->entries_len], 0, (len - set->entries_len) * sizeof(PollSetEntry));
    set->entries = grown;
    set->entries_len = len;
    return ERR_OK;
}

static uint32_t pollset_interest(short events) {
    uint32_t interest = 0;
    if ((events & POLLIN) != 0) {
        interest |= PLAT_POLLER_IN;
    }
    if ((events & POLLOUT) != 0) {
        interest |= PLAT_POLLER_OUT;
    }
    return interest;
}

static short pollset_revents(uint32_t events, short wanted) {
    short revents = 0;
    if ((events & PLAT_POLLER_IN) != 0 && (wanted & POLLIN) != 0) {
        revents |= POLLIN;
    }
    if ((events & PLAT_POLLER_OUT) != 0 && (wanted & POLLOUT) != 0) {
        revents |= POLLOUT;
    }
    if ((events & PLAT_POLLER_ERR) != 0) {
        revents |= POLLERR;
    }
    if ((events & PLAT_POLLER_HUP) != 0) {
        revents |= POLLHUP;
    }
    return revents;
}

static void pollset_forget(PlatPollSet *set, int fd) {
    PollSetEntry *entry = &set->entries[fd];
    (void)plat_poller_remove(set->poller, fd);
    size_t slot = entry->dense_slot;
    size_t last = set->dense_count - 1u;
    if (slot != last) {
        int moved = set->dense[last];
        set->dense[slot] = moved;
        set->entries[moved].dense_slot = slot;
    }
    set->dense_count--;
    entry->is_registered = false;
}

static ErrCode pollset_register(PlatPollSet *set, int fd, uint64_t key, uint32_t interest) {
    PollSetEntry *entry = &set->entries[fd];
    if (entry->is_registered && key != PLAT_POLLSET_KEY_REFRESH && key == entry->key &&
        interest == entry->events) {
        return ERR_OK;
    }
    if (!entry->is_registered) {
        ErrCode err = plat_poller_add(set->poller, fd, interest);
        if (err != ERR_OK) {
            return err;
        }
        entry->is_registered = true;
        entry->dense_slot = set->dense_count;
        set->dense[set->dense_count] = fd;
        set->dense_count++;
    } else if (plat_poller_modify(set->poller, fd, interest) != ERR_OK) {
        pollset_forget(set, fd);
        return ERR_IO;
    }
    entry->key = key;
    entry->events = interest;
    return ERR_OK;
}

static ErrCode pollset_sync_one(PlatPollSet *set, PlatPollFd *pfd, uint64_t key, size_t index) {
    int fd = (int)pfd->fd;
    if (pollset_grow(set, fd) != ERR_OK) {
        pfd->revents = POLLNVAL;
        return ERR_OK;
    }
    PollSetEntry *entry = &set->entries[fd];
    if (entry->generation == set->generation) {
        return ERR_INVALID_ARG;
    }
    entry->generation = set->generation;
    entry->index = index;
    if (pollset_register(set, fd, key, pollset_interest(pfd->events)) != ERR_OK) {
        pfd->revents = POLLNVAL;
    }
    return ERR_OK;
}

static ErrCode pollset_sync(PlatPollSet *set, PlatPollFd *fds, const uint64_t *keys, size_t count) {
    set->generation++;
    if (set->generation == 0) {
        set->generation = 1;
    }
    for (size_t i = 0; i < count; i++) {
        fds[i].revents = 0;
        if ((int)fds[i].fd < 0) {
            continue;
        }
        ErrCode err = pollset_sync_one(set, &fds[i], keys[i], i);
        if (err != ERR_OK) {
            return err;
        }
    }
    size_t i = 0;
    while (i < set->dense_count) {
        int fd = set->dense[i];
        if (set->entries[fd].generation != set->generation) {
            pollset_forget(set, fd);
        } else {
            i++;
        }
    }
    return ERR_OK;
}

static bool pollset_has_nval(const PlatPollFd *fds, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (fds[i].revents != 0) {
            return true;
        }
    }
    return false;
}

static int pollset_count_ready(const PlatPollFd *fds, size_t count) {
    int ready = 0;
    for (size_t i = 0; i < count; i++) {
        if (fds[i].revents != 0) {
            ready++;
        }
    }
    return ready;
}

ErrCode plat_pollset_poll(PlatPollSet *set, PlatPollFd *fds, const uint64_t *keys, size_t count, int timeout_ms,
                          int *out_ready) {
    if (set == NULL || out_ready == NULL || (count > 0 && (fds == NULL || keys == NULL)) || count > set->capacity) {
        return ERR_INVALID_ARG;
    }
    *out_ready = 0;
    ErrCode err = pollset_sync(set, fds, keys, count);
    if (err != ERR_OK) {
        return err;
    }
    int wait_ms = pollset_has_nval(fds, count) ? 0 : timeout_ms;
    size_t n = 0;
    err = plat_poller_wait(set->poller, wait_ms, set->ready, set->ready_cap, &n);
    if (err != ERR_OK) {
        return err;
    }
    for (size_t i = 0; i < n; i++) {
        int fd = set->ready[i].fd;
        if (fd < 0 || (size_t)fd >= set->entries_len || set->entries[fd].generation != set->generation ||
            !set->entries[fd].is_registered) {
            continue;
        }
        PlatPollFd *pfd = &fds[set->entries[fd].index];
        pfd->revents |= pollset_revents(set->ready[i].events, pfd->events);
    }
    *out_ready = pollset_count_ready(fds, count);
    return ERR_OK;
}

size_t plat_pollset_registered(const PlatPollSet *set) {
    return (set == NULL) ? 0u : set->dense_count;
}

void plat_pollset_destroy(PlatPollSet **set) {
    if (set == NULL || *set == NULL) {
        return;
    }
    PlatPollSet *s = *set;
    plat_poller_destroy(&s->poller);
    free(s->entries);
    free(s->dense);
    free(s->ready);
    free(s);
    *set = NULL;
}
