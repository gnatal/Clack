#include "hub/hub.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/productivity/productivity_api.h"
#include "features/media/media_api.h"
#include "features/auth/auth_api.h"
#include "features/account/account_api.h"
#include "features/calls/calls_api.h"
#include "ops/ops_api.h"
#include "enterprise/fed_api.h"
#include "platform/plat_net.h"

#define HUB_POLL_MAX_WAIT_MS 1000

#define HUB_MAX_ACCEPTS_PER_ITERATION 64u

typedef struct {
    Hub *hub;
    HubConn *conn;
} HubDispatch;

static void hub_conn_destroy(Hub *hub, HubConn **conn_ptr) {
    HubConn *conn = *conn_ptr;
    if (conn->link != NULL && link_has_pending_tx(conn->link)) {
        link_flush(conn->link);
    }
    link_destroy(&conn->link);
    hub_conn_release_transfers(hub, conn);
    hub_call_on_conn_close(hub, conn);
    if (conn->user_index >= 0 && !conn->is_data) {
        HubUser *user = &hub->users[conn->user_index];
        user->online_count--;
        hub_refresh_presence(hub, conn->user_index, NULL, conn);
    }
    hub_account_on_conn_close(hub, conn);
    if (conn->is_fed) {
        hub_fed_on_conn_close(hub, conn);
    }
    free(conn);
    *conn_ptr = NULL;
}

static void hub_accept_one(Hub *hub, int fd) {
    if (hub->conn_count >= HUB_MAX_CONNS || link_configure_socket(fd) != ERR_OK) {
        plat_socket_close(fd);
        return;
    }
    HubConn *conn = calloc(1, sizeof(*conn));
    if (conn == NULL) {
        plat_socket_close(fd);
        return;
    }
    int64_t now = link_now_ms();
    conn->serial = ++hub->next_conn_serial;
    conn->user_index = -1;
    conn->totp_user_index = -1;
    conn->download_fd = -1;
    hub_productivity_init_conn(conn, now);
    conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;
    ErrCode err = link_create(fd, CRYPTO_ROLE_SERVER, PROTO_DIR_TO_SERVER, &hub->identity,
                              HUB_TX_BUFFER_BYTES, now, &conn->link);
    if (err != ERR_OK) {
        plat_socket_close(fd);
        free(conn);
        return;
    }
    if (hub->tls_ctx != NULL) {
        TlsConn *tls = NULL;
        err = tls_conn_create(hub->tls_ctx, fd, true, NULL, &tls);
        if (err == ERR_OK) {
            err = link_attach_tls(conn->link, &tls);
        }
        tls_conn_destroy(&tls);
        if (err != ERR_OK) {
            link_destroy(&conn->link);
            free(conn);
            return;
        }
    }
    hub->ops.metrics.connections_accepted_total++;
    hub->conns[hub->conn_count++] = conn;
}

static void hub_accept_pending(Hub *hub, int listen_fd) {
    for (uint32_t i = 0; i < HUB_MAX_ACCEPTS_PER_ITERATION; i++) {
        int fd = plat_accept(listen_fd, NULL, NULL);
        if (fd < 0) {
            return;
        }
        hub_accept_one(hub, fd);
    }
}

static ErrCode hub_on_packet(void *ctx, const Packet *packet) {
    HubDispatch *d = ctx;
    return hub_handle_packet(d->hub, d->conn, packet);
}

static ErrCode hub_on_secured(void *ctx, const LinkPeer *peer) {
    HubDispatch *d = ctx;
    return hub_fed_on_secured(d->hub, d->conn, peer);
}

static void hub_service_conn(Hub *hub, HubConn *conn, short revents) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = ERR_OK;
    if (!conn->is_auth_pending && link_has_buffered_rx(conn->link)) {
        revents |= POLLIN;
    }
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        HubDispatch dispatch = {.hub = hub, .conn = conn};
        LinkHandlers handlers = {.on_secured = conn->is_fed ? hub_on_secured : NULL, .on_packet = hub_on_packet,
                                 .ctx = &dispatch};
        err = link_read(conn->link, &handlers);
    }
    if (err != ERR_OK) {
        if (err == ERR_CRYPTO && link_uses_tls(conn->link) && !link_is_secure(conn->link)) {
            hub->ops.metrics.tls_handshake_failures_total++;
        }
        hub_close_conn_later(conn, err);
    }
}

static void hub_sweep_closed(Hub *hub) {
    uint32_t i = 0;
    while (i < hub->conn_count) {
        HubConn *conn = hub->conns[i];
        if (!conn->should_close) {
            i++;
            continue;
        }
        if (conn->close_reason != ERR_PEER_CLOSED) {
            LOG_INFO("closing connection: %s", err_str(conn->close_reason));
        }
        hub->conns[i] = hub->conns[hub->conn_count - 1];
        hub->conns[hub->conn_count - 1] = NULL;
        hub->conn_count--;
        hub_conn_destroy(hub, &conn);
    }
}

static void hub_check_deadlines(Hub *hub, int64_t now) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index < 0 && !conn->is_auth_pending && now >= conn->auth_deadline_ms) {
            hub_close_conn_later(conn, ERR_TIMEOUT);
        }
    }
    hub_account_tick(hub, now);
    hub_fed_tick(hub, now);
    hub_call_check_deadlines(hub, now);
    hub_scheduled_tick(hub);
}

static void hub_flush_all(Hub *hub) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->should_close) {
            continue;
        }
        hub_pump_bootstrap(hub, conn);
        hub_pump_directory(hub, conn);
        hub_pump_download(hub, conn);
        if (link_has_pending_tx(conn->link)) {
            ErrCode err = link_flush(conn->link);
            if (err != ERR_OK) {
                hub_close_conn_later(conn, err);
            }
        }
    }
}

static short hub_conn_poll_events(const HubConn *conn) {
    short events = 0;
    if (!conn->is_auth_pending &&
        link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES) {
        events |= POLLIN;
    }
    if (link_has_pending_tx(conn->link) || link_wants_write(conn->link)) {
        events |= POLLOUT;
    }
    return events;
}

static int hub_poll_timeout(const Hub *hub, int64_t now) {
    int64_t wait = HUB_POLL_MAX_WAIT_MS;
    int64_t call_deadline = hub_call_next_deadline(hub);
    if (call_deadline != INT64_MAX && call_deadline - now < wait) {
        wait = call_deadline - now;
    }
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        const HubConn *conn = hub->conns[i];
        if (conn->user_index < 0 && !conn->is_auth_pending && conn->auth_deadline_ms - now < wait) {
            wait = conn->auth_deadline_ms - now;
        }
        bool is_booting = conn->user_index >= 0 && (conn->boot_phase != BOOT_DONE || conn->is_listing_directory);
        if (is_booting && !link_has_pending_tx(conn->link)) {
            wait = 0;
        }
        if (hub_conn_has_download_work(conn) &&
            link_tx_free(conn->link) >= LINK_MAX_WIRE_PACKET_BYTES) {
            wait = 0;
        }
        if (!conn->is_auth_pending && link_has_buffered_rx(conn->link)) {
            wait = 0;
        }
    }
    int64_t fed_deadline = hub_fed_next_deadline(hub);
    if (fed_deadline != INT64_MAX && fed_deadline - now < wait) {
        wait = fed_deadline - now;
    }
    int64_t admin_deadline = hub_admin_next_deadline(hub);
    if (admin_deadline != INT64_MAX && admin_deadline - now < wait) {
        wait = admin_deadline - now;
    }
    if (hub->productivity.next_scheduled_wall_ms > 0) {
        int64_t sched_left = hub->productivity.next_scheduled_wall_ms - hub_wall_clock_ms();
        if (sched_left < wait) {
            wait = sched_left;
        }
    }
    if (hub->account.next_status_expiry_ms > 0) {
        int64_t status_left = hub->account.next_status_expiry_ms - hub_wall_clock_ms();
        if (status_left < wait) {
            wait = status_left;
        }
    }
    return (wait < 0) ? 0 : (int)wait;
}

static void hub_drain_worker(Hub *hub) {
    HubJob job = {0};
    while (hub_worker_poll(hub->worker, &job)) {
        if (job.type == HUB_JOB_NORMALIZE_AVATAR) {
            hub_profile_on_result(hub, &job);
        } else if (job.type == HUB_JOB_CHANGE_PASSWORD || job.type == HUB_JOB_VERIFY_FOR_ACTION) {
            hub_account_on_result(hub, &job);
        } else {
            hub_auth_on_result(hub, &job);
        }
        hub_job_release(&job);
    }
}

static void hub_iterate(Hub *hub, PlatPollFd *fds, HubConn **polled) {
    size_t count = 0;
    fds[count++] = plat_pollfd(hub->wake_read_fd, POLLIN);
    fds[count++] = plat_pollfd(hub->listen_fd, POLLIN);
    size_t v6_slot = SIZE_MAX;
    if (hub->listen_fd_v6 >= 0) {
        v6_slot = count;
        fds[count++] = plat_pollfd(hub->listen_fd_v6, POLLIN);
    }
    size_t udp_slot = SIZE_MAX;
    if (hub->call.udp_fd >= 0) {
        udp_slot = count;
        fds[count++] = plat_pollfd(hub->call.udp_fd, POLLIN);
    }
    size_t admin_start = count;
    size_t admin_count = hub_admin_poll_fds(hub, &fds[count]);
    count += admin_count;
    size_t fed_start = count;
    size_t fed_count = hub_fed_poll_fds(hub, &fds[count]);
    count += fed_count;
    size_t conn_start = count;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        polled[count] = hub->conns[i];
        fds[count++] = plat_pollfd(link_fd(hub->conns[i]->link), hub_conn_poll_events(hub->conns[i]));
    }
    if (plat_poll(fds, count, hub_poll_timeout(hub, link_now_ms())) < 0 && errno != EINTR) {
        LOG_ERROR("poll failed (errno %d)", errno);
        return;
    }
    if ((fds[0].revents & POLLIN) != 0) {
        plat_wake_drain(hub->wake_read_fd);
    }
    if (udp_slot != SIZE_MAX && (fds[udp_slot].revents & POLLIN) != 0) {
        hub_call_on_udp_readable(hub);
    }
    hub_drain_worker(hub);
    for (size_t i = conn_start; i < count; i++) {
        if (fds[i].revents != 0 || link_has_buffered_rx(polled[i]->link)) {
            hub_service_conn(hub, polled[i], fds[i].revents);
        }
    }
    hub_admin_on_poll(hub, &fds[admin_start], admin_count, link_now_ms());
    hub_fed_on_poll(hub, &fds[fed_start], fed_count);
    if ((fds[1].revents & POLLIN) != 0) {
        hub_accept_pending(hub, hub->listen_fd);
    }
    if (v6_slot != SIZE_MAX && (fds[v6_slot].revents & POLLIN) != 0) {
        hub_accept_pending(hub, hub->listen_fd_v6);
    }
    hub_flush_all(hub);
    hub_check_deadlines(hub, link_now_ms());
    hub_sweep_closed(hub);
    if (atomic_exchange(&hub->ops.should_reload, false)) {
        hub_reload(hub);
    }
    hub_maintenance(hub, link_now_ms());
}

ErrCode hub_run(Hub *hub) {
    if (hub == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t slots = HUB_MAX_CONNS + 4u + HUB_ADMIN_MAX_CONNS + HUB_MAX_FED_PEERS;
    PlatPollFd *fds = calloc(slots, sizeof(*fds));
    HubConn **polled = calloc(slots, sizeof(*polled));
    if (fds == NULL || polled == NULL) {
        free(fds);
        free(polled);
        return ERR_OUT_OF_MEMORY;
    }
    LOG_INFO("hub listening on port %u%s", (unsigned)hub->port, (hub->tls_ctx != NULL) ? " (TLS 1.3)" : "");
    while (!atomic_load(&hub->should_stop)) {
        hub_iterate(hub, fds, polled);
    }
    free(fds);
    free(polled);
    return ERR_OK;
}
