#include "platform/plat_poller.h"

#include <errno.h>
#include <stdlib.h>

#include "platform/plat_net.h"
#include "platform/plat_poller_table.h"

struct PlatPoller {
    PollerTable table;
    PlatPollFd *fds;
    size_t capacity;
};

const char *plat_poller_backend(void) {
    return "poll";
}

ErrCode plat_poller_create(size_t capacity, PlatPoller **out_poller) {
    if (out_poller == NULL || capacity == 0) {
        return ERR_INVALID_ARG;
    }
    PlatPoller *p = calloc(1, sizeof(*p));
    if (p == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = poller_table_init(&p->table, capacity);
    if (err == ERR_OK) {
        p->capacity = capacity;
        p->fds = calloc(capacity, sizeof(*p->fds));
        if (p->fds == NULL) {
            err = ERR_OUT_OF_MEMORY;
        }
    }
    if (err != ERR_OK) {
        plat_poller_destroy(&p);
        return err;
    }
    *out_poller = p;
    return ERR_OK;
}

static short poll_mask(uint32_t events) {
    short mask = 0;
    if ((events & PLAT_POLLER_IN) != 0) {
        mask |= POLLIN;
    }
    if ((events & PLAT_POLLER_OUT) != 0) {
        mask |= POLLOUT;
    }
    return mask;
}

ErrCode plat_poller_add(PlatPoller *poller, int fd, uint32_t events) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    size_t slot = poller->table.count;
    ErrCode err = poller_table_insert(&poller->table, fd, events, (uint32_t)slot);
    if (err != ERR_OK) {
        return err;
    }
    poller->fds[slot] = plat_pollfd(fd, poll_mask(events));
    return ERR_OK;
}

ErrCode plat_poller_modify(PlatPoller *poller, int fd, uint32_t events) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    const PollerEntry *entry = poller_table_find(&poller->table, fd);
    if (entry == NULL) {
        return ERR_NOT_FOUND;
    }
    uint32_t slot = entry->slot;
    poller_table_update(&poller->table, fd, events, slot);
    poller->fds[slot].events = poll_mask(events);
    return ERR_OK;
}

ErrCode plat_poller_remove(PlatPoller *poller, int fd) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    const PollerEntry *entry = poller_table_find(&poller->table, fd);
    if (entry == NULL) {
        return ERR_NOT_FOUND;
    }
    uint32_t slot = entry->slot;
    size_t last = poller->table.count - 1u;
    poller_table_erase(&poller->table, fd);
    if ((size_t)slot != last) {
        poller->fds[slot] = poller->fds[last];
        int moved_fd = plat_pollfd_fd(&poller->fds[slot]);
        const PollerEntry *moved = poller_table_find(&poller->table, moved_fd);
        if (moved != NULL) {
            poller_table_update(&poller->table, moved_fd, moved->events, slot);
        }
    }
    return ERR_OK;
}

static uint32_t poll_events_of(short revents) {
    uint32_t events = 0;
    if ((revents & POLLIN) != 0) {
        events |= PLAT_POLLER_IN;
    }
    if ((revents & POLLOUT) != 0) {
        events |= PLAT_POLLER_OUT;
    }
    if ((revents & (POLLERR | POLLNVAL)) != 0) {
        events |= PLAT_POLLER_ERR;
    }
    if ((revents & POLLHUP) != 0) {
        events |= PLAT_POLLER_HUP;
    }
    return events;
}

ErrCode plat_poller_wait(PlatPoller *poller, int timeout_ms, PlatPollerEvent *out_events, size_t cap,
                         size_t *out_count) {
    if (poller == NULL || out_events == NULL || out_count == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    size_t count = poller->table.count;
    for (size_t i = 0; i < count; i++) {
        poller->fds[i].revents = 0;
    }
    if (plat_poll(poller->fds, count, timeout_ms) < 0) {
        return (errno == EINTR) ? ERR_OK : ERR_IO;
    }
    size_t n = 0;
    for (size_t i = 0; i < count && n < cap; i++) {
        if (poller->fds[i].revents != 0) {
            out_events[n].fd = plat_pollfd_fd(&poller->fds[i]);
            out_events[n].events = poll_events_of(poller->fds[i].revents);
            n++;
        }
    }
    *out_count = n;
    return ERR_OK;
}

size_t plat_poller_count(const PlatPoller *poller) {
    return (poller == NULL) ? 0u : poller->table.count;
}

void plat_poller_destroy(PlatPoller **poller) {
    if (poller == NULL || *poller == NULL) {
        return;
    }
    PlatPoller *p = *poller;
    free(p->fds);
    poller_table_free(&p->table);
    free(p);
    *poller = NULL;
}
