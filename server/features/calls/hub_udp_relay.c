#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "hub/hub_ctx.h"
#include "features/calls/calls_api.h"
#include "features/calls/calls_internal.h"
#include "platform/plat_udp.h"
#include "net/call_wire.h"

#define HUB_UDP_BATCH_MAX 128u

static ErrCode hub_udp_open_scope(PlatUdpScope scope, uint16_t port, PlatUdpSocket *out) {
    ErrCode err = plat_udp_open(scope, port, out);
    return (err == ERR_OK) ? ERR_OK : plat_udp_open(scope, 0, out);
}

ErrCode hub_call_open_udp(Hub *hub) {
    bool is_loopback = hub->config.is_loopback_only;
    PlatUdpSocket relay = {.fd = -1};
    ErrCode err = hub_udp_open_scope(is_loopback ? PLAT_UDP_LOOPBACK_V4 : PLAT_UDP_ANY, hub->port, &relay);
    if (err != ERR_OK) {
        return err;
    }
    hub->call.udp_fd = relay.fd;
    hub->call.udp_port = relay.port;
    PlatUdpSocket relay_v6 = {.fd = -1};
    if (is_loopback && plat_udp_open(PLAT_UDP_LOOPBACK_V6, relay.port, &relay_v6) == ERR_OK) {
        hub->call.udp_fd_v6 = relay_v6.fd;
    }
    bool has_ipv6 = relay.family == AF_INET6 || relay_v6.fd >= 0;
    LOG_INFO("hub UDP call relay listening on port %u (%s)", (unsigned)relay.port,
             has_ipv6 ? "IPv4 and IPv6" : "IPv4 only");
    return ERR_OK;
}

static ssize_t hub_udp_send(const Hub *hub, const uint8_t *buf, size_t len, const PlatUdpAddr *to) {
    bool is_v6_loopback = hub->call.udp_fd_v6 >= 0 && to->addr.ss_family == AF_INET6;
    return plat_udp_send(is_v6_loopback ? hub->call.udp_fd_v6 : hub->call.udp_fd, buf, len, to);
}

static void hub_udp_relay_to(Hub *hub, const uint8_t *buf, size_t len, const PlatUdpAddr *to) {
    if (hub_udp_send(hub, buf, len, to) > 0) {
        hub->ops.metrics.udp_relay_packets_total++;
    } else {
        hub->ops.metrics.udp_relay_drops_total++;
    }
}

static void hub_udp_handle_stun(Hub *hub, const uint8_t *buf, const PlatUdpAddr *from) {
    uint8_t resp[CALL_UDP_STUN_RESP_BYTES];
    resp[0] = CALL_UDP_STUN_RESP_MAGIC;
    memcpy(&resp[1], &buf[1], CALL_UDP_STUN_TXN_BYTES);
    uint32_t ip = 0;
    if (!plat_udp_addr_get_ipv4(from, &ip)) {
        ip = 0;
    }
    uint32_t ip_be = htonl(ip);
    uint16_t port_be = htons(plat_udp_addr_port(from));
    memcpy(&resp[1 + CALL_UDP_STUN_TXN_BYTES], &ip_be, 4);
    memcpy(&resp[1 + CALL_UDP_STUN_TXN_BYTES + 4], &port_be, 2);
    ssize_t ignored = hub_udp_send(hub, resp, sizeof(resp), from);
    (void)ignored;
}

static int32_t hub_huddle_find_sender(const HubHuddle *h, const uint8_t *token) {
    for (uint8_t p = 0; p < PROTO_HUDDLE_MAX_PARTICIPANTS; p++) {
        if (h->participants[p].is_active &&
            crypto_bytes_equal(token, h->participants[p].relay_token, PROTO_RELAY_TOKEN_BYTES)) {
            return (int32_t)p;
        }
    }
    return -1;
}

static bool hub_huddle_within_rate(Hub *hub, HubHuddleParticipant *sender, const uint8_t *buf, size_t len) {
    int64_t now = link_now_ms();
    if (sender->rate_window_start_ms == 0 || now - sender->rate_window_start_ms >= 1000) {
        sender->rate_window_start_ms = now;
        sender->rate_window_bytes = 0;
    }
    bool is_video = false;
    if (len >= CALL_UDP_RELAY_HDR_BYTES + 2u && buf[CALL_UDP_RELAY_HDR_BYTES] == GROUP_MEDIA_MAGIC) {
        uint8_t mflags = buf[CALL_UDP_RELAY_HDR_BYTES + 1u];
        is_video = (mflags & (MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN)) != 0;
    }
    uint64_t cap = is_video ? HUB_HUDDLE_MAX_BYTES_PER_SEC : (HUB_HUDDLE_MAX_BYTES_PER_SEC + HUB_HUDDLE_AUDIO_HEADROOM);
    if (sender->rate_window_bytes + (uint64_t)len > cap) {
        sender->dropped_packets++;
        hub->ops.metrics.udp_relay_drops_total++;
        return false;
    }
    sender->rate_window_bytes += (uint64_t)len;
    return true;
}

static void hub_huddle_forward(Hub *hub, const HubHuddle *h, int32_t sender_slot, uint8_t *buf, size_t len) {
    for (uint8_t d = 0; d < PROTO_HUDDLE_MAX_PARTICIPANTS; d++) {
        const HubHuddleParticipant *dst = &h->participants[d];
        if ((int32_t)d == sender_slot || !dst->is_active || !dst->has_udp) {
            continue;
        }
        memcpy(&buf[1], dst->relay_token, PROTO_RELAY_TOKEN_BYTES);
        hub_udp_relay_to(hub, buf, len, &dst->udp_addr);
    }
}

static bool hub_udp_handle_huddle_relay(Hub *hub, uint8_t *buf, size_t len, const PlatUdpAddr *from) {
    if (hub->call.huddles == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        HubHuddle *h = &hub->call.huddles[i];
        int32_t sender_slot = h->is_active ? hub_huddle_find_sender(h, &buf[1]) : -1;
        if (sender_slot < 0) {
            continue;
        }
        HubHuddleParticipant *sender = &h->participants[sender_slot];
        sender->udp_addr = *from;
        sender->has_udp = true;
        if (len > CALL_UDP_RELAY_HDR_BYTES && hub_huddle_within_rate(hub, sender, buf, len)) {
            hub_huddle_forward(hub, h, sender_slot, buf, len);
        }
        return true;
    }
    return false;
}

static void hub_udp_handle_relay(Hub *hub, uint8_t *buf, size_t len,
                                 const PlatUdpAddr *from) {
    if (hub->call.calls != NULL) {
        const uint8_t *tok = &buf[1];
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            HubCall *c = &hub->call.calls[i];
            if (!c->is_active) {
                continue;
            }
            bool is_caller = crypto_bytes_equal(tok, c->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
            bool is_callee = !is_caller &&
                             crypto_bytes_equal(tok, c->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
            if (!is_caller && !is_callee) {
                continue;
            }
            if (is_caller) {
                c->caller_udp_addr = *from;
                c->has_caller_udp = true;
                if (len > CALL_UDP_RELAY_HDR_BYTES && c->has_callee_udp) {
                    memcpy(&buf[1], c->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
                    hub_udp_relay_to(hub, buf, len, &c->callee_udp_addr);
                }
            } else {
                c->callee_udp_addr = *from;
                c->has_callee_udp = true;
                if (len > CALL_UDP_RELAY_HDR_BYTES && c->has_caller_udp) {
                    memcpy(&buf[1], c->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
                    hub_udp_relay_to(hub, buf, len, &c->caller_udp_addr);
                }
            }
            return;
        }
    }
    if (!hub_udp_handle_huddle_relay(hub, buf, len, from)) {
        hub->ops.metrics.udp_relay_drops_total++;
    }
}

void hub_call_on_udp_readable(Hub *hub, int fd) {
    if (fd < 0) {
        return;
    }
    uint8_t buf[CALL_UDP_MAX_DATAGRAM];
    for (uint32_t i = 0; i < HUB_UDP_BATCH_MAX; i++) {
        PlatUdpAddr from = {0};
        ssize_t n = plat_udp_recv(fd, buf, sizeof(buf), &from);
        if (n < 0) {
            return;
        }
        size_t len = (size_t)n;
        if (len == CALL_UDP_STUN_REQ_BYTES && buf[0] == CALL_UDP_STUN_REQ_MAGIC) {
            hub_udp_handle_stun(hub, buf, &from);
        } else if (len >= CALL_UDP_RELAY_HDR_BYTES && buf[0] == CALL_UDP_RELAY_MAGIC) {
            hub_udp_handle_relay(hub, buf, len, &from);
        }
    }
}
