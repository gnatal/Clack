#include "ui/components/dialogs/admin_console.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ui/render/clay_util.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/chat/input_bar.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

static void ac_text(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = (font == FONT_ID_BOLD) ? FONT_SIZE_BODY : FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void ac_small(StrSlice text, Clay_Color color) {
    ac_text(text, FONT_ID_SMALL, color);
}

static void ac_heading(const char *text) {
    ac_text(str_from_cstr(text), FONT_ID_SMALL_BOLD, THEME_TEXT);
}

static void ac_control(AdminAction action, uint32_t param, StrSlice label, bool is_filled, bool is_selected) {
    Clay_ElementId id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(action, param));
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = is_filled ? THEME_BUTTON : (Clay_Color){0};
    if (is_selected) {
        bg = THEME_ROW_ACTIVE;
    } else if (is_hover) {
        bg = is_filled ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    }
    Clay_Color fg = is_filled ? THEME_TEXT_ON_ACCENT : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {.padding = {8, 8, 5, 5}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_selected ? THEME_ROW_ACTIVE_TEXT : fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void ac_link(AdminAction action, uint32_t param, const char *label, bool is_selected) {
    ac_control(action, param, str_from_cstr(label), false, is_selected);
}

static void ac_button(AdminAction action, uint32_t param, const char *label) {
    ac_control(action, param, str_from_cstr(label), true, false);
}

static void ac_field(const AppState *state, uint32_t slot, const char *placeholder, Arena *frame) {
    InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + slot);
    input_bar_field(state, &state->modal_inputs[slot], str_from_cstr(placeholder), slot == state->modal_focus,
                    index, false, frame);
}

#define AC_ROW CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})

static StrSlice ac_bytes(Arena *frame, uint64_t bytes) {
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        return ui_frame_format(frame, "%.1f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024ull * 1024ull) {
        return ui_frame_format(frame, "%.1f MiB", (double)bytes / (1024.0 * 1024.0));
    }
    if (bytes >= 1024ull) {
        return ui_frame_format(frame, "%llu KiB", (unsigned long long)(bytes / 1024u));
    }
    return ui_frame_format(frame, "%llu B", (unsigned long long)bytes);
}

static StrSlice ac_time(Arena *frame, int64_t ms) {
    time_t secs = (time_t)(ms / 1000);
    struct tm local = {0};
#if defined(_WIN32)
    bool is_ok = localtime_s(&local, &secs) == 0;
#else
    bool is_ok = localtime_r(&secs, &local) != NULL;
#endif
    char buf[32];
    if (ms <= 0 || !is_ok || strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &local) == 0) {
        return str_from_cstr("never");
    }
    return ui_frame_format(frame, "%s", buf);
}

static const char *ac_user_name(const AppState *state, uint64_t user_id) {
    if (user_id == 0) {
        return "operator";
    }
    return dir_user_label(dir_find_user(&state->dir, user_id));
}

static bool ac_contains(const char *haystack, StrSlice needle) {
    if (needle.len == 0) {
        return true;
    }
    size_t len = strlen(haystack);
    for (size_t i = 0; i + needle.len <= len; i++) {
        if (memcmp(haystack + i, needle.ptr, needle.len) == 0) {
            return true;
        }
    }
    return false;
}

static void ac_row_begin_end(AdminAction action, uint32_t param, bool is_selected, StrSlice title, StrSlice detail) {
    Clay_ElementId id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(action, param));
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = is_selected ? THEME_ROW_ACTIVE : (is_hover ? THEME_ROW_HOVER : (Clay_Color){0});
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .padding = {6, 6, 4, 4}, .childGap = 1},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(4),
    }) {
        ac_text(title, FONT_ID_SMALL_BOLD, is_selected ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT);
        if (detail.len > 0) {
            ac_small(detail, is_selected ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM);
        }
    }
}

static void ac_result(const AppState *state) {
    const AppAdmin *admin = state->admin;
    if (admin->result[0] != '\0') {
        ac_small(str_from_cstr(admin->result), admin->is_result_error ? THEME_STATUS_ERROR : THEME_STATUS_OK);
    } else if (admin->is_busy) {
        ac_small(str_from_cstr("Working..."), THEME_TEXT_DIM);
    }
}

static const char *ac_role_name(ProtoRole role) {
    switch (role) {
    case PROTO_ROLE_MEMBER:       return "Member";
    case PROTO_ROLE_ADMIN:        return "Admin";
    case PROTO_ROLE_OWNER:        return "Owner";
    case PROTO_ROLE_MULTI_GUEST:  return "Multi-channel guest";
    case PROTO_ROLE_SINGLE_GUEST: return "Single-channel guest";
    }
    return "Unknown";
}

static StrSlice ac_user_detail(const AdminUserRow *row, Arena *frame) {
    const char *state_text = "";
    if ((row->flags & PROTO_ADMIN_USER_BANNED) != 0) {
        state_text = "  -  DEACTIVATED";
    } else if ((row->flags & PROTO_ADMIN_USER_DEACTIVATED) != 0) {
        state_text = "  -  deleted";
    }
    StrSlice used = ac_bytes(frame, row->stored_bytes);
    StrSlice quota = ac_bytes(frame, row->quota_bytes);
    return ui_frame_format(frame, "%s%s%s%s  -  %u session%s  -  %.*s of %.*s%s", ac_role_name(row->role),
                           ((row->flags & PROTO_ADMIN_USER_SSO) != 0) ? "  -  SSO" : "",
                           ((row->flags & PROTO_ADMIN_USER_TOTP) != 0) ? "  -  2FA" : "",
                           ((row->flags & PROTO_ADMIN_USER_REMOTE) != 0) ? "  -  federated" : "",
                           row->session_count, (row->session_count == 1u) ? "" : "s", (int)used.len, used.ptr,
                           (int)quota.len, quota.ptr, state_text);
}

static const AdminUserRow *ac_selected_user(const AppAdmin *admin) {
    for (uint32_t i = 0; i < admin->user_count; i++) {
        if (admin->users[i].user_id == admin->selected_user_id) {
            return &admin->users[i];
        }
    }
    return NULL;
}

static void ac_user_actions(const AppState *state, const AdminUserRow *row, Arena *frame) {
    bool is_owner = app_self_role(state) == PROTO_ROLE_OWNER;
    ac_heading("Selected account");
    AC_ROW {
        ac_small(str_from_cstr("Role:"), THEME_TEXT_DIM);
        ac_link(ADM_ACT_USER_ROLE, PROTO_ROLE_MEMBER, "Member", row->role == PROTO_ROLE_MEMBER);
        ac_link(ADM_ACT_USER_ROLE, PROTO_ROLE_ADMIN, "Admin", row->role == PROTO_ROLE_ADMIN);
        if (is_owner) {
            ac_link(ADM_ACT_USER_ROLE, PROTO_ROLE_OWNER, "Owner", row->role == PROTO_ROLE_OWNER);
        }
    }
    AC_ROW {
        if ((row->flags & PROTO_ADMIN_USER_BANNED) != 0) {
            ac_button(ADM_ACT_USER_REACTIVATE, 0, "Reactivate");
        } else {
            ac_button(ADM_ACT_USER_DEACTIVATE, 0, "Deactivate");
        }
        ac_link(ADM_ACT_USER_RESET_CODE, 0, "Password reset code", false);
        ac_link(ADM_ACT_USER_REVOKE, 0, "Sign out everywhere", false);
        ac_link(ADM_ACT_USER_EXPORT, 0, "Export their data", false);
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 1, "Quota in MiB (empty: default)", frame);
        }
        ac_button(ADM_ACT_USER_QUOTA, 0, "Set quota");
    }
}

static void ac_users(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    ac_field(state, 0, "Search by name (Enter)", frame);
    for (uint32_t i = 0; i < admin->user_count; i++) {
        const AdminUserRow *row = &admin->users[i];
        ac_row_begin_end(ADM_ACT_USER_SELECT, i, row->user_id == admin->selected_user_id,
                         ui_frame_format(frame, "@%s", row->name), ac_user_detail(row, frame));
    }
    if (admin->has_more_users) {
        ac_link(ADM_ACT_MORE, 0, "Show more", false);
    } else if (admin->user_count == 0 && !admin->is_busy) {
        ac_small(str_from_cstr("No accounts match."), THEME_TEXT_DIM);
    }
    const AdminUserRow *selected = ac_selected_user(admin);
    if (selected != NULL) {
        ac_user_actions(state, selected, frame);
    }
}

static const DirChannel *ac_known_channel(const AppState *state, uint64_t id) {
    return dir_find_channel(&state->dir, id);
}

static void ac_channel_actions(const AppState *state, const AppDirEntry *entry, Arena *frame) {
    const DirChannel *known = ac_known_channel(state, entry->id);
    ProtoPostingPolicy policy = (known != NULL) ? known->posting_policy : PROTO_POST_EVERYONE;
    ac_text(ui_frame_format(frame, "#%s", entry->name), FONT_ID_SMALL_BOLD, THEME_TEXT);
    AC_ROW {
        ac_small(str_from_cstr("Who may post:"), THEME_TEXT_DIM);
        ac_link(ADM_ACT_CHANNEL_POSTING, PROTO_POST_EVERYONE, "Everyone", policy == PROTO_POST_EVERYONE);
        ac_link(ADM_ACT_CHANNEL_POSTING, PROTO_POST_MANAGERS, "Managers only", policy == PROTO_POST_MANAGERS);
        ac_link(ADM_ACT_CHANNEL_POSTING, PROTO_POST_MANAGERS_THREADS_OPEN, "Managers, open threads",
                policy == PROTO_POST_MANAGERS_THREADS_OPEN);
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 1, "Manager's user name", frame);
        }
        ac_link(ADM_ACT_CHANNEL_MANAGER, 1, "Add manager", false);
        ac_link(ADM_ACT_CHANNEL_MANAGER, 0, "Remove manager", false);
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
            ac_field(state, 2, "Keep messages (days; empty: workspace)", frame);
        }
        ac_button(ADM_ACT_CHANNEL_RETENTION, 0, "Set retention");
    }
    AC_ROW {
        ac_button(ADM_ACT_CHANNEL_ARCHIVE, entry->is_archived ? 0u : 1u, entry->is_archived ? "Unarchive" : "Archive");
        ac_link(ADM_ACT_CHANNEL_DELETE, 0, "Delete channel", false);
    }
}

static void ac_channels(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    if (state->chan == NULL) {
        return;
    }
    ac_field(state, 0, "Filter channels", frame);
    StrSlice filter = input_edit_trimmed(&state->modal_inputs[0]);
    const AppDirEntry *selected = NULL;
    for (uint32_t i = 0; i < state->chan->directory_count; i++) {
        const AppDirEntry *entry = &state->chan->directory[i];
        if (entry->id == admin->selected_channel_id) {
            selected = entry;
        }
        if (!ac_contains(entry->name, filter)) {
            continue;
        }
        ac_row_begin_end(ADM_ACT_CHANNEL_SELECT, i, entry->id == admin->selected_channel_id,
                         ui_frame_format(frame, "#%s%s", entry->name, entry->is_archived ? "  (archived)" : ""),
                         ui_frame_format(frame, "%u member%s", entry->member_count,
                                         (entry->member_count == 1u) ? "" : "s"));
    }
    if (state->chan->is_directory_loading) {
        ac_small(str_from_cstr("Loading channels..."), THEME_TEXT_DIM);
    }
    if (selected != NULL) {
        ac_channel_actions(state, selected, frame);
    }
}

static const char *ac_registration_name(ProtoRegistration mode) {
    switch (mode) {
    case PROTO_REGISTRATION_OPEN:        return "Open: anyone who can reach the server may create an account.";
    case PROTO_REGISTRATION_INVITE_ONLY: return "Invite only: new accounts need an invite link.";
    case PROTO_REGISTRATION_CLOSED:      return "Closed: only the operator creates accounts.";
    }
    return "Unknown.";
}

static void ac_invites(const AppState *state) {
    ac_heading("Sign-up");
    ac_small(str_from_cstr(ac_registration_name(state->workspace.registration)), THEME_TEXT);
    if (state->workspace.has_sso) {
        ac_small(str_from_cstr("Single sign-on is on: people from the allowed email domains sign in through "
                               "your identity provider."),
                 THEME_TEXT_DIM);
    }
    ac_small(str_from_cstr("The sign-up mode, allowed email domains and SMTP email invites are set in the "
                           "server's configuration file (see Enterprise self-hosting)."),
             THEME_TEXT_DIM);
    ac_heading("Invite links");
    ac_button(ADM_ACT_INVITE_CREATE, 0, "Create an invite link (copied)");
}

static void ac_emotes(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    AC_ROW {
        ac_small(str_from_cstr("Who may add emotes:"), THEME_TEXT_DIM);
        ac_link(ADM_ACT_EMOJI_POLICY, PROTO_EMOJI_POLICY_EVERYONE, "Everyone",
                state->workspace.emoji_policy == PROTO_EMOJI_POLICY_EVERYONE);
        ac_link(ADM_ACT_EMOJI_POLICY, PROTO_EMOJI_POLICY_ADMINS, "Admins only",
                state->workspace.emoji_policy == PROTO_EMOJI_POLICY_ADMINS);
    }
    for (size_t i = 0; i < state->emotes.count; i++) {
        const Emote *e = emote_table_at_const(&state->emotes, i);
        ac_row_begin_end(ADM_ACT_EMOTE_SELECT, (uint32_t)i, e->id == admin->selected_emote_id,
                         ui_frame_format(frame, ":%s:", e->name),
                         ui_frame_format(frame, "added by %s", ac_user_name(state, e->creator_id)));
    }
    if (state->emotes.count == 0) {
        ac_small(str_from_cstr("No custom emotes yet."), THEME_TEXT_DIM);
    }
    if (admin->selected_emote_id != 0) {
        AC_ROW {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(200)}}}) {
                ac_field(state, 0, "New name", frame);
            }
            ac_button(ADM_ACT_EMOTE_RENAME, 0, "Rename");
            ac_link(ADM_ACT_EMOTE_DELETE, 0, "Delete emote", false);
        }
    }
}

static void ac_storage_stats(const AppState *state, Arena *frame) {
    const AdminStats *s = &state->admin->stats;
    StrSlice db = ac_bytes(frame, s->db_bytes);
    StrSlice seg = ac_bytes(frame, s->segment_bytes);
    StrSlice blob = ac_bytes(frame, s->blob_bytes);
    StrSlice quota = ac_bytes(frame, s->default_quota_bytes);
    StrSlice gc = ac_bytes(frame, s->last_gc_bytes);
    StrSlice gc_at = ac_time(frame, s->last_gc_at_ms);
    ac_small(ui_frame_format(frame, "%u accounts, %u channels, %u open reports", s->user_count, s->channel_count,
                             s->open_reports),
             THEME_TEXT);
    ac_small(ui_frame_format(frame, "Database %.*s  -  messages %.*s (%llu records)  -  files %.*s (%u)", (int)db.len,
                             db.ptr, (int)seg.len, seg.ptr, (unsigned long long)s->segment_records, (int)blob.len,
                             blob.ptr, s->blob_files),
             THEME_TEXT);
    ac_small(ui_frame_format(frame, "Default quota %.*s per account", (int)quota.len, quota.ptr), THEME_TEXT);
    ac_small((s->retention_days == 0)
                 ? ui_frame_format(frame, "Messages are kept forever (%u channel rules).", s->retention_rules)
                 : ui_frame_format(frame, "Messages are kept %u days (%u channel rules).", s->retention_days,
                                   s->retention_rules),
             THEME_TEXT);
    ac_small(ui_frame_format(frame, "Last cleanup %.*s: %.*s reclaimed", (int)gc_at.len, gc_at.ptr, (int)gc.len,
                             gc.ptr),
             THEME_TEXT_DIM);
}

static void ac_storage(const AppState *state, Arena *frame) {
    if (state->admin->has_stats) {
        ac_storage_stats(state, frame);
    }
    if ((state->workspace.compliance_flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0) {
        ac_small(str_from_cstr("Legal hold is on: nothing expires until it is lifted."), THEME_STATUS_WAIT);
    }
    ac_heading("Retention");
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(220)}}}) {
            ac_field(state, 0, "Keep messages (days; 0 = forever)", frame);
        }
        ac_button(ADM_ACT_RETENTION_SAVE, 0, "Save");
        ac_link(ADM_ACT_RUN_GC, 0, "Run cleanup now", false);
    }
    ac_heading("Quotas");
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(220)}}}) {
            ac_field(state, 1, "Default quota (MiB)", frame);
        }
        ac_button(ADM_ACT_DEFAULT_QUOTA, 0, "Save");
    }
    if (app_self_role(state) == PROTO_ROLE_OWNER) {
        ac_heading("Export");
        ac_small(str_from_cstr("A Slack-compatible JSON archive (ZIP) written to the server's export folder. "
                               "Encrypted messages stay encrypted."),
                 THEME_TEXT_DIM);
        ac_button(ADM_ACT_EXPORT_WORKSPACE, 0, "Export workspace");
    }
}

static const char *ac_reason_name(ProtoReportReason reason) {
    switch (reason) {
    case PROTO_REPORT_SPAM:       return "Spam";
    case PROTO_REPORT_HARASSMENT: return "Harassment";
    case PROTO_REPORT_ILLEGAL:    return "Illegal content";
    case PROTO_REPORT_OTHER:      return "Other";
    }
    return "Other";
}

static void ac_report_row(const AppState *state, uint32_t index, Arena *frame) {
    const AdminReportRow *r = &state->admin->reports[index];
    StrSlice when = ac_time(frame, r->created_at_ms);
    const DirChannel *channel = ac_known_channel(state, r->channel_id);
    StrSlice title = ui_frame_format(frame, "%s%s  -  @%s reported @%s in %s%s", ac_reason_name(r->reason),
                                     (r->status == PROTO_REPORT_RESOLVED) ? " (resolved)" : "",
                                     ac_user_name(state, r->reporter_id), ac_user_name(state, r->author_id),
                                     (channel != NULL && channel->name[0] != '\0') ? "#" : "",
                                     (channel != NULL && channel->name[0] != '\0') ? channel->name : "a conversation");
    StrSlice copy = r->has_copy ? str_from_cstr(r->copy) : str_from_cstr("(no readable copy for you)");
    StrSlice detail = ui_frame_format(frame, "%.*s  -  \"%.*s\"%s%s", (int)when.len, when.ptr, (int)copy.len,
                                      copy.ptr, (r->note[0] != '\0') ? "  -  note: " : "", r->note);
    ac_row_begin_end(ADM_ACT_REPORT_SELECT, index, r->report_id == state->admin->selected_report_id, title, detail);
}

static void ac_moderation(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    AC_ROW {
        ac_link(ADM_ACT_REPORT_SHOW_RESOLVED, 0, admin->should_show_resolved ? "Hide resolved" : "Show resolved",
                admin->should_show_resolved);
        ac_link(ADM_ACT_REFRESH, 0, "Refresh", false);
    }
    for (uint32_t i = 0; i < admin->report_count; i++) {
        ac_report_row(state, i, frame);
    }
    if (admin->report_count == 0 && !admin->is_busy) {
        ac_small(str_from_cstr("The queue is empty."), THEME_TEXT_DIM);
    }
    if (admin->selected_report_id == 0) {
        return;
    }
    ac_field(state, 0, "Note to the author (for a warning)", frame);
    AC_ROW {
        ac_link(ADM_ACT_REPORT_RESOLVE, PROTO_REPORT_DISMISS, "Dismiss", false);
        ac_button(ADM_ACT_REPORT_RESOLVE, PROTO_REPORT_DELETE_MESSAGE, "Delete message");
        ac_link(ADM_ACT_REPORT_RESOLVE, PROTO_REPORT_WARN, "Warn author", false);
        ac_link(ADM_ACT_REPORT_RESOLVE, PROTO_REPORT_KICK, "Remove from channel", false);
        ac_link(ADM_ACT_REPORT_RESOLVE, PROTO_REPORT_BAN, "Deactivate author", false);
    }
}

#define AC_AUDIT_AUTHZ_DENIED 24u

static const char *const AC_AUDIT_NAMES[] = {
    "owner bootstrap",    "role changed",        "user deactivated",  "user reactivated",
    "reset code issued",  "sessions revoked",    "posting policy",    "channel manager",
    "channel archived",   "channel deleted",     "emote deleted",     "emote renamed",
    "emoji policy",       "retention set",       "retention run",     "report filed",
    "report resolved",    "message removed",     "user warned",       "user kicked",
    "export",             "quota set",           "barrier set",       "authorization denied",
    "SSO sign-in",        "SSO provisioned",     "SCIM change",
};

static const char *ac_audit_name(uint16_t action) {
    size_t count = sizeof(AC_AUDIT_NAMES) / sizeof(AC_AUDIT_NAMES[0]);
    return (action >= 1u && action <= count) ? AC_AUDIT_NAMES[action - 1u] : "event";
}

static void ac_audit(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    ac_small(str_from_cstr("Every admin action and refusal, hash-chained so edits are detected. The operator "
                           "exports it as JSON Lines for a SIEM (clack_server --audit-jsonl)."),
             THEME_TEXT_DIM);
    for (uint32_t i = 0; i < admin->audit_count; i++) {
        const AdminAuditRow *row = &admin->audit[i];
        StrSlice when = ac_time(frame, row->at_ms);
        bool is_denied = row->action == AC_AUDIT_AUTHZ_DENIED;
        ac_text(ui_frame_format(frame, "#%llu  %.*s  %s: %s%s%s", (unsigned long long)row->entry_id, (int)when.len,
                                when.ptr, ac_user_name(state, row->actor_id), ac_audit_name(row->action),
                                (row->detail[0] != '\0') ? "  -  " : "", row->detail),
                FONT_ID_SMALL, is_denied ? THEME_STATUS_ERROR : THEME_TEXT);
    }
    if (admin->has_more_audit) {
        ac_link(ADM_ACT_AUDIT_OLDER, 0, "Older entries", false);
    }
}

static const char *ac_group_name(const AppState *state, uint64_t group_id) {
    for (size_t i = 0; i < state->notify.group_count; i++) {
        if (state->notify.groups[i].id == group_id) {
            return state->notify.groups[i].name;
        }
    }
    return "(unknown group)";
}

static void ac_compliance_mode(const AppState *state) {
    uint8_t flags = state->workspace.compliance_flags;
    if (flags == 0 && state->workspace.is_policy_verified) {
        ac_small(str_from_cstr("Zero-knowledge: nobody but the members of a conversation can read it."),
                 THEME_STATUS_OK);
    }
    if ((flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0) {
        ac_small(str_from_cstr("Legal hold / eDiscovery is on: messages are kept, and exports include removed ones."),
                 THEME_STATUS_WAIT);
    }
    if ((flags & PROTO_COMPLIANCE_EKM) != 0) {
        ac_small(str_from_cstr("Enterprise Key Management is on: the organization holds an escrow key."),
                 THEME_STATUS_WAIT);
    }
    if (!state->workspace.is_policy_verified) {
        ac_small(str_from_cstr("The server's policy announcement did not verify: treat content as recoverable."),
                 THEME_STATUS_ERROR);
    }
    ac_small(str_from_cstr("The compliance mode is set in the server's configuration and signed with its identity "
                           "key; every member sees the shield badge while it is on."),
             THEME_TEXT_DIM);
}

static void ac_compliance(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    ac_heading("Compliance mode");
    ac_compliance_mode(state);
    ac_heading("Information barriers");
    ac_small(str_from_cstr("People in two barred user groups cannot message each other or share channels they "
                           "join afterwards."),
             THEME_TEXT_DIM);
    for (uint32_t i = 0; i < admin->barrier_count; i++) {
        ac_small(ui_frame_format(frame, "@%s  |  @%s", ac_group_name(state, admin->barriers[i][0]),
                                 ac_group_name(state, admin->barriers[i][1])),
                 THEME_TEXT);
    }
    bool is_owner = app_self_role(state) == PROTO_ROLE_OWNER;
    if (!is_owner) {
        ac_small(str_from_cstr("Only owners change barriers."), THEME_TEXT_DIM);
        return;
    }
    AC_ROW {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(160)}}}) {
            ac_field(state, 0, "First group", frame);
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(160)}}}) {
            ac_field(state, 1, "Second group", frame);
        }
        ac_button(ADM_ACT_BARRIER_SET, 1, "Set barrier");
        ac_link(ADM_ACT_BARRIER_SET, 0, "Clear", false);
    }
}

static StrSlice ac_duration(Arena *frame, uint64_t secs) {
    uint64_t days = secs / 86400u;
    uint64_t hours = (secs % 86400u) / 3600u;
    uint64_t mins = (secs % 3600u) / 60u;
    uint64_t rem = secs % 60u;
    if (days > 0) {
        return ui_frame_format(frame, "%llud %lluh %llum", (unsigned long long)days, (unsigned long long)hours,
                               (unsigned long long)mins);
    }
    if (hours > 0) {
        return ui_frame_format(frame, "%lluh %llum %llus", (unsigned long long)hours, (unsigned long long)mins,
                               (unsigned long long)rem);
    }
    if (mins > 0) {
        return ui_frame_format(frame, "%llum %llus", (unsigned long long)mins, (unsigned long long)rem);
    }
    return ui_frame_format(frame, "%llus", (unsigned long long)rem);
}

static StrSlice ac_unix_time(Arena *frame, uint64_t secs) {
    if (secs == 0 || secs > (uint64_t)(INT64_MAX / 1000)) {
        return str_from_cstr("never");
    }
    return ac_time(frame, (int64_t)secs * 1000);
}

static void ac_health_tls(const AdminStats *s, Arena *frame) {
    ac_heading("TLS certificate");
    bool is_tls = (s->health_flags & PROTO_HEALTH_TLS_ON) != 0;
    if (!is_tls) {
        ac_small(str_from_cstr("TLS disabled (plaintext or terminated by reverse proxy)."), THEME_STATUS_WAIT);
        return;
    }
    if (s->tls_cert_expiry_unix == 0) {
        ac_small(str_from_cstr("TLS 1.3 enabled."), THEME_STATUS_OK);
        return;
    }
    StrSlice exp_date = ac_unix_time(frame, s->tls_cert_expiry_unix);
    int64_t now = (int64_t)time(NULL);
    int64_t rem = (int64_t)s->tls_cert_expiry_unix - now;
    if (rem <= 0) {
        ac_small(ui_frame_format(frame, "TLS 1.3 enabled  -  CERTIFICATE EXPIRED (%.*s)", (int)exp_date.len,
                                 exp_date.ptr),
                 THEME_STATUS_ERROR);
    } else if (rem < 14 * 86400) {
        ac_small(ui_frame_format(frame, "TLS 1.3 enabled  -  expires in %lld day%s (%.*s)", (long long)(rem / 86400),
                                 ((rem / 86400) == 1) ? "" : "s", (int)exp_date.len, exp_date.ptr),
                 THEME_STATUS_WAIT);
    } else {
        ac_small(ui_frame_format(frame, "TLS 1.3 enabled  -  expires in %lld days (%.*s)", (long long)(rem / 86400),
                                 (int)exp_date.len, exp_date.ptr),
                 THEME_STATUS_OK);
    }
}

static void ac_health_federation(const AdminStats *s, Arena *frame) {
    ac_heading("Federation");
    if (s->fed_peer_count == 0) {
        ac_small(str_from_cstr("No federation peers configured."), THEME_TEXT_DIM);
        return;
    }
    for (uint8_t i = 0; i < s->fed_peer_count; i++) {
        const AdminFedPeer *peer = &s->fed_peers[i];
        ac_small(ui_frame_format(frame, "%s  -  %s", peer->label, peer->is_up ? "connected" : "disconnected"),
                 peer->is_up ? THEME_STATUS_OK : THEME_STATUS_ERROR);
    }
}

static void ac_health(const AppState *state, Arena *frame) {
    const AppAdmin *admin = state->admin;
    AC_ROW {
        ac_heading("Hub status");
        ac_link(ADM_ACT_REFRESH, 0, "Refresh", false);
    }
    if (!admin->has_stats) {
        ac_small(str_from_cstr(admin->is_busy ? "Loading server health..." : "No health data loaded."),
                 THEME_TEXT_DIM);
        return;
    }
    const AdminStats *s = &admin->stats;
    if (!s->has_health) {
        ac_storage_stats(state, frame);
        ac_small(str_from_cstr("This server did not report extended health metrics."), THEME_TEXT_DIM);
        return;
    }
    bool db_ok = (s->health_flags & PROTO_HEALTH_DB_OK) != 0;
    bool seg_ok = (s->health_flags & PROTO_HEALTH_SEGLOG_OK) != 0;
    bool is_ok = db_ok && seg_ok;
    const char *ver = state->workspace.server_version;
    ac_small(ui_frame_format(frame, "%s%s%s  -  database: %s  -  segment log: %s", is_ok ? "Healthy" : "Degraded",
                             (ver[0] != '\0') ? "  -  v" : "", ver, db_ok ? "ok" : "error", seg_ok ? "ok" : "error"),
             is_ok ? THEME_STATUS_OK : THEME_STATUS_ERROR);
    StrSlice up = ac_duration(frame, s->uptime_seconds);
    StrSlice rss = ac_bytes(frame, s->resident_memory_bytes);
    ac_small(ui_frame_format(frame, "Uptime %.*s  -  resident memory %.*s", (int)up.len, up.ptr, (int)rss.len, rss.ptr),
             THEME_TEXT);
    ac_heading("Users & activity");
    ac_small(ui_frame_format(frame, "%u online of %u accounts  -  %u active connection%s  -  %u active huddle%s",
                             s->users_online, s->user_count, s->connections_active,
                             (s->connections_active == 1u) ? "" : "s", s->huddles_active,
                             (s->huddles_active == 1u) ? "" : "s"),
             THEME_TEXT);
    ac_small(ui_frame_format(frame, "%u channels  -  %llu stored messages  -  %u open reports", s->channel_count,
                             (unsigned long long)s->segment_records, s->open_reports),
             THEME_TEXT_DIM);
    ac_heading("Storage & backups");
    StrSlice db = ac_bytes(frame, s->db_bytes);
    StrSlice wal = ac_bytes(frame, s->sqlite_wal_bytes);
    StrSlice seg = ac_bytes(frame, s->segment_bytes);
    StrSlice blob = ac_bytes(frame, s->blob_bytes);
    StrSlice backup_at = ac_unix_time(frame, s->last_backup_unix);
    ac_small(ui_frame_format(frame, "Database %.*s (WAL %.*s)  -  segments %.*s  -  blobs %.*s (%u files)",
                             (int)db.len, db.ptr, (int)wal.len, wal.ptr, (int)seg.len, seg.ptr, (int)blob.len, blob.ptr,
                             s->blob_files),
             THEME_TEXT);
    ac_small(ui_frame_format(frame, "Last verified backup: %.*s", (int)backup_at.len, backup_at.ptr), THEME_TEXT_DIM);
    ac_health_tls(s, frame);
    ac_health_federation(s, frame);
}

typedef struct {
    UiIconKind icon;
    const char *label;
} AcTab;

static const AcTab AC_TABS[ADMIN_TAB_COUNT] = {
    [ADMIN_TAB_USERS] = {UI_ICON_PEOPLE, "Users"},
    [ADMIN_TAB_CHANNELS] = {UI_ICON_SECTIONS, "Channels"},
    [ADMIN_TAB_INVITES] = {UI_ICON_PLANE, "Invites & sign-up"},
    [ADMIN_TAB_EMOTES] = {UI_ICON_SMILE, "Emotes"},
    [ADMIN_TAB_STORAGE] = {UI_ICON_DOC, "Storage & quotas"},
    [ADMIN_TAB_MODERATION] = {UI_ICON_BELL, "Moderation"},
    [ADMIN_TAB_AUDIT] = {UI_ICON_UNREADS, "Audit log"},
    [ADMIN_TAB_COMPLIANCE] = {UI_ICON_SHIELD, "Compliance"},
    [ADMIN_TAB_HEALTH] = {UI_ICON_INFO, "Server health"},
};

static void ac_tab_row(const AppState *state, AdminTab tab, Arena *frame) {
    Clay_ElementId id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(ADM_ACT_TAB, tab));
    bool is_selected = state->admin->tab == tab;
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = is_selected ? THEME_ROW_ACTIVE : (is_hover ? THEME_ROW_HOVER : (Clay_Color){0});
    Clay_Color fg = is_selected ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {8, 8, 6, 6}, .childGap = 8,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(AC_TABS[tab].icon, 14.0f, fg, frame);
        CLAY_TEXT(clay_str(str_from_cstr(AC_TABS[tab].label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void ac_page(const AppState *state, Arena *frame) {
    switch (state->admin->tab) {
    case ADMIN_TAB_USERS:      ac_users(state, frame); break;
    case ADMIN_TAB_CHANNELS:   ac_channels(state, frame); break;
    case ADMIN_TAB_INVITES:    ac_invites(state); break;
    case ADMIN_TAB_EMOTES:     ac_emotes(state, frame); break;
    case ADMIN_TAB_STORAGE:    ac_storage(state, frame); break;
    case ADMIN_TAB_MODERATION: ac_moderation(state, frame); break;
    case ADMIN_TAB_AUDIT:      ac_audit(state, frame); break;
    case ADMIN_TAB_COMPLIANCE: ac_compliance(state, frame); break;
    case ADMIN_TAB_HEALTH:     ac_health(state, frame); break;
    case ADMIN_TAB_COUNT:      break;
    }
    ac_result(state);
}

void admin_modal_body(const AppState *state, Arena *frame) {
    if (state->admin == NULL) {
        return;
    }
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = THEME_PAD_M}}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_FIXED(170)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2}}) {
            for (uint32_t tab = 0; tab < (uint32_t)ADMIN_TAB_COUNT; tab++) {
                ac_tab_row(state, (AdminTab)tab, frame);
            }
        }
        CLAY({.id = CLAY_ID("AdminConsoleScroll"),
              .layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(0, 520)},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 6},
              .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()}}) {
            ac_page(state, frame);
        }
    }
}

const char *admin_modal_title(const AppState *state) {
    if (state->modal == MODAL_REPORT) {
        return "Report message";
    }
    return "Admin Console";
}

void report_modal_body(const AppState *state, Arena *frame) {
    if (state->admin == NULL) {
        return;
    }
    ac_small(str_from_cstr("The workspace admins get a copy of this message, encrypted so only they can read it. "
                           "The author is not told who reported it."),
             THEME_TEXT_DIM);
    AC_ROW {
        for (uint32_t r = PROTO_REPORT_SPAM; r <= PROTO_REPORT_OTHER; r++) {
            ac_link(ADM_ACT_REPORT_REASON, r, ac_reason_name((ProtoReportReason)r), (uint32_t)state->admin->report_reason == r);
        }
    }
    ac_field(state, 0, "Anything the admins should know (optional)", frame);
}

static StrSlice ac_badge_text(const AppState *state) {
    uint8_t flags = state->workspace.compliance_flags;
    if ((flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0 && (flags & PROTO_COMPLIANCE_EKM) != 0) {
        return str_from_cstr("Legal hold + EKM");
    }
    if ((flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0) {
        return str_from_cstr("Legal hold");
    }
    if ((flags & PROTO_COMPLIANCE_EKM) != 0) {
        return str_from_cstr("Org key escrow");
    }
    return str_from_cstr("Unverified policy");
}

void admin_compliance_badge(const AppState *state, Arena *frame) {
    if (!app_compliance_badge_shown(state)) {
        return;
    }
    CLAY({
        .id = CLAY_ID("ComplianceBadge"),
        .layout = {.padding = {6, 8, 3, 3}, .childGap = 4, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = THEME_STATUS_WAIT,
        .cornerRadius = CLAY_CORNER_RADIUS(4),
    }) {
        icon_view(UI_ICON_SHIELD, 12.0f, THEME_TEXT_ON_ACCENT, frame);
        CLAY_TEXT(clay_str(ac_badge_text(state)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_ON_ACCENT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}
