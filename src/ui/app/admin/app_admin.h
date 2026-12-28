#ifndef CLACK_UI_APP_ADMIN_H
#define CLACK_UI_APP_ADMIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/model/tables/directory.h"

typedef struct AppState AppState;

typedef enum {
    ADMIN_TAB_USERS,
    ADMIN_TAB_CHANNELS,
    ADMIN_TAB_APPS,
    ADMIN_TAB_INVITES,
    ADMIN_TAB_EMOTES,
    ADMIN_TAB_STORAGE,
    ADMIN_TAB_MODERATION,
    ADMIN_TAB_AUDIT,
    ADMIN_TAB_COMPLIANCE,
    ADMIN_TAB_HEALTH,
    ADMIN_TAB_COUNT,
} AdminTab;

typedef enum {
    ADM_ACT_OPEN = 1,
    ADM_ACT_TAB,
    ADM_ACT_REFRESH,
    ADM_ACT_MORE,
    ADM_ACT_USER_SELECT,
    ADM_ACT_USER_ROLE,
    ADM_ACT_USER_DEACTIVATE,
    ADM_ACT_USER_REACTIVATE,
    ADM_ACT_USER_RESET_CODE,
    ADM_ACT_USER_REVOKE,
    ADM_ACT_USER_QUOTA,
    ADM_ACT_USER_EXPORT,
    ADM_ACT_CHANNEL_SELECT,
    ADM_ACT_CHANNEL_POSTING,
    ADM_ACT_CHANNEL_ARCHIVE,
    ADM_ACT_CHANNEL_DELETE,
    ADM_ACT_CHANNEL_MANAGER,
    ADM_ACT_CHANNEL_RETENTION,
    ADM_ACT_INVITE_CREATE,
    ADM_ACT_EMOTE_SELECT,
    ADM_ACT_EMOTE_DELETE,
    ADM_ACT_EMOTE_RENAME,
    ADM_ACT_EMOJI_POLICY,
    ADM_ACT_RETENTION_SAVE,
    ADM_ACT_DEFAULT_QUOTA,
    ADM_ACT_RUN_GC,
    ADM_ACT_EXPORT_WORKSPACE,
    ADM_ACT_REPORT_SELECT,
    ADM_ACT_REPORT_RESOLVE,
    ADM_ACT_REPORT_SHOW_RESOLVED,
    ADM_ACT_AUDIT_OLDER,
    ADM_ACT_BARRIER_SET,
    ADM_ACT_REPORT_REASON,
    ADM_ACT_BOT_NEW_SCOPE,
    ADM_ACT_BOT_CREATE,
    ADM_ACT_BOT_SELECT,
    ADM_ACT_BOT_SCOPE_TOGGLE,
    ADM_ACT_BOT_SCOPES_SAVE,
    ADM_ACT_BOT_ROTATE,
    ADM_ACT_BOT_REVOKE,
    ADM_ACT_BOT_CHANNEL,
    ADM_ACT_WEBHOOK_CREATE,
    ADM_ACT_WEBHOOK_REVOKE,
    ADM_ACT_WARNING_VIEW,
    ADM_ACT_WARNING_DISMISS,
} AdminAction;

static inline uint32_t admin_action_index(AdminAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

#define APP_ADMIN_MAX_USERS    200u
#define APP_ADMIN_MAX_AUDIT    200u
#define APP_ADMIN_MAX_REPORTS  100u
#define APP_ADMIN_MAX_BARRIERS 64u
#define APP_ADMIN_AUDIT_PAGE   50u
#define APP_ADMIN_REPORT_TEXT  1024u
#define APP_ADMIN_RESULT_BYTES 256u
#define APP_MOD_WARNINGS_MAX   16u

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t by_user_id;
    int64_t received_at_ms;
    char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
} AppModWarning;

typedef struct {
    AppModWarning *items;
    uint32_t count;
    uint32_t cap;
    uint64_t next_id;
} AppModWarnings;

typedef struct {
    uint64_t user_id;
    ProtoRole role;
    uint8_t flags;
    uint32_t session_count;
    uint64_t stored_bytes;
    uint64_t quota_bytes;
    int64_t created_at_ms;
    char name[PROTO_MAX_NAME_BYTES + 1];
} AdminUserRow;

typedef struct {
    uint64_t entry_id;
    int64_t at_ms;
    uint64_t actor_id;
    uint16_t action;
    uint8_t target_kind;
    uint64_t target_id;
    char detail[PROTO_MAX_AUDIT_DETAIL_BYTES + 1];
    char hash_prefix[17];
} AdminAuditRow;

typedef struct {
    uint64_t report_id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t reporter_id;
    uint64_t author_id;
    ProtoReportReason reason;
    ProtoReportStatus status;
    int64_t created_at_ms;
    char note[PROTO_MAX_REPORT_NOTE_BYTES + 1];
    bool has_copy;
    char copy[APP_ADMIN_REPORT_TEXT + 1];
} AdminReportRow;

typedef struct {
    bool is_up;
    char label[PROTO_MAX_PEER_LABEL_BYTES + 1];
} AdminFedPeer;

typedef struct {
    uint64_t db_bytes;
    uint64_t segment_bytes;
    uint64_t segment_records;
    uint64_t blob_bytes;
    uint32_t blob_files;
    uint32_t user_count;
    uint32_t channel_count;
    uint64_t default_quota_bytes;
    uint32_t retention_days;
    uint32_t retention_rules;
    ProtoEmojiPolicy emoji_policy;
    uint32_t open_reports;
    int64_t last_gc_at_ms;
    uint64_t last_gc_bytes;
    bool has_health;
    uint8_t health_flags;
    uint32_t users_online;
    uint32_t connections_active;
    uint32_t huddles_active;
    uint64_t uptime_seconds;
    uint64_t resident_memory_bytes;
    uint64_t sqlite_wal_bytes;
    uint64_t last_backup_unix;
    uint64_t tls_cert_expiry_unix;
    uint8_t fed_peer_count;
    AdminFedPeer fed_peers[PROTO_MAX_FED_PEERS];
} AdminStats;

#define APP_ADMIN_MAX_BOTS       200u
#define APP_ADMIN_MAX_WEBHOOKS   256u
#define APP_ADMIN_MAX_DELIVERIES 64u

typedef struct {
    uint64_t user_id;
    uint32_t scopes;
    bool is_online;
    bool is_revoked;
    uint32_t channel_count;
    uint32_t command_count;
    char name[PROTO_MAX_NAME_BYTES + 1];
} AdminBotRow;

typedef struct {
    uint64_t webhook_id;
    uint64_t bot_id;
    uint64_t channel_id;
    int64_t last_used_ms;
    uint32_t delivered;
    uint32_t failed;
    char label[PROTO_MAX_NAME_BYTES + 1];
} AdminWebhookRow;

typedef struct {
    int64_t at_ms;
    ProtoDeliveryKind kind;
    uint64_t bot_id;
    uint64_t channel_id;
    char detail[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
} AdminDeliveryRow;

typedef struct {
    AdminBotRow bots[APP_ADMIN_MAX_BOTS];
    uint32_t bot_count;
    AdminWebhookRow webhooks[APP_ADMIN_MAX_WEBHOOKS];
    uint32_t webhook_count;
    AdminDeliveryRow deliveries[APP_ADMIN_MAX_DELIVERIES];
    uint32_t delivery_count;
    uint64_t selected_bot_id;
    uint32_t edit_scopes;
    uint32_t new_scopes;
} AdminApps;

typedef struct {
    AdminTab tab;
    AdminApps apps;
    AdminUserRow users[APP_ADMIN_MAX_USERS];
    uint32_t user_count;
    bool has_more_users;
    uint64_t users_cursor;
    uint64_t selected_user_id;
    uint64_t selected_channel_id;
    uint64_t selected_emote_id;
    bool has_stats;
    AdminStats stats;
    AdminReportRow reports[APP_ADMIN_MAX_REPORTS];
    uint32_t report_count;
    bool should_show_resolved;
    uint64_t selected_report_id;
    AdminAuditRow audit[APP_ADMIN_MAX_AUDIT];
    uint32_t audit_count;
    bool has_more_audit;
    uint64_t audit_cursor;
    uint64_t barriers[APP_ADMIN_MAX_BARRIERS][2];
    uint32_t barrier_count;
    bool is_listing_barriers;
    bool is_busy;
    char result[APP_ADMIN_RESULT_BYTES];
    bool is_result_error;
    uint64_t report_channel_id;
    uint64_t report_message_id;
    ProtoReportReason report_reason;
} AppAdmin;

ErrCode app_admin_init(AppState *state);
AppAdmin *app_admin_ensure(AppState *state);
void app_admin_shutdown(AppState *state);
void app_admin_on_net_event(AppState *state, NetEvent *evt);
void app_admin_on_disconnected(AppState *state);
ProtoRole app_self_role(const AppState *state);
bool app_is_admin(const AppState *state);
bool app_compliance_badge_shown(const AppState *state);
bool app_may_post(const AppState *state, const DirChannel *channel,
                  bool is_thread_reply);
void app_admin_open(AppState *state);
void app_admin_send(AppState *state, ProtoAdminOp op, uint64_t target, uint64_t target2, uint32_t value, StrSlice text);
void app_admin_apps_load(AppState *state);
void app_admin_apps_on_event(AppState *state, const NetEvent *evt);
void app_admin_apps_on_list_done(AppState *state, const NetEvent *evt);
bool app_admin_apps_on_result(AppState *state, NetEvent *evt);
void app_admin_apps_on_action(AppState *state, AdminAction action, uint32_t param);
void app_admin_on_action(AppState *state, AdminAction action, uint32_t param);
uint32_t app_admin_field_count(const AppState *state);
void app_admin_submit(AppState *state);
void app_report_open(AppState *state, uint32_t row);
const AppModWarning *app_admin_active_warning(const AppState *state);
uint32_t app_admin_warning_count(const AppState *state);
void app_admin_warning_view(AppState *state);
void app_admin_warning_dismiss(AppState *state);

#endif
