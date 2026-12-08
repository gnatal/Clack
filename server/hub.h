#ifndef CLACK_SERVER_HUB_H
#define CLACK_SERVER_HUB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "rate_limit.h"

// The central relay ("hub"): one thread, one poll() loop, many encrypted
// client connections. See documentation/server_architecture.md.
//
// Threading: hub_run blocks on the calling thread. hub_request_stop is the
// only function that may be called from another thread (or a signal handler).

typedef struct {
    uint16_t port;           // 0 = let the OS choose (see hub_port).
    bool is_loopback_only;   // Bind 127.0.0.1 instead of every interface.
    const char *db_path;     // ":memory:" for tests.
    const char *blob_dir;    // Attachment storage directory (created if missing).
    RateLimit user_rate;     // Per-user budget for posts, channel creation, invites.
    // Accounts (Part 5). Zero values mean the production defaults.
    AuthCost password_cost;  // Tests use AUTH_COST_MIN.
    int64_t session_ttl_ms;  // 0 = 30 days.
    RateLimit register_rate; // Hub-wide new accounts; burst 0 = 10 burst, 2 per second.
    // Append-only segment storage & quotas (Part 8). Zero/NULL = defaults.
    const char *seg_dir;        // NULL -> "<db>-segments" or "<blob_dir>/segments".
    uint64_t max_segment_bytes; // 0 = 16 MiB per segment file.
    uint64_t user_byte_quota;   // 0 = 100 MiB per user (messages + blobs).
} HubConfig;

typedef struct Hub Hub;

// Opens the database, loads state and binds the listener.
ErrCode hub_create(const HubConfig *config, Hub **out_hub);
uint16_t hub_port(const Hub *hub);
// UDP relay & STUN-lite port (Part 6). 0 if unavailable.
uint16_t hub_udp_port(const Hub *hub);
// True when TCP_NODELAY is enabled on the hub's TCP listener socket.
bool hub_listener_has_nodelay(const Hub *hub);
// Runs until hub_request_stop. Returns ERR_OK on a clean stop.
ErrCode hub_run(Hub *hub);
// Async-signal-safe and thread-safe.
void hub_request_stop(Hub *hub);
// Closes every connection and the database. Call after hub_run returned.
void hub_destroy(Hub **hub);

// Operator tool (clack_server --reset-code): opens the database at db_path
// (a running hub may have it open too), and gives `user_name` a fresh
// one-time password reset code valid for an hour, replacing any earlier
// one. ERR_NOT_FOUND when there is no such account.
ErrCode hub_issue_reset_code(const char *db_path, StrSlice user_name, char out_code[RESET_CODE_CHARS + 1]);

#endif
