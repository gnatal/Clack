#include "platform/plat_poller.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>

#include "platform/plat_poller_table.h"

struct PlatPoller {
    int kq;
    PollerTable table;
    struct kevent *buf;
    size_t buf_len;
};

const char *plat_poller_backend(void) {
    return "kqueue";
}

ErrCode plat_poller_create(size_t capacity, PlatPoller **out_poller) {
    if (out_poller == NULL || capacity == 0 || capacity > (size_t)INT_MAX / 2u) {
        return ERR_INVALID_ARG;
    }
    PlatPoller *p = calloc(1, sizeof(*p));
    if (p == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    p->kq = -1;
    ErrCode err = poller_table_init(&p->table, capacity);
    if (err != ERR_OK) {
        goto cleanup;
    }
    p->buf_len = capacity * 2u;
    p->buf = calloc(p->buf_len, sizeof(*p->buf));
    p->kq = kqueue();
    if (p->buf == NULL) {
        err = ERR_OUT_OF_MEMORY;
    } else if (p->kq < 0) {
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

static bool kq_change(int kq, int fd, int16_t filter, uint16_t flags) {
    struct kevent change;
    EV_SET(&change, (uintptr_t)fd, filter, flags, 0, 0, NULL);
    if (kevent(kq, &change, 1, NULL, 0, NULL) == 0) {
        return true;
    }
    return (flags & EV_DELETE) != 0 && (errno == ENOENT || errno == EBADF);
}

static ErrCode kq_apply(PlatPoller *p, int fd, uint32_t events) {
    uint16_t read_flags = (events & PLAT_POLLER_IN) != 0 ? EV_ADD : EV_DELETE;
    uint16_t write_flags = (events & PLAT_POLLER_OUT) != 0 ? EV_ADD : EV_DELETE;
    if (!kq_change(p->kq, fd, EVFILT_READ, read_flags) || !kq_change(p->kq, fd, EVFILT_WRITE, write_flags)) {
        return (errno == EBADF) ? ERR_INVALID_ARG : ERR_IO;
    }
    return ERR_OK;
}

ErrCode plat_poller_add(PlatPoller *poller, int fd, uint32_t events) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = poller_table_insert(&poller->table, fd, events, 0);
    if (err != ERR_OK) {
        return err;
    }
    err = kq_apply(poller, fd, events);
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
    return kq_apply(poller, fd, events);
}

ErrCode plat_poller_remove(PlatPoller *poller, int fd) {
    if (poller == NULL || fd < 0) {
        return ERR_INVALID_ARG;
    }
    if (poller_table_find(&poller->table, fd) == NULL) {
        return ERR_NOT_FOUND;
    }
    poller_table_erase(&poller->table, fd);
    (void)kq_change(poller->kq, fd, EVFILT_READ, EV_DELETE);
    (void)kq_change(poller->kq, fd, EVFILT_WRITE, EV_DELETE);
    return ERR_OK;
}

static uint32_t kq_events_of(const struct kevent *ev) {
    uint32_t events = (ev->filter == EVFILT_READ) ? PLAT_POLLER_IN : PLAT_POLLER_OUT;
    if ((ev->flags & EV_EOF) != 0) {
        events |= PLAT_POLLER_HUP;
        if (ev->fflags != 0) {
            events |= PLAT_POLLER_ERR;
        }
    }
    if ((ev->flags & EV_ERROR) != 0) {
        events |= PLAT_POLLER_ERR;
    }
    return events;
}

ErrCode plat_poller_wait(PlatPoller *poller, int timeout_ms, PlatPollerEvent *out_events, size_t cap,
                         size_t *out_count) {
    if (poller == NULL || out_events == NULL || out_count == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    struct timespec ts = {.tv_sec = timeout_ms / 1000, .tv_nsec = (long)(timeout_ms % 1000) * 1000000L};
    size_t want = (cap < poller->buf_len) ? cap : poller->buf_len;
    int n = kevent(poller->kq, NULL, 0, poller->buf, (int)want, (timeout_ms < 0) ? NULL : &ts);
    if (n < 0) {
        return (errno == EINTR) ? ERR_OK : ERR_IO;
    }
    for (int i = 0; i < n; i++) {
        out_events[i].fd = (int)poller->buf[i].ident;
        out_events[i].events = kq_events_of(&poller->buf[i]);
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
    if (p->kq >= 0) {
        close(p->kq);
    }
    free(p->buf);
    poller_table_free(&p->table);
    free(p);
    *poller = NULL;
}
