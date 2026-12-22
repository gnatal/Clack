#include "platform/plat_poller.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <unistd.h>

#include "platform/plat_poller_table.h"

struct PlatPoller {
    int ep;
    PollerTable table;
    struct epoll_event *buf;
    size_t buf_len;
};

const char *plat_poller_backend(void) {
    return "epoll";
}

ErrCode plat_poller_create(size_t capacity, PlatPoller **out_poller) {
    if (out_poller == NULL || capacity == 0 || capacity > (size_t)INT_MAX) {
        return ERR_INVALID_ARG;
    }
    PlatPoller *p = calloc(1, sizeof(*p));
    if (p == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    p->ep = -1;
    ErrCode err = poller_table_init(&p->table, capacity);
    if (err != ERR_OK) {
        goto cleanup;
    }
    p->buf_len = capacity;
    p->buf = calloc(p->buf_len, sizeof(*p->buf));
    p->ep = epoll_create1(EPOLL_CLOEXEC);
    if (p->buf == NULL) {
        err = ERR_OUT_OF_MEMORY;
    } else if (p->ep < 0) {
        err = ERR_IO;
    }
cleanup:
    if (err != ERR_OK) {
        plat_poller_destroy(&p);
        return err;
    }
    *out_poller = p;
    return ERR_OK;
}

static uint32_t ep_mask(uint32_t events) {
    uint32_t mask = 0;
    if ((events & PLAT_POLLER_IN) != 0) {
        mask |= EPOLLIN;
    }
    if ((events & PLAT_POLLER_OUT) != 0) {
        mask |= EPOLLOUT;
    }
    return mask;
}

static bool ep_ctl_once(int ep, int op, int fd, uint32_t events) {
    struct epoll_event ev = {0};
    ev.events = ep_mask(events);
    ev.data.fd = fd;
    return epoll_ctl(ep, op, fd, &ev) == 0;
}

static ErrCode ep_ctl(int ep, int op, int fd, uint32_t events) {
    if (ep_ctl_once(ep, op, fd, events)) {
        return ERR_OK;
    }
    int fallback = -1;
    if (op == EPOLL_CTL_ADD && errno == EEXIST) {
        fallback = EPOLL_CTL_MOD;
    } else if (op == EPOLL_CTL_MOD && errno == ENOENT) {
        fallback = EPOLL_CTL_ADD;
    }
    if (fallback >= 0 && ep_ctl_once(ep, fallback, fd, events)) {
        return ERR_OK;
    }
    return (errno == EBADF || errno == EPERM) ? ERR_INVALID_ARG : ERR_IO;
}

ErrCode plat_poller_add(PlatPoller *poller, int fd, uint32_t events) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = poller_table_insert(&poller->table, fd, events, 0);
    if (err != ERR_OK) {
        return err;
    }
    err = ep_ctl(poller->ep, EPOLL_CTL_ADD, fd, events);
    if (err != ERR_OK) {
        poller_table_erase(&poller->table, fd);
    }
    return err;
}

ErrCode plat_poller_modify(PlatPoller *poller, int fd, uint32_t events) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    if (poller_table_find(&poller->table, fd) == NULL) {
        return ERR_NOT_FOUND;
    }
    poller_table_update(&poller->table, fd, events, 0);
    return ep_ctl(poller->ep, EPOLL_CTL_MOD, fd, events);
}

ErrCode plat_poller_remove(PlatPoller *poller, int fd) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    if (poller_table_find(&poller->table, fd) == NULL) {
        return ERR_NOT_FOUND;
    }
    poller_table_erase(&poller->table, fd);
    struct epoll_event ev = {0};
    (void)epoll_ctl(poller->ep, EPOLL_CTL_DEL, fd, &ev);
    return ERR_OK;
}

static uint32_t ep_events_of(uint32_t mask) {
    uint32_t events = 0;
    if ((mask & EPOLLIN) != 0) {
        events |= PLAT_POLLER_IN;
    }
    if ((mask & EPOLLOUT) != 0) {
        events |= PLAT_POLLER_OUT;
    }
    if ((mask & EPOLLERR) != 0) {
        events |= PLAT_POLLER_ERR;
    }
    if ((mask & EPOLLHUP) != 0) {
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
    size_t want = (cap < poller->buf_len) ? cap : poller->buf_len;
    int n = epoll_wait(poller->ep, poller->buf, (int)want, timeout_ms);
    if (n < 0) {
        return (errno == EINTR) ? ERR_OK : ERR_IO;
    }
    for (int i = 0; i < n; i++) {
        out_events[i].fd = poller->buf[i].data.fd;
        out_events[i].events = ep_events_of(poller->buf[i].events);
    }
    *out_count = (size_t)n;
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
    if (p->ep >= 0) {
        close(p->ep);
    }
    free(p->buf);
    poller_table_free(&p->table);
    free(p);
    *poller = NULL;
}
