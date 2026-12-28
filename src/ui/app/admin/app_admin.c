#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/report_seal.h"
#include "ui/app/app_internal.h"

#define APP_REPORT_PLAIN_MAX 4096u

ErrCode app_admin_init(AppState *state) {
    state->admin = NULL;
    state->mod_warnings = (AppModWarnings){.next_id = 1u};
    return ERR_OK;
}

AppAdmin *app_admin_ensure(AppState *state) {
    if (state == NULL) {
        return NULL;
    }
    if (state->admin == NULL) {
        state->admin = calloc(1, sizeof(AppAdmin));
        if (state->admin != NULL) {
            state->admin->report_reason = PROTO_REPORT_SPAM;
        }
    }
    return state->admin;
}

void app_admin_shutdown(AppState *state) {
    if (state->mod_warnings.items != NULL) {
        crypto_wipe(state->mod_warnings.items, state->mod_warnings.cap * sizeof(AppModWarning));
        free(state->mod_warnings.items);
        state->mod_warnings = (AppModWarnings){0};
    }
    if (state->admin == NULL) {
        return;
    }
    crypto_wipe(state->admin, sizeof(*state->admin));
    free(state->admin);
    state->admin = NULL;
}

void app_admin_on_disconnected(AppState *state) {
    if (state->admin != NULL) {
        state->admin->is_busy = false;
        state->admin->is_listing_barriers = false;
    }
}

ProtoRole app_self_role(const AppState *state) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    return (self != NULL) ? self->role : PROTO_ROLE_MEMBER;
}

bool app_is_admin(const AppState *state) {
    ProtoRole role = app_self_role(state);
    return role == PROTO_ROLE_ADMIN || role == PROTO_ROLE_OWNER;
}

bool app_compliance_badge_shown(const AppState *state) {
    const AppWorkspaceInfo *info = &state->workspace;
    if (!info->has_info) {
        return false;
    }
    bool is_v19 = (info->features & (uint32_t)PROTO_FEATURE_ADMIN) != 0;
    return info->compliance_flags != 0 || (is_v19 && !info->is_policy_verified);
}

static bool app_is_channel_manager(const DirChannel *channel, uint64_t user_id) {
    for (uint8_t i = 0; i < channel->manager_count; i++) {
        if (channel->manager_ids[i] == user_id) {
            return true;
        }
    }
    return false;
}

bool app_may_post(const AppState *state, const DirChannel *channel, bool is_thread_reply) {
    if (channel == NULL || channel->dm_peer_id != 0 || channel->is_group_dm) {
        return true;
    }
    bool is_privileged = app_is_admin(state) || channel->creator_id == state->self_user_id ||
                         app_is_channel_manager(channel, state->self_user_id);
    switch (channel->posting_policy) {
    case PROTO_POST_EVERYONE:              return true;
    case PROTO_POST_MANAGERS:              return is_privileged;
    case PROTO_POST_MANAGERS_THREADS_OPEN: return is_privileged || is_thread_reply;
    }
    return is_privileged;
}

static void app_admin_result(AppState *state, bool is_error, const char *text) {
    AppAdmin *admin = state->admin;
    snprintf(admin->result, sizeof(admin->result), "%s", text);
    admin->is_result_error = is_error;
    state->needs_redraw = true;
}

static const char *app_admin_error_text(ErrCode err) {
    switch (err) {
    case ERR_FORBIDDEN:      return "Not allowed";
    case ERR_NOT_FOUND:      return "No longer exists";
    case ERR_INVALID_ARG:    return "The server refused these values";
    case ERR_BUSY:           return "The server could not do it now";
    case ERR_LIMIT_REACHED:  return "A limit was reached";
    case ERR_ARCHIVED:       return "The channel is archived";
    case ERR_NAME_TAKEN:     return "That name is taken";
    case ERR_EMOTE_EXISTS:   return "That emote name is taken";
    case ERR_UNAVAILABLE:    return "Incoming webhooks are off: enable [webhooks] in the server configuration";
    case ERR_RATE_LIMITED:   return "Too many requests: wait a moment";
    default:                 return err_str(err);
    }
}

static void app_admin_on_failure(AppState *state, const NetEvent *evt) {
    char text[APP_ADMIN_RESULT_BYTES];
    const char *why = evt->data.admin_result.text;
    snprintf(text, sizeof(text), "%s%s%s.", app_admin_error_text(evt->data.admin_result.error),
             (why[0] != '\0') ? ": " : "", why);
    app_admin_result(state, true, text);
}

static void app_admin_on_reset_code(AppState *state, NetEvent *evt) {
    char *code = evt->data.admin_result.text;
    bool is_copied = code[0] != '\0' && SDL_SetClipboardText(code);
    crypto_wipe(code, sizeof(evt->data.admin_result.text));
    app_admin_result(state, !is_copied,
                     is_copied ? "Reset code copied to the clipboard. Send it privately; it works once."
                               : "Could not copy the reset code. Ask for a new one.");
}

static void app_admin_on_result(AppState *state, NetEvent *evt) {
    AppAdmin *admin = state->admin;
    uint8_t op = evt->data.admin_result.op;
    if (op == 0) {
        return;
    }
    if (op == (uint8_t)PROTO_ADMIN_LIST_BARRIERS && evt->data.admin_result.error == ERR_OK) {
        if (admin->is_listing_barriers && admin->barrier_count < APP_ADMIN_MAX_BARRIERS) {
            admin->barriers[admin->barrier_count][0] = evt->data.admin_result.target_id;
            admin->barriers[admin->barrier_count][1] = evt->data.admin_result.value;
            admin->barrier_count++;
        }
        return;
    }
    admin->is_busy = false;
    if (evt->data.admin_result.error != ERR_OK) {
        app_admin_on_failure(state, evt);
        return;
    }
    if (op == (uint8_t)PROTO_ADMIN_RESET_CODE) {
        app_admin_on_reset_code(state, evt);
        return;
    }
    if (!app_admin_apps_on_result(state, evt)) {
        app_admin_after_success(state, (ProtoAdminOp)op, evt);
    }
}

static void app_admin_on_user(AppState *state, const NetEvent *evt) {
    AppAdmin *admin = state->admin;
    uint32_t slot = admin->user_count;
    for (uint32_t i = 0; i < admin->user_count; i++) {
        if (admin->users[i].user_id == evt->data.admin_user.user_id) {
            slot = i;
            break;
        }
    }
    if (slot >= APP_ADMIN_MAX_USERS) {
        return;
    }
    AdminUserRow *row = &admin->users[slot];
    row->user_id = evt->data.admin_user.user_id;
    row->role = evt->data.admin_user.role;
    row->flags = evt->data.admin_user.flags;
    row->session_count = evt->data.admin_user.session_count;
    row->stored_bytes = evt->data.admin_user.stored_bytes;
    row->quota_bytes = evt->data.admin_user.quota_bytes;
    row->created_at_ms = evt->data.admin_user.created_at_ms;
    snprintf(row->name, sizeof(row->name), "%s", evt->data.admin_user.name);
    if (slot == admin->user_count) {
        admin->user_count++;
    }
}

static void app_admin_on_audit(AppState *state, const NetEvent *evt) {
    AppAdmin *admin = state->admin;
    if (admin->audit_count >= APP_ADMIN_MAX_AUDIT) {
        return;
    }
    AdminAuditRow *row = &admin->audit[admin->audit_count++];
    memset(row, 0, sizeof(*row));
    row->entry_id = evt->data.admin_audit.entry_id;
    row->at_ms = evt->data.admin_audit.at_ms;
    row->actor_id = evt->data.admin_audit.actor_id;
    row->action = evt->data.admin_audit.action;
    row->target_kind = evt->data.admin_audit.target_kind;
    row->target_id = evt->data.admin_audit.target_id;
    snprintf(row->detail, sizeof(row->detail), "%s", evt->data.admin_audit.detail);
    for (uint32_t i = 0; i < 8u; i++) {
        snprintf(&row->hash_prefix[i * 2u], 3, "%02x", (unsigned)evt->data.admin_audit.hash[i]);
    }
}

static void app_admin_open_copy(AppState *state, AdminReportRow *row, const NetEvent *evt) {
    row->has_copy = false;
    if (!state->e2ee.has_identity || evt->data.admin_report.sealed_len == 0) {
        return;
    }
    static uint8_t plain[APP_REPORT_PLAIN_MAX];
    size_t plain_len = 0;
    const E2eeIdentity *me = &state->e2ee.identity;
    ErrCode err = report_open(state->self_user_id, me->pub.x25519_pk, me->x25519_sk, row->channel_id,
                              row->message_id, bytes_make(evt->data.admin_report.sealed, evt->data.admin_report.sealed_len),
                              plain, sizeof(plain), &plain_len);
    if (err == ERR_OK && utf8_is_valid((const char *)plain, plain_len)) {
        size_t len = utf8_floor_boundary((const char *)plain, plain_len, APP_ADMIN_REPORT_TEXT);
        StrSlice shown = app_display_text(str_make((const char *)plain, len), row->copy, sizeof(row->copy));
        if (shown.ptr != row->copy) {
            snprintf(row->copy, sizeof(row->copy), "%.*s", (int)shown.len, shown.ptr);
        }
        row->has_copy = true;
    } else if (err == ERR_CRYPTO) {
        LOG_WARN("a report copy did not open (tampered or for another message)");
    }
    crypto_wipe(plain, sizeof(plain));
}

static AdminReportRow *app_admin_report_slot(AppAdmin *admin, uint64_t report_id) {
    for (uint32_t i = 0; i < admin->report_count; i++) {
        if (admin->reports[i].report_id == report_id) {
            return &admin->reports[i];
        }
    }
    if (admin->report_count >= APP_ADMIN_MAX_REPORTS) {
        return NULL;
    }
    return &admin->reports[admin->report_count++];
}

static void app_admin_on_report(AppState *state, const NetEvent *evt) {
    AppAdmin *admin = state->admin;
    AdminReportRow *row = app_admin_report_slot(admin, evt->data.admin_report.report_id);
    if (row == NULL) {
        return;
    }
    crypto_wipe(row, sizeof(*row));
    row->report_id = evt->data.admin_report.report_id;
    row->channel_id = evt->data.admin_report.channel_id;
    row->message_id = evt->data.admin_report.message_id;
    row->reporter_id = evt->data.admin_report.reporter_id;
    row->author_id = evt->data.admin_report.author_id;
    row->reason = evt->data.admin_report.reason;
    row->status = evt->data.admin_report.status;
    row->created_at_ms = evt->data.admin_report.created_at_ms;
    snprintf(row->note, sizeof(row->note), "%s", evt->data.admin_report.note);
    app_admin_open_copy(state, row, evt);
}

static void app_admin_on_stats(AppState *state, const NetEvent *evt) {
    AdminStats *s = &state->admin->stats;
    memset(s, 0, sizeof(*s));
    s->db_bytes = evt->data.admin_stats.db_bytes;
    s->segment_bytes = evt->data.admin_stats.segment_bytes;
    s->segment_records = evt->data.admin_stats.segment_records;
    s->blob_bytes = evt->data.admin_stats.blob_bytes;
    s->blob_files = evt->data.admin_stats.blob_files;
    s->user_count = evt->data.admin_stats.user_count;
    s->channel_count = evt->data.admin_stats.channel_count;
    s->default_quota_bytes = evt->data.admin_stats.default_quota_bytes;
    s->retention_days = evt->data.admin_stats.retention_days;
    s->retention_rules = evt->data.admin_stats.retention_rules;
    s->emoji_policy = evt->data.admin_stats.emoji_policy;
    s->open_reports = evt->data.admin_stats.open_reports;
    s->last_gc_at_ms = evt->data.admin_stats.last_gc_at_ms;
    s->last_gc_bytes = evt->data.admin_stats.last_gc_bytes;
    s->has_health = evt->data.admin_stats.has_health;
    if (s->has_health) {
        s->health_flags = evt->data.admin_stats.health_flags;
        s->users_online = evt->data.admin_stats.users_online;
        s->connections_active = evt->data.admin_stats.connections_active;
        s->huddles_active = evt->data.admin_stats.huddles_active;
        s->uptime_seconds = evt->data.admin_stats.uptime_seconds;
        s->resident_memory_bytes = evt->data.admin_stats.resident_memory_bytes;
        s->sqlite_wal_bytes = evt->data.admin_stats.sqlite_wal_bytes;
        s->last_backup_unix = evt->data.admin_stats.last_backup_unix;
        s->tls_cert_expiry_unix = evt->data.admin_stats.tls_cert_expiry_unix;
        uint8_t n = evt->data.admin_stats.fed_peer_count;
        if (n > PROTO_MAX_FED_PEERS) {
            n = PROTO_MAX_FED_PEERS;
        }
        s->fed_peer_count = n;
        for (uint8_t i = 0; i < n; i++) {
            s->fed_peers[i].is_up = evt->data.admin_stats.fed_peers[i].is_up;
            snprintf(s->fed_peers[i].label, sizeof(s->fed_peers[i].label), "%s",
                     evt->data.admin_stats.fed_peers[i].label);
        }
    }
    state->admin->has_stats = true;
    state->admin->is_busy = false;
}

static void app_admin_on_list_done(AppState *state, const NetEvent *evt) {
    AppAdmin *admin = state->admin;
    admin->is_busy = false;
    switch ((ProtoAdminOp)evt->data.admin_list_done.op) {
    case PROTO_ADMIN_LIST_USERS:
        admin->has_more_users = evt->data.admin_list_done.has_more;
        admin->users_cursor = evt->data.admin_list_done.next_cursor;
        break;
    case PROTO_ADMIN_AUDIT_QUERY:
        admin->has_more_audit = evt->data.admin_list_done.has_more;
        admin->audit_cursor = evt->data.admin_list_done.next_cursor;
        break;
    case PROTO_ADMIN_LIST_BARRIERS:
        admin->is_listing_barriers = false;
        break;
    case PROTO_ADMIN_BOT_LIST:
    case PROTO_ADMIN_WEBHOOK_LIST:
        app_admin_apps_on_list_done(state, evt);
        break;
    default:
        break;
    }
}

static void app_admin_on_removed(AppState *state, uint64_t channel_id, uint64_t message_id) {
    store_moderate_message(state->store, message_id);
    if (channel_id == state->active_channel_id) {
        int64_t idx = mw_find(&state->window, message_id);
        if (idx >= 0) {
            uint64_t parent_id = state->window.items[idx].parent_id;
            mw_apply_delete(&state->window, message_id);
            if (parent_id != 0) {
                mw_dec_reply_count(&state->window, parent_id);
            }
        }
    }
    if (state->thread.is_open && state->thread.channel_id == channel_id) {
        if (state->thread.root_id == message_id) {
            state->thread.root_is_deleted = true;
            crypto_wipe(state->thread.root_body, sizeof(state->thread.root_body));
            state->thread.root_body_len = 0;
            state->thread.root_has_attachment = false;
        } else {
            mw_apply_delete(&state->thread.window, message_id);
        }
    }
}

static int64_t app_admin_wall_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static void app_admin_copy_note(StrSlice raw, char out[PROTO_MAX_REPORT_NOTE_BYTES + 1]) {
    if (raw.len == 0 || !utf8_is_valid(raw.ptr, raw.len)) {
        out[0] = '\0';
        return;
    }
    char clean[PROTO_MAX_REPORT_NOTE_BYTES + 1];
    StrSlice shown = app_display_text(raw, clean, sizeof(clean));
    size_t len = utf8_floor_boundary(shown.ptr, shown.len, PROTO_MAX_REPORT_NOTE_BYTES);
    if (len > 0) {
        memcpy(out, shown.ptr, len);
    }
    out[len] = '\0';
}

static bool app_admin_warnings_push(AppState *state, const AppModWarning *warning) {
    AppModWarnings *list = &state->mod_warnings;
    if (list->items == NULL) {
        list->items = calloc(APP_MOD_WARNINGS_MAX, sizeof(AppModWarning));
        if (list->items == NULL) {
            return false;
        }
        list->cap = APP_MOD_WARNINGS_MAX;
    }
    if (list->count >= list->cap) {
        uint64_t dropped_id = list->items[0].id;
        memmove(&list->items[0], &list->items[1], (list->cap - 1u) * sizeof(AppModWarning));
        list->count = list->cap - 1u;
        if (state->store != NULL && dropped_id != 0) {
            store_delete_moderation_warning(state->store, dropped_id);
        }
    }
    list->items[list->count++] = *warning;
    return true;
}

void app_admin_on_stored_warning(const DbModWarning *warning, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || warning == NULL || warning->id == 0 || warning->channel_id == 0) {
        return;
    }
    AppModWarning item = {
        .id = warning->id,
        .channel_id = warning->channel_id,
        .message_id = warning->message_id,
        .by_user_id = warning->by_user_id,
        .received_at_ms = warning->received_at_ms,
    };
    app_admin_copy_note(str_from_cstr(warning->note), item.note);
    if (app_admin_warnings_push(state, &item) && warning->id >= state->mod_warnings.next_id) {
        state->mod_warnings.next_id = warning->id + 1u;
    }
}

static void app_admin_on_warning(AppState *state, const NetEvent *evt) {
    if (evt->data.moderation.channel_id == 0) {
        return;
    }
    if (state->mod_warnings.next_id == 0) {
        state->mod_warnings.next_id = 1u;
    }
    AppModWarning item = {
        .id = state->mod_warnings.next_id++,
        .channel_id = evt->data.moderation.channel_id,
        .message_id = evt->data.moderation.message_id,
        .by_user_id = evt->data.moderation.by_user_id,
        .received_at_ms = app_admin_wall_ms(),
    };
    app_admin_copy_note(str_from_cstr(evt->data.moderation.note), item.note);
    if (!app_admin_warnings_push(state, &item)) {
        return;
    }
    if (state->store != NULL) {
        DbModWarning row = {
            .id = item.id,
            .channel_id = item.channel_id,
            .message_id = item.message_id,
            .by_user_id = item.by_user_id,
            .received_at_ms = item.received_at_ms,
        };
        snprintf(row.note, sizeof(row.note), "%s", item.note);
        ErrCode err = store_add_moderation_warning(state->store, &row);
        if (err != ERR_OK) {
            LOG_WARN("could not persist a moderation warning: %s", err_str(err));
        }
    }
    app_notify_on_moderation_warning(state, item.channel_id, item.message_id, str_from_cstr(item.note));
}

const AppModWarning *app_admin_active_warning(const AppState *state) {
    if (state == NULL || state->mod_warnings.items == NULL || state->mod_warnings.count == 0) {
        return NULL;
    }
    return &state->mod_warnings.items[0];
}

uint32_t app_admin_warning_count(const AppState *state) {
    return (state != NULL) ? state->mod_warnings.count : 0u;
}

void app_admin_warning_view(AppState *state) {
    const AppModWarning *w = app_admin_active_warning(state);
    if (w == NULL || w->message_id == 0 || dir_find_channel(&state->dir, w->channel_id) == NULL) {
        return;
    }
    app_jump_to_message(state, w->channel_id, w->message_id);
}

void app_admin_warning_dismiss(AppState *state) {
    if (state == NULL || state->mod_warnings.items == NULL || state->mod_warnings.count == 0) {
        return;
    }
    AppModWarnings *list = &state->mod_warnings;
    uint64_t id = list->items[0].id;
    if (list->count > 1u) {
        memmove(&list->items[0], &list->items[1], (list->count - 1u) * sizeof(AppModWarning));
    }
    list->count--;
    crypto_wipe(&list->items[list->count], sizeof(AppModWarning));
    if (state->store != NULL && id != 0) {
        ErrCode err = store_delete_moderation_warning(state->store, id);
        if (err != ERR_OK) {
            LOG_WARN("could not remove a dismissed moderation warning: %s", err_str(err));
        }
    }
    state->needs_redraw = true;
}

static void app_admin_on_moderation(AppState *state, const NetEvent *evt) {
    switch (evt->data.moderation.kind) {
    case PROTO_MODERATION_MESSAGE_REMOVED:
        app_admin_on_removed(state, evt->data.moderation.channel_id, evt->data.moderation.message_id);
        break;
    case PROTO_MODERATION_WARNING:
        app_admin_on_warning(state, evt);
        break;
    }
}

void app_admin_on_net_event(AppState *state, NetEvent *evt) {
    if (evt->type == NET_EVT_MODERATION) {
        app_admin_on_moderation(state, evt);
        state->needs_redraw = true;
        return;
    }
    if (app_admin_ensure(state) == NULL) {
        return;
    }
    switch (evt->type) {
    case NET_EVT_ADMIN_RESULT:    app_admin_on_result(state, evt); break;
    case NET_EVT_ADMIN_USER:      app_admin_on_user(state, evt); break;
    case NET_EVT_ADMIN_AUDIT:     app_admin_on_audit(state, evt); break;
    case NET_EVT_ADMIN_REPORT:    app_admin_on_report(state, evt); break;
    case NET_EVT_ADMIN_STATS:     app_admin_on_stats(state, evt); break;
    case NET_EVT_ADMIN_LIST_DONE: app_admin_on_list_done(state, evt); break;
    case NET_EVT_ADMIN_BOT:
    case NET_EVT_ADMIN_WEBHOOK:
    case NET_EVT_ADMIN_DELIVERY:  app_admin_apps_on_event(state, evt); break;
    case NET_EVT_MODERATION:      app_admin_on_moderation(state, evt); break;
    default:                      break;
    }
    state->needs_redraw = true;
}

void app_report_open(AppState *state, uint32_t row) {
    if (row >= state->window.count || app_admin_ensure(state) == NULL) {
        return;
    }
    const ChatMessage *msg = &state->window.items[row];
    if (msg->id == 0 || mw_id_is_pending(msg->id) || msg->is_deleted) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    state->admin->report_channel_id = state->active_channel_id;
    state->admin->report_message_id = msg->id;
    state->admin->report_reason = PROTO_REPORT_SPAM;
    app_modal_open(state, MODAL_REPORT);
}

static size_t app_report_recipients(const AppState *state, ReportRecipient *out, size_t cap) {
    size_t n = 0;
    for (int pass = 0; pass < 2; pass++) {
        ProtoRole wanted = (pass == 0) ? PROTO_ROLE_OWNER : PROTO_ROLE_ADMIN;
        for (size_t i = 0; i < state->dir.user_count && n < cap; i++) {
            const DirUser *u = &state->dir.users[i];
            if (u->role == wanted && u->has_e2ee_key && !u->is_deactivated && !u->is_remote) {
                out[n].user_id = u->id;
                memcpy(out[n].x25519_pk, u->e2ee_key.x25519_pk, REPORT_SEAL_X25519_BYTES);
                n++;
            }
        }
    }
    return n;
}

static size_t app_report_plain(const AppState *state, const ChatMessage *msg, char *out, size_t cap) {
    StrSlice author = mw_msg_author(&state->window, msg);
    StrSlice body = mw_msg_body(&state->window, msg);
    size_t body_len = utf8_floor_boundary(body.ptr, body.len, REPORT_SEAL_MAX_PLAIN / 2u);
    int n = snprintf(out, cap, "@%.*s: %.*s%s", (int)author.len, author.ptr, (int)body_len, body.ptr,
                     msg->has_attachment ? " [attachment]" : "");
    if (n <= 0) {
        return 0;
    }
    return utf8_floor_boundary(out, ((size_t)n < cap) ? (size_t)n : cap - 1u, cap - 1u);
}

static ErrCode app_report_seal(const AppState *state, const ChatMessage *msg, uint8_t *sealed, size_t cap,
                               size_t *out_len) {
    *out_len = 0;
    ReportRecipient recipients[REPORT_SEAL_MAX_RECIPIENTS];
    size_t count = app_report_recipients(state, recipients, REPORT_SEAL_MAX_RECIPIENTS);
    if (count == 0) {
        return ERR_OK;
    }
    static char plain[REPORT_SEAL_MAX_PLAIN];
    size_t plain_len = app_report_plain(state, msg, plain, sizeof(plain));
    ErrCode err = report_seal(recipients, count, state->admin->report_channel_id, msg->id,
                              bytes_make((const uint8_t *)plain, plain_len), sealed, cap, out_len);
    crypto_wipe(plain, sizeof(plain));
    return err;
}

void app_report_submit(AppState *state) {
    AppAdmin *admin = state->admin;
    int64_t idx = mw_find(&state->window, admin->report_message_id);
    if (idx < 0 || state->active_channel_id != admin->report_channel_id) {
        snprintf(state->modal_error, sizeof(state->modal_error), "That message is no longer on screen.");
        return;
    }
    static uint8_t sealed[PROTO_MAX_REPORT_SEALED_BYTES];
    size_t sealed_len = 0;
    ErrCode err = app_report_seal(state, &state->window.items[idx], sealed, sizeof(sealed), &sealed_len);
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        StrSlice note = input_edit_trimmed(&state->modal_inputs[0]);
        err = net_command_make_report(admin->report_channel_id, admin->report_message_id, admin->report_reason,
                                      note, bytes_make(sealed, sealed_len), &cmd);
    }
    if (err != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Could not prepare the report (%s).", err_str(err));
        return;
    }
    app_send_command(state, &cmd);
    app_modal_close(state);
}
