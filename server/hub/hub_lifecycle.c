#include "hub/hub.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "hub/hub_load.h"
#include "features/productivity/productivity_api.h"
#include "features/media/media_api.h"
#include "features/account/account_api.h"
#include "features/calls/calls_api.h"
#include "features/apps/apps_api.h"
#include "ops/ops_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/admin_api.h"
#include "platform/plat_net.h"

#define HUB_LISTEN_BACKLOG   512

static uint16_t hub_sockaddr_port(const struct sockaddr_storage *addr) {
    if (addr->ss_family == AF_INET6) {
        return ntohs(((const struct sockaddr_in6 *)(const void *)addr)->sin6_port);
    }
    return ntohs(((const struct sockaddr_in *)(const void *)addr)->sin_port);
}

static int hub_listen_on(const struct addrinfo *ai, int backlog) {
    int fd = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
        return -1;
    }
    plat_socket_set_listen_reuse(fd);
    (void)plat_setsockopt_int(fd, IPPROTO_TCP, TCP_NODELAY, 1);
    if (ai->ai_family == AF_INET6) {
        (void)plat_setsockopt_int(fd, IPPROTO_IPV6, IPV6_V6ONLY, 0);
    }
    if (plat_bind(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen) < 0 || plat_listen(fd, backlog) < 0 ||
        link_set_nonblocking(fd) != ERR_OK) {
        int saved_errno = errno;
        plat_socket_close(fd);
        errno = saved_errno;
        return -1;
    }
    return fd;
}

ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint16_t *out_port) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICSERV;
    struct addrinfo *addrs = NULL;
    if (getaddrinfo(host, port_text, &hints, &addrs) != 0 || addrs == NULL) {
        LOG_ERROR("cannot resolve listen address '%s'", host);
        return ERR_CONFIG;
    }
    int fd = -1;
    int last_errno = 0;
    for (const struct addrinfo *ai = addrs; ai != NULL && fd < 0; ai = ai->ai_next) {
        fd = hub_listen_on(ai, backlog);
        last_errno = (fd < 0) ? errno : 0;
    }
    freeaddrinfo(addrs);
    struct sockaddr_storage bound = {0};
    socklen_t bound_len = (socklen_t)sizeof(bound);
    if (fd >= 0 && plat_getsockname(fd, (struct sockaddr *)&bound, &bound_len) < 0) {
        last_errno = errno;
        plat_socket_close(fd);
        fd = -1;
    }
    if (fd < 0) {
        LOG_ERROR("could not listen on %s port %u (errno %d)", host, (unsigned)port, last_errno);
        return (last_errno == EADDRINUSE) ? ERR_ADDRESS_IN_USE : ERR_NET;
    }
    *out_fd = fd;
    *out_port = hub_sockaddr_port(&bound);
    return ERR_OK;
}

static ErrCode hub_open_listener(Hub *hub) {
    const char *host = hub->config.bind_host;
    bool is_default = host == NULL || host[0] == '\0';
    if (is_default && hub->config.is_loopback_only) {
        ErrCode err = hub_open_tcp_listener("127.0.0.1", hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd,
                                            &hub->port);
        uint16_t v6_port = 0;
        if (err == ERR_OK &&
            hub_open_tcp_listener("::1", hub->port, HUB_LISTEN_BACKLOG, &hub->listen_fd_v6, &v6_port) != ERR_OK) {
            hub->listen_fd_v6 = -1;
            LOG_WARN("could not also listen on [::1]:%u; IPv4 loopback only", (unsigned)hub->port);
        }
        return err;
    }
    if (is_default) {
        host = "::";
    }
    ErrCode err = hub_open_tcp_listener(host, hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd, &hub->port);
    if (err != ERR_OK && err != ERR_ADDRESS_IN_USE && is_default) {
        LOG_WARN("IPv6 unavailable; listening on 0.0.0.0 only");
        err = hub_open_tcp_listener("0.0.0.0", hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd, &hub->port);
    }
    return err;
}

static void hub_init_defaults(Hub *hub, const HubConfig *config) {
    hub->config = *config;
    if (hub->config.live.register_rate.burst == 0 || hub->config.live.register_rate.per_second == 0) {
        hub->config.live.register_rate = (RateLimit){.burst = HUB_REGISTER_BURST, .per_second = HUB_REGISTER_PER_SECOND};
    }
    if (hub->config.user_byte_quota == 0) {
        hub->config.user_byte_quota = HUB_DEFAULT_USER_BYTE_QUOTA;
    }
    hub->listen_fd = -1;
    hub->listen_fd_v6 = -1;
    hub->ops.admin.fd = -1;
    hub->apps.hooks.fd = -1;
    hub->admin.saml_http.fd = -1;
    hub->call.udp_fd = -1;
    hub->call.udp_fd_v6 = -1;
    hub->wake_read_fd = -1;
    hub->wake_write_fd = -1;
    hub->started_at_mono_ms = link_now_ms();
    hub_fed_init(hub);
    atomic_init(&hub->should_stop, false);
    atomic_init(&hub->ops.should_reload, false);
    rate_bucket_init(&hub->auth.register_bucket, &hub->config.live.register_rate, link_now_ms());
}

static ErrCode hub_alloc_tables(Hub *hub) {
    hub->users = calloc(HUB_MAX_USERS, sizeof(HubUser));
    hub->channels = calloc(HUB_MAX_CHANNELS, sizeof(HubChannel));
    hub->emoji.emotes = calloc(EMOTE_MAX_COUNT, sizeof(HubEmote));
    hub->call.calls = calloc(HUB_MAX_CALLS, sizeof(HubCall));
    hub->call.huddles = calloc(HUB_MAX_HUDDLES, sizeof(HubHuddle));
    hub->fanout_buf = malloc(PROTO_MAX_PACKET_BYTES);
    hub->scratch_blob_buf = malloc(PROTO_MAX_BOOKMARK_BLOB_BYTES);
    hub->scratch_ct_buf = malloc(PROTO_MAX_E2EE_BYTES);
    hub->account.user_groups = calloc(HUB_MAX_USER_GROUPS, sizeof(HubUserGroup));
    bool is_allocated = hub->users != NULL && hub->channels != NULL && hub->emoji.emotes != NULL &&
                        hub->call.calls != NULL && hub->call.huddles != NULL && hub->fanout_buf != NULL &&
                        hub->scratch_blob_buf != NULL && hub->scratch_ct_buf != NULL && hub->account.user_groups != NULL;
    return is_allocated ? ERR_OK : ERR_OUT_OF_MEMORY;
}

static ErrCode hub_open_storage(Hub *hub, const HubConfig *config) {
    ErrCode err = hub_ops_init(hub);
    if (err == ERR_OK) {
        err = sdb_open(config->db_path, &hub->db);
    }
    if (err == ERR_OK) {
        err = hub_load_state(hub);
    }
    if (err == ERR_OK) {
        err = hub_fed_prepare(hub);
    }
    if (err == ERR_OK) {
        err = blob_store_open(config->blob_dir, &hub->blobs);
    }
    if (err == ERR_OK) {
        err = hub_open_segments(hub);
    }
    return err;
}

static ErrCode hub_open_io(Hub *hub) {
    ErrCode err = plat_wake_open(&hub->wake_read_fd, &hub->wake_write_fd);
    if (err == ERR_OK) {
        err = hub_worker_start(hub->wake_write_fd, &hub->worker);
    }
    if (err == ERR_OK) {
        err = hub_open_listener(hub);
    }
    if (err == ERR_OK) {
        err = hub_admin_open(hub);
    }
    if (err == ERR_OK) {
        err = hub_hooks_open(hub);
    }
    if (err == ERR_OK) {
        err = hub_saml_open(hub);
    }
    if (err == ERR_OK) {
        err = hub_call_open_udp(hub);
    }
    return err;
}

ErrCode hub_create(const HubConfig *config, Hub **out_hub) {
    if (config == NULL || out_hub == NULL || config->db_path == NULL || config->blob_dir == NULL ||
        config->live.user_rate.burst == 0 || config->live.user_rate.per_second == 0) {
        return ERR_INVALID_ARG;
    }
    Hub *hub = calloc(1, sizeof(*hub));
    if (hub == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    hub_init_defaults(hub, config);
    ErrCode err = hub_alloc_tables(hub);
    if (err == ERR_OK) {
        err = hub_open_storage(hub, config);
    }
    if (err == ERR_OK) {
        err = hub_open_io(hub);
    }
    if (err != ERR_OK) {
        goto cleanup;
    }
    hub_scheduled_refresh_next(hub);
    *out_hub = hub;
    return ERR_OK;
cleanup:
    hub_destroy(&hub);
    return err;
}

uint16_t hub_port(const Hub *hub) {
    return hub->port;
}

uint16_t hub_udp_port(const Hub *hub) {
    return hub->call.udp_port;
}

bool hub_listener_has_nodelay(const Hub *hub) {
    return hub != NULL && link_socket_has_nodelay(hub->listen_fd);
}

void hub_request_stop(Hub *hub) {
    atomic_store(&hub->should_stop, true);
    plat_wake_signal(hub->wake_write_fd);
}

static void hub_close_fd(int *fd) {
    plat_socket_close(*fd);
    *fd = -1;
}

void hub_destroy(Hub **hub_ptr) {
    if (hub_ptr == NULL || *hub_ptr == NULL) {
        return;
    }
    Hub *hub = *hub_ptr;
    hub_worker_stop(&hub->worker);
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        link_destroy(&hub->conns[i]->link);
        hub_conn_release_transfers(hub, hub->conns[i]);
        free(hub->conns[i]);
        hub->conns[i] = NULL;
    }
    hub->conn_count = 0;
    hub_close_fd(&hub->listen_fd);
    hub_close_fd(&hub->listen_fd_v6);
    hub_fed_shutdown(hub);
    hub_http_close(&hub->ops.admin);
    hub_http_close(&hub->apps.hooks);
    hub_http_close(&hub->admin.saml_http);
    tls_context_destroy(&hub->tls_ctx);
    hub_close_fd(&hub->call.udp_fd);
    hub_close_fd(&hub->call.udp_fd_v6);
    plat_wake_close(&hub->wake_read_fd, &hub->wake_write_fd);
    hub_call_cleanup_all(hub);
    free(hub->call.calls);
    hub->call.calls = NULL;
    free(hub->call.huddles);
    hub->call.huddles = NULL;
    seglog_close(&hub->seglog);
    free(hub->fanout_buf);
    hub->fanout_buf = NULL;
    free(hub->scratch_blob_buf);
    hub->scratch_blob_buf = NULL;
    free(hub->scratch_ct_buf);
    hub->scratch_ct_buf = NULL;
    sdb_close(&hub->db);
    blob_store_close(&hub->blobs);
    hub_account_free(hub);
    hub_apps_free(hub);
    hub_admin_free(hub);
    hub_sso_free(hub);
    free(hub->users);
    hub->users = NULL;
    free(hub->channels);
    hub->channels = NULL;
    free(hub->emoji.emotes);
    hub->emoji.emotes = NULL;
    crypto_wipe(&hub->identity, sizeof(hub->identity));
    crypto_wipe(hub->token_key, sizeof(hub->token_key));
    free(hub);
    *hub_ptr = NULL;
}
