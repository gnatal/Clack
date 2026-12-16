#ifndef CLACK_UI_APP_ADMIN_H
#define CLACK_UI_APP_ADMIN_H

// Part 21 client state: the in-app Admin Console (MODAL_ADMIN), the Report
// Message dialog (MODAL_REPORT) and the workspace's compliance mode.
//
// Owned by AppState (AppState.admin, heap) on the main thread. Only pure
// modules are included here, so components may read it. Every action here
// is only a request: the hub re-checks the caller's role for each one.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/protocol.h"

typedef enum {
    ADMIN_TAB_USERS,
    ADMIN_TAB_CHANNELS,
    ADMIN_TAB_INVITES,     // Sign-up mode and invite links.
    ADMIN_TAB_EMOTES,
    ADMIN_TAB_STORAGE,     // Usage, quotas, retention, export.
    ADMIN_TAB_MODERATION,  // The report queue.
    ADMIN_TAB_AUDIT,
    ADMIN_TAB_COMPLIANCE,  // Compliance mode and information barriers.
    ADMIN_TAB_COUNT,
} AdminTab;

// Buttons of the console: one hit kind carries the action and its parameter
// (admin_action_index), as Parts 15 and 16 do.
typedef enum {
    ADM_ACT_OPEN = 1,          // The sidebar's Admin Console tool.
    ADM_ACT_TAB,               // param = AdminTab.
    ADM_ACT_REFRESH,
    ADM_ACT_MORE,              // Next page of the current list.
    ADM_ACT_USER_SELECT,       // param = users index.
    ADM_ACT_USER_ROLE,         // param = ProtoRole (selected user).
    ADM_ACT_USER_DEACTIVATE,
    ADM_ACT_USER_REACTIVATE,
    ADM_ACT_USER_RESET_CODE,
    ADM_ACT_USER_REVOKE,
    ADM_ACT_USER_QUOTA,        // MiB from field 1.
    ADM_ACT_USER_EXPORT,
    ADM_ACT_CHANNEL_SELECT,    // param = AppChannels.directory index.
    ADM_ACT_CHANNEL_POSTING,   // param = ProtoPostingPolicy.
    ADM_ACT_CHANNEL_ARCHIVE,   // param = 1 archive / 0 unarchive.
    ADM_ACT_CHANNEL_DELETE,
    ADM_ACT_CHANNEL_MANAGER,   // param = 1 add / 0 remove; user name in field 1.
    ADM_ACT_CHANNEL_RETENTION, // Days from field 2 (empty = follow workspace).
    ADM_ACT_INVITE_CREATE,
    ADM_ACT_EMOTE_SELECT,      // param = emote table index.
    ADM_ACT_EMOTE_DELETE,
    ADM_ACT_EMOTE_RENAME,      // New name from field 0.
    ADM_ACT_EMOJI_POLICY,      // param = ProtoEmojiPolicy.
    ADM_ACT_RETENTION_SAVE,    // Workspace days from field 0.
    ADM_ACT_DEFAULT_QUOTA,     // MiB from field 1.
    ADM_ACT_RUN_GC,
    ADM_ACT_EXPORT_WORKSPACE,
    ADM_ACT_REPORT_SELECT,     // param = reports index.
    ADM_ACT_REPORT_RESOLVE,    // param = ProtoReportAction; note from field 0.
    ADM_ACT_REPORT_SHOW_RESOLVED,
    ADM_ACT_AUDIT_OLDER,
    ADM_ACT_BARRIER_SET,       // param = 1 set / 0 clear; groups from fields 0 and 1.
    // MODAL_REPORT.
    ADM_ACT_REPORT_REASON,     // param = ProtoReportReason.
} AdminAction;

static inline uint32_t admin_action_index(AdminAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

#define APP_ADMIN_MAX_USERS    200u
#define APP_ADMIN_MAX_AUDIT    200u
#define APP_ADMIN_MAX_REPORTS  100u
#define APP_ADMIN_MAX_BARRIERS 64u
#define APP_ADMIN_AUDIT_PAGE   50u
#define APP_ADMIN_REPORT_TEXT  1024u  // Decrypted copy shown in the queue (cut).
#define APP_ADMIN_RESULT_BYTES 192u

typedef struct {
    uint64_t user_id;
    ProtoRole role;
    uint8_t flags;  // ProtoAdminUserFlags.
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
    char hash_prefix[17];  // First 8 bytes of the chain hash, hex.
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
    bool has_copy;         // The sealed copy opened with our identity key.
    bool is_copy_missing;  // Sealed before we were an admin, or none sent.
    char copy[APP_ADMIN_REPORT_TEXT + 1];
} AdminReportRow;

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
} AdminStats;

typedef struct {
    AdminTab tab;
    // Users.
    AdminUserRow users[APP_ADMIN_MAX_USERS];
    uint32_t user_count;
    bool has_more_users;
    uint64_t users_cursor;
    uint64_t selected_user_id;
    // Channels (rows live in AppChannels.directory, listed with LIST_CHANNELS).
    uint64_t selected_channel_id;
    // Emotes.
    uint64_t selected_emote_id;
    // Storage.
    bool has_stats;
    AdminStats stats;
    // Moderation.
    AdminReportRow reports[APP_ADMIN_MAX_REPORTS];
    uint32_t report_count;
    bool should_show_resolved;
    uint64_t selected_report_id;
    // Audit (newest first).
    AdminAuditRow audit[APP_ADMIN_MAX_AUDIT];
    uint32_t audit_count;
    bool has_more_audit;
    uint64_t audit_cursor;
    // Information barriers (pairs of user group ids).
    uint64_t barriers[APP_ADMIN_MAX_BARRIERS][2];
    uint32_t barrier_count;
    bool is_listing_barriers;
    // The last answer, for the status line.
    bool is_busy;
    ProtoAdminOp pending_op;
    char result[APP_ADMIN_RESULT_BYTES];
    bool is_result_error;
    // MODAL_REPORT: the message being reported.
    uint64_t report_channel_id;
    uint64_t report_message_id;
    ProtoReportReason report_reason;
} AppAdmin;

#endif
