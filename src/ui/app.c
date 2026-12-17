#include "ui/app.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/endian.h"
#include "core/log.h"
#include "core/unicode.h"
#include "crypto/crypto.h"
#include "db/db.h"
#include "db/store.h"
#include "ui/app_internal.h"
#include "ui/view.h"

// Heights within this many points count as unchanged (sub-pixel jitter).
#define APP_HEIGHT_EPSILON 0.5f

// ===========================================================================
// Small helpers
// ===========================================================================

void app_notice(AppState *state, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(state->notice, sizeof(state->notice), fmt, args);
    va_end(args);
    if (n < 0) {
        state->notice[0] = '\0';
    }
    state->needs_redraw = true;
}

const DirChannel *app_active_channel(const AppState *state) {
    if (state->active_channel_id == 0) {
        return NULL;
    }
    return dir_find_channel(&state->dir, state->active_channel_id);
}

const char *app_status_label(const AppState *state) {
    switch (state->conn_status) {
    case CONN_STATUS_CONNECTING:     return "Connecting...";
    case CONN_STATUS_AUTHENTICATING: return "Signing in...";
    case CONN_STATUS_ONLINE:         return "Online";
    case CONN_STATUS_REFUSED:        return "Sign-in refused";
    case CONN_STATUS_SIGNED_OUT:     return "Signed out";
    }
    return "";
}

void app_send_command(AppState *state, NetCommand *cmd) {
    ErrCode err = transport_send(state->transport, cmd);
    if (err != ERR_OK) {
        net_command_release(cmd);
        LOG_WARN("network command dropped: %s", err_str(err));
    }
}

StrSlice app_display_text(StrSlice text, char *buf, size_t cap) {
    if (!unicode_needs_sanitize(text)) {
        return text;
    }
    // Never longer than the input, so a PROTO_MAX_TEXT_BYTES buffer fits.
    return str_make(buf, unicode_sanitize(text, buf, cap));
}

static void app_request_sync(AppState *state, DirChannel *channel, uint64_t after_id) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SYNC;
    cmd.data.sync.channel_id = channel->id;
    cmd.data.sync.after_id = after_id;
    cmd.data.sync.after_reaction_seq = channel->last_reaction_seq;
    channel->sync = CHANNEL_SYNC_IN_FLIGHT;
    app_send_command(state, &cmd);
}

static StrSlice app_user_name(const AppState *state, uint64_t user_id) {
    const DirUser *user = dir_find_user(&state->dir, user_id);
    return (user != NULL) ? str_from_cstr(user->name) : str_from_cstr("unknown");
}

static void app_log_store_error(ErrCode err) {
    if (err != ERR_OK) {
        LOG_ERROR("could not queue a local write: %s", err_str(err));
    }
}

// Marks everything in the active channel as read, in memory and on disk.
void app_mark_read(AppState *state, DirChannel *channel) {
    if (state->prod.is_holding_unread && channel->id == state->active_channel_id) {
        return;  // "Mark unread from here" keeps it unread while it stays open.
    }
    channel->unread_count = 0;
    if (channel->last_message_id > channel->last_read_id) {
        channel->last_read_id = channel->last_message_id;
        app_log_store_error(store_set_last_read(state->store, channel->id, channel->last_read_id));
        app_prod_queue_cursor(state, channel->id);
    }
}

static void app_request_page(AppState *state, DbPageKind kind, uint64_t anchor_id) {
    state->page_request_id++;
    ErrCode err = store_request_page(state->store, state->page_request_id, state->active_channel_id,
                                     kind, anchor_id, APP_PAGE_SIZE, state->self_user_id);
    state->is_page_pending = (err == ERR_OK);
    app_log_store_error(err);
}

void app_switch_channel(AppState *state, uint64_t channel_id) {
    DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL) {
        return;
    }
    bool was_threads_view = state->threads_view.is_active || state->notify.is_activity_open;
    state->threads_view.is_active = false;
    state->notify.is_activity_open = false;
    app_notify_on_channel_open(state, channel);  // Part 15: its mentions are read now.
    if (channel_id == state->active_channel_id && !was_threads_view) {
        return;
    }
    nav_history_push(&state->nav_history, channel_id, 0);
    app_draft_save_active(state);
    if (state->editing_message_id != 0) {
        state->editing_message_id = 0;
        state->editing_channel_id = 0;
    }
    if (state->thread.is_open && state->thread.channel_id != channel_id) {
        app_thread_close(state);
    }
    app_media_clear_staged(state, false);
    app_media_on_channel_switch(state);
    state->active_channel_id = channel_id;
    state->thread.has_focus = false;
    mw_reset(&state->window, channel_id);  // The "View / Channel arena" reset.
    selection_clear(&state->selection);
    state->feed_anchor.is_set = false;
    app_draft_restore_channel(state, channel_id);
    app_prod_on_channel_switch(state, channel);  // Divider watermark, before reading.
    app_prod_b_on_channel_switch(state);
    app_mark_read(state, channel);
    app_request_page(state, DB_PAGE_LATEST, 0);
    app_channels_on_channel_switch(state);  // Part 16: that channel's documents.
    state->should_scroll_to_bottom = true;
    state->needs_redraw = true;
}

void app_jump_to_message(AppState *state, uint64_t channel_id, uint64_t message_id) {
    DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL || message_id == 0) {
        return;
    }
    app_switch_channel(state, channel_id);  // Its LATEST request is superseded below.
    mw_reset(&state->window, channel_id);
    selection_clear(&state->selection);
    state->feed_anchor.is_set = false;
    // The page that ends with the message; newer ones load as the feed scrolls.
    state->window.has_newer = channel->last_message_id > message_id;
    app_request_page(state, DB_PAGE_BEFORE, message_id + 1u);
    state->should_scroll_to_bottom = true;
    state->needs_redraw = true;
}

// ===========================================================================
// Network events -> state (the reducer)
// ===========================================================================

// A DM names its two users; the peer is whichever one is not us (both are
// us in notes to self). 0 when we are not one of them: never shown.
static uint64_t app_dm_peer(const AppState *state, const NetEvent *evt) {
    const uint64_t *ids = evt->data.channel.dm_user_ids;
    if (ids[0] == state->self_user_id) {
        return ids[1];
    }
    return (ids[1] == state->self_user_id) ? ids[0] : 0u;
}

// Files the channel (or DM) in the directory and the local database.
static DirChannel *app_store_channel(AppState *state, const NetEvent *evt, bool *out_is_pending) {
    DirChannel *channel = NULL;
    uint64_t id = evt->data.channel.channel_id;
    if (evt->data.channel.is_dm) {
        uint64_t peer = app_dm_peer(state, evt);
        if (peer == 0 || dir_upsert_dm(&state->dir, id, peer, &channel) != ERR_OK) {
            LOG_WARN("ignoring a direct-message channel");
            return NULL;
        }
        app_log_store_error(store_upsert_dm(state->store, id, peer));
        *out_is_pending = peer == state->pending_dm_user_id;
        return channel;
    }
    if (evt->data.channel.kind == PROTO_CHANNEL_GROUP_DM) {
        // Part 20: persist Group DMs in encrypted local SQLite so they appear
        // immediately on launch before hub sync.
        if (dir_upsert_group_dm(&state->dir, id, &channel) != ERR_OK) {
            LOG_WARN("ignoring a group direct-message channel");
            return NULL;
        }
        app_log_store_error(store_upsert_group_dm(state->store, id));
        *out_is_pending = state->pending_group_dm;
        return channel;
    }
    StrSlice name = str_from_cstr(evt->data.channel.name);
    if (dir_upsert_channel(&state->dir, id, name, &channel) != ERR_OK) {
        LOG_WARN("channel table full; ignoring a channel");
        return NULL;
    }
    channel->is_group_dm = false;  // A converted group DM is a private #channel now.
    app_log_store_error(store_upsert_channel(state->store, id, name));
    *out_is_pending = str_equals(name, str_from_cstr(state->pending_channel));
    return channel;
}

// Part 16 fields of CHANNEL: what the header, browser and documents show.
static void app_copy_channel_meta(DirChannel *channel, const NetEvent *evt) {
    channel->is_private = evt->data.channel.visibility == PROTO_VISIBILITY_PRIVATE;
    channel->is_archived = (evt->data.channel.flags & PROTO_CHANNEL_ARCHIVED) != 0;
    channel->is_shared = (evt->data.channel.flags & PROTO_CHANNEL_SHARED) != 0;
    channel->creator_id = evt->data.channel.creator_id;
    snprintf(channel->topic, sizeof(channel->topic), "%s", evt->data.channel.topic);
    const char *description = (evt->data.channel.description != NULL) ? evt->data.channel.description : "";
    snprintf(channel->description, sizeof(channel->description), "%s", description);
    channel->docs_rev = evt->data.channel.docs_rev;
    channel->member_epoch = evt->data.channel.member_epoch;
    channel->crypto_id = evt->data.channel.crypto_id;
    channel->posting_policy = evt->data.channel.posting_policy;
    uint8_t managers = evt->data.channel.manager_count;
    if (managers > PROTO_MAX_CHANNEL_MANAGERS) {
        managers = PROTO_MAX_CHANNEL_MANAGERS;
    }
    memcpy(channel->manager_ids, evt->data.channel.manager_ids, (size_t)managers * sizeof(uint64_t));
    channel->manager_count = managers;
}

static void app_on_channel(AppState *state, const NetEvent *evt) {
    bool is_pending = false;
    DirChannel *channel = app_store_channel(state, evt, &is_pending);
    if (channel == NULL) {
        return;
    }
    app_copy_channel_meta(channel, evt);
    app_channels_on_channel(state, channel->id);
    // One backfill at a time per channel: two overlapping syncs could
    // interleave pages with live messages and break id ordering.
    if (channel->sync != CHANNEL_SYNC_IN_FLIGHT) {
        app_request_sync(state, channel, channel->last_message_id);
    }
    if (state->active_channel_id == 0 || is_pending) {
        // Part 22 fix: a channel shown only because nothing was open yet
        // (#general arriving first) keeps --channel pending, so the wanted
        // one still opens when its CHANNEL arrives on a first launch.
        if (is_pending) {
            state->pending_channel[0] = '\0';
        }
        state->pending_dm_user_id = 0;
        state->pending_group_dm = false;
        app_switch_channel(state, evt->data.channel.channel_id);
    }
}

void app_open_dm(AppState *state, uint64_t user_id) {
    if (dir_find_user(&state->dir, user_id) == NULL) {
        return;
    }
    const DirChannel *existing = dir_find_dm(&state->dir, user_id);
    if (existing != NULL) {
        app_switch_channel(state, existing->id);
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Not connected: direct messages open once you are back online.");
        return;
    }
    // The hub creates it (or re-announces it); app_on_channel switches.
    NetCommand cmd = {0};
    cmd.type = NET_CMD_OPEN_DM;
    cmd.data.open_dm.user_id = user_id;
    state->pending_dm_user_id = user_id;
    app_send_command(state, &cmd);
}

// Adds a message to the loaded window if it belongs there.
static void app_show_message(AppState *state, const NetEvent *evt, bool was_at_bottom) {
    MessageWindow *window = &state->window;
    if (window->has_newer) {
        return;  // The window is scrolled into history; the DB has it.
    }
    if (!was_at_bottom && window->count >= MW_CAPACITY) {
        // Trimming the top would move what the reader is looking at; leave
        // the newest messages in the database until they scroll down.
        window->has_newer = true;
        return;
    }
    static char display[PROTO_MAX_TEXT_BYTES];  // UI thread only.
    ChatMessageInput msg = {0};
    msg.id = evt->data.message.message_id;
    msg.author_id = evt->data.message.author_id;
    msg.author = app_user_name(state, msg.author_id);
    msg.body = app_display_text(str_make(evt->data.message.text, evt->data.message.text_len), display,
                                sizeof(display));
    msg.sent_at_ms = evt->data.message.sent_at_ms;
    msg.has_attachment = evt->data.message.has_attachment;
    msg.attachment = evt->data.message.attachment;
    if (mw_insert(window, &msg, MW_TRIM_OLDEST) == MW_INSERTED && was_at_bottom) {
        state->should_scroll_to_bottom = true;
    }
}

static void app_on_message_ack(AppState *state, const NetEvent *evt) {
    if (evt->data.message_ack.channel_id == state->active_channel_id) {
        mw_reconcile_ack(&state->window, evt->data.message_ack.client_nonce,
                         evt->data.message_ack.message_id, evt->data.message_ack.sent_at_ms);
    }
    if (state->thread.is_open && evt->data.message_ack.channel_id == state->thread.channel_id) {
        mw_reconcile_ack(&state->thread.window, evt->data.message_ack.client_nonce,
                         evt->data.message_ack.message_id, evt->data.message_ack.sent_at_ms);
    }
}

static void app_on_message(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.message.channel_id);
    uint64_t id = evt->data.message.message_id;
    // Per channel the hub delivers strictly increasing ids, so anything at or
    // below the watermark is a duplicate (e.g. a resent backfill page).
    if (channel == NULL || id <= channel->last_message_id) {
        return;
    }
    channel->last_message_id = id;
    app_prod_on_message(state, channel->id, evt->data.message.author_id);
    DbMessage row = {0};
    row.id = id;
    row.channel_id = channel->id;
    row.author_id = evt->data.message.author_id;
    row.body = str_make(evt->data.message.text, evt->data.message.text_len);
    row.sent_at_ms = evt->data.message.sent_at_ms;
    row.has_attachment = evt->data.message.has_attachment;
    row.attachment = evt->data.message.attachment;
    app_log_store_error(store_insert_message(state->store, &row));

    if (channel->id == state->active_channel_id) {
        app_show_message(state, evt, ui_feed_is_at_bottom());
        app_mark_read(state, channel);
    } else if (row.author_id != state->self_user_id) {
        channel->unread_count++;
    }
    AppIncoming incoming = {
        .channel = channel,
        .message_id = id,
        .author_id = row.author_id,
        .body = row.body,
        .sent_at_ms = row.sent_at_ms,
        .has_attachment = row.has_attachment,
    };
    app_notify_on_message(state, &incoming);
}

static void app_on_sync_done(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.sync_done.channel_id);
    if (channel == NULL) {
        return;
    }
    if (evt->data.sync_done.up_to_reaction_seq > channel->last_reaction_seq) {
        channel->last_reaction_seq = evt->data.sync_done.up_to_reaction_seq;
    }
    if (evt->data.sync_done.has_more) {
        app_request_sync(state, channel, evt->data.sync_done.up_to_id);
    } else {
        channel->sync = CHANNEL_SYNC_DONE;
        app_outbox_flush(state);
    }
}

static void app_on_server_error(AppState *state, const NetEvent *evt) {
    ErrCode code = evt->data.server_error.code;
    if (app_emoji_on_server_error(state, code)) {
        return;  // Shown in the "Add emote" dialog.
    }
    if (app_auth_on_server_error(state, code) || app_profile_on_server_error(state, code) ||
        app_call_on_server_error(state, code) || app_sec_on_server_error(state, code)) {
        return;  // Sign-in refusals reopen the sign-in dialog.
    }
    switch (code) {
    case ERR_NOT_FOUND:
        state->pending_dm_user_id = 0;
        app_notice(state, "No user with that name exists on this server.");
        break;
    case ERR_ALREADY_EXISTS:
        state->pending_channel[0] = '\0';
        app_notice(state, "A channel with that name already exists.");
        break;
    case ERR_EMOTE_EXISTS:
        app_notice(state, "An emote with that name already exists.");
        break;
    case ERR_UNKNOWN_EMOJI:
        app_notice(state, "The server does not know that emoji.");
        break;
    case ERR_ARCHIVED:
        app_notice(state, "This channel is archived: it is read-only.");
        break;
    default:
        app_notice(state, "The server refused the request: %s.", err_str(code));
        break;
    }
}

static void app_on_disconnected(AppState *state, const NetEvent *evt) {
    bool will_retry = evt->data.disconnected.will_retry;
    if (state->conn_status != CONN_STATUS_REFUSED && state->conn_status != CONN_STATUS_SIGNED_OUT) {
        state->conn_status = will_retry ? CONN_STATUS_CONNECTING : CONN_STATUS_REFUSED;
    }
    app_auth_on_disconnected(state, evt);
    state->safety_code[0] = '\0';
    // A new connection starts unsynced everywhere, and presence is unknown.
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        state->dir.channels[i].sync = CHANNEL_SYNC_IDLE;
    }
    for (size_t i = 0; i < state->dir.user_count; i++) {
        state->dir.users[i].is_online = false;
        state->dir.users[i].presence = PROTO_PRESENCE_OFFLINE;
    }
    mw_fail_all_pending(&state->window);
    if (will_retry) {
        app_notice(state, "Connection lost (%s). Reconnecting...", err_str(evt->data.disconnected.reason));
    }
}

static void app_apply_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_SECURED:      app_auth_on_secured(state, evt); break;
    case NET_EVT_WELCOME:
        app_auth_on_welcome(state, evt);
        app_account_on_welcome(state, evt);  // Before publishing: may defer it.
        app_e2ee_publish_identity(state);
        app_media_on_connection_change(state, true);
        app_emoji_on_connection_change(state, true);
        app_profile_on_connection_change(state, true);
        app_call_on_connection_change(state, true);
        app_prod_on_welcome(state);
        break;
    case NET_EVT_PROFILE:      app_profile_on_net_event(state, evt); break;
    case NET_EVT_CALL_RING:
    case NET_EVT_CALL_ANSWERED:
    case NET_EVT_CALL_ENDED:
    case NET_EVT_CALL_STATE:
        app_call_on_net_event(state, evt);
        break;
    case NET_EVT_EMOTE:
    case NET_EVT_REACTION:
        app_emoji_on_net_event(state, evt);
        break;
    case NET_EVT_USER: {
        StrSlice name = str_from_cstr(evt->data.user.name);
        dir_upsert_user(&state->dir, evt->data.user.user_id, name, evt->data.user.presence);
        DirUser *user = dir_find_user(&state->dir, evt->data.user.user_id);
        if (user != NULL) {
            user->is_deactivated = evt->data.user.is_deactivated;
            user->is_guest = evt->data.user.is_guest;
            user->is_remote = evt->data.user.is_remote;
            user->global_id = evt->data.user.global_id;
            user->role = evt->data.user.role;
        }
        app_log_store_error(store_upsert_user(state->store, evt->data.user.user_id, name));
        break;
    }
    case NET_EVT_CHANNEL:      app_on_channel(state, evt); break;
    case NET_EVT_MEMBER:
        dir_add_member(&state->dir, evt->data.member.channel_id, evt->data.member.user_id);
        app_log_store_error(store_add_member(state->store, evt->data.member.channel_id,
                                             evt->data.member.user_id));
        app_channels_on_member_change(state, evt->data.member.channel_id);
        break;
    case NET_EVT_MESSAGE:
        popout_registry_sync_channel(&state->popouts, evt->data.message.channel_id,
                                     evt->data.message.message_id);
        app_on_message(state, evt);
        break;
    case NET_EVT_E2EE_MESSAGE:
        popout_registry_sync_channel(&state->popouts, evt->data.e2ee_message.channel_id,
                                     evt->data.e2ee_message.message_id);
        app_e2ee_on_message(state, evt);
        break;
    case NET_EVT_IDENTITY_KEY: app_e2ee_on_identity_key(state, evt); break;
    case NET_EVT_SENDER_KEY:   app_group_on_sender_key(state, evt); break;
    case NET_EVT_MEMBER_LEFT:  app_group_on_member_left(state, evt); break;
    case NET_EVT_MESSAGE_ACK:  app_on_message_ack(state, evt); break;
    case NET_EVT_SYNC_DONE:    app_on_sync_done(state, evt); break;
    case NET_EVT_SERVER_ERROR: app_on_server_error(state, evt); break;
    case NET_EVT_WORKSPACE_INFO:
    case NET_EVT_INVITE_LINK:
    case NET_EVT_INVITE_LIST_DONE:
        app_workspace_on_net_event(state, evt);
        break;
    case NET_EVT_PIN_UPDATE:
    case NET_EVT_TYPING:
    case NET_EVT_READ_CURSOR:
    case NET_EVT_SCHEDULED_ITEM:
    case NET_EVT_SCHEDULED_LIST_DONE:
    case NET_EVT_BOOKMARK_SYNC:
        app_prod_on_net_event(state, evt);
        break;
    case NET_EVT_USER_GROUP:
    case NET_EVT_PASSWORD_CHANGED:
    case NET_EVT_ACCOUNT_DELETED:
    case NET_EVT_TOTP:
    case NET_EVT_TOTP_CHALLENGE:
    case NET_EVT_KEY_BACKUP:
    case NET_EVT_DEVICE_LINK:
        app_account_on_net_event(state, evt);
        break;
    case NET_EVT_CHANNEL_DIRECTORY:
    case NET_EVT_CHANNEL_LIST_DONE:
    case NET_EVT_CHANNEL_REMOVED:
    case NET_EVT_DOC_OP:
    case NET_EVT_DOC_SYNC_DONE:
    case NET_EVT_SIDEBAR_SYNC:
        app_channels_on_net_event(state, evt);
        break;
    case NET_EVT_BACKFILL_DONE:
        app_search_on_backfill_done(state, evt);
        break;
    case NET_EVT_BLOB_QUOTA:
        state->search.quota_used_bytes = evt->data.blob_quota.used_bytes;
        state->search.quota_limit_bytes = evt->data.blob_quota.limit_bytes;
        state->needs_redraw = true;
        break;
    case NET_EVT_HUDDLE_PARTICIPANTS:
    case NET_EVT_HUDDLE_STATE:
    case NET_EVT_HUDDLE_KEY:
        app_huddle_on_net_event(state, evt);
        break;
    case NET_EVT_ADMIN_RESULT:
    case NET_EVT_ADMIN_USER:
    case NET_EVT_ADMIN_AUDIT:
    case NET_EVT_ADMIN_REPORT:
    case NET_EVT_ADMIN_STATS:
    case NET_EVT_ADMIN_LIST_DONE:
    case NET_EVT_MODERATION:
        app_admin_on_net_event(state, evt);
        break;
    case NET_EVT_SEND_FAILED:
        if (evt->data.send_failed.client_nonce != 0) {
            mw_fail_pending(&state->window, evt->data.send_failed.client_nonce);
        }
        app_notice(state, "Not sent: %s.", err_str(evt->data.send_failed.reason));
        break;
    case NET_EVT_DISCONNECTED:
        app_on_disconnected(state, evt);
        app_media_on_connection_change(state, false);
        app_emoji_on_connection_change(state, false);
        app_profile_on_connection_change(state, false);
        app_call_on_connection_change(state, false);
        app_huddle_on_connection_change(state, false);
        app_group_on_connection_change(state, false);
        app_prod_on_disconnected(state);
        app_account_on_disconnected(state);
        app_channels_on_disconnected(state);
        app_admin_on_disconnected(state);
        break;
    case NET_EVT_TRANSFER_PROGRESS:
    case NET_EVT_UPLOAD_DONE:
    case NET_EVT_UPLOAD_FAILED:
    case NET_EVT_BLOB_FETCHED:
    case NET_EVT_BLOB_FAILED:
        // Emotes, avatars and attachments share blob downloads; each claims its own.
        if (!app_emoji_on_blob(state, evt) && !app_profile_on_blob(state, evt)) {
            app_media_on_net_event(state, evt);  // May take ownership of fetched bytes.
        }
        break;
    }
    state->needs_redraw = true;
}

// ===========================================================================
// Database pages -> message window
// ===========================================================================

static void app_merge_page(AppState *state, const StorePage *page, MwTrimSide side) {
    static char display[PROTO_MAX_TEXT_BYTES];  // UI thread only.
    for (uint32_t i = 0; i < page->count; i++) {
        ChatMessageInput msg = {0};
        msg.id = page->rows[i].id;
        msg.author_id = page->rows[i].author_id;
        msg.author = store_page_author(page, i);
        if (msg.author.len == 0) {
            msg.author = app_user_name(state, msg.author_id);
        }
        msg.body = app_display_text(store_page_body(page, i), display, sizeof(display));
        msg.sent_at_ms = page->rows[i].sent_at_ms;
        msg.has_attachment = page->rows[i].has_attachment;
        msg.attachment = page->rows[i].attachment;
        msg.parent_id = page->rows[i].parent_id;
        msg.broadcast_to_channel = page->rows[i].broadcast_to_channel;
        msg.reply_count = page->rows[i].reply_count;
        msg.last_reply_at_ms = page->rows[i].last_reply_at_ms;
        msg.edited_at_ms = page->rows[i].edited_at_ms;
        msg.is_deleted = page->rows[i].is_deleted;
        mw_insert(&state->window, &msg, side);
    }
}

static void app_apply_page(AppState *state, const StorePage *page, Arena *scratch) {
    MessageWindow *window = &state->window;
    bool is_full_page = page->count >= page->limit;
    switch (page->kind) {
    case DB_PAGE_LATEST:
        app_merge_page(state, page, MW_TRIM_OLDEST);
        app_outbox_repopulate_window(state, page->channel_id, 0);
        window->has_older = is_full_page;
        state->should_scroll_to_bottom = true;
        break;
    case DB_PAGE_BEFORE:
        if (window->count == 0) {
            state->should_scroll_to_bottom = true;  // A search jump: the hit is the last row.
        }
        state->feed_anchor = ui_feed_capture_anchor(state, scratch);
        window->has_older = false;  // Allow rows below the current first id.
        app_merge_page(state, page, MW_TRIM_NEWEST);
        window->has_older = is_full_page;
        break;
    case DB_PAGE_AFTER: {
        state->feed_anchor = ui_feed_capture_anchor(state, scratch);
        window->has_newer = false;
        app_merge_page(state, page, MW_TRIM_OLDEST);
        const DirChannel *channel = app_active_channel(state);
        bool is_behind = channel != NULL && channel->last_message_id > mw_last_id(window);
        window->has_newer = is_full_page || is_behind;
        break;
    }
    }
    app_emoji_apply_reactions(state, page);
    app_unfurl_scan_window(state);
}

static void app_drain_pages(AppState *state, Arena *scratch) {
    StorePage *page = NULL;
    while (store_poll_page(state->store, &page)) {
        if (page->is_files_list) {
            app_files_browser_on_page(state, page);
            store_page_free(&page);
            continue;
        }
        if (page->is_search) {
            app_search_on_page(state, page);
            store_page_free(&page);
            continue;
        }
        if (app_prod_on_page(state, page) || app_messaging_on_page(state, page)) {
            store_page_free(&page);
            continue;
        }
        if (page->is_reactions_only) {
            bool for_main = page->channel_id == state->active_channel_id;
            bool for_thread = state->thread.is_open && page->channel_id == state->thread.channel_id;
            if ((for_main || for_thread) && !page->has_failed) {
                app_emoji_apply_reactions(state, page);
                state->needs_redraw = true;
            }
            store_page_free(&page);
            continue;
        }
        bool is_current = page->request_id == state->page_request_id &&
                          page->channel_id == state->active_channel_id;
        if (is_current) {
            state->is_page_pending = false;
            if (page->has_failed) {
                app_notice(state, "Could not read message history from disk.");
            } else {
                app_apply_page(state, page, scratch);
            }
            state->needs_redraw = true;
        }
        store_page_free(&page);
    }
}

void app_drain_events(AppState *state) {
    NetEvent evt = {0};
    uint32_t handled = 0;
    state->has_backlog = false;
    while (handled < APP_MAX_EVENTS_PER_DRAIN && transport_poll_event(state->transport, &evt)) {
        app_apply_net_event(state, &evt);
        net_event_release(&evt);
        handled++;
    }
    state->has_backlog = (handled == APP_MAX_EVENTS_PER_DRAIN);
    // Anchor capture needs a little scratch memory; reuse a static arena so
    // this never allocates per call.
    static Arena scratch = {0};
    if (scratch.base == NULL && arena_init(&scratch, 64u * 1024u) != ERR_OK) {
        return;
    }
    app_drain_pages(state, &scratch);
    arena_reset(&scratch);
    app_media_drain(state);
    app_call_drain(state);
    app_unfurl_drain(state);
    app_prod_b_drain_translate(state);
    app_polish_tick(state);
}

// ===========================================================================
// Feed: measured heights and paging
// ===========================================================================

static bool app_store_heights(AppState *state, const FeedLayoutInfo *info) {
    bool has_changed = false;
    for (size_t i = info->first; i < info->end && i < state->window.count; i++) {
        ChatMessage *msg = &state->window.items[i];
        float measured = info->measured[i - info->first];
        float delta = msg->height - measured;
        bool is_stale = msg->height_width != info->width;
        if (is_stale || delta > APP_HEIGHT_EPSILON || delta < -APP_HEIGHT_EPSILON) {
            msg->height = measured;
            msg->height_width = info->width;
            has_changed = true;
        }
    }
    return has_changed;
}

void app_feed_after_layout(AppState *state, const FeedLayoutInfo *info) {
    if (!state->has_account) {
        return;  // The welcome screen: no feed, no media, no store.
    }
    app_media_after_layout(state, info);
    app_emoji_after_layout(state, info);
    app_profile_after_layout(state, info);
    if (app_store_heights(state, info)) {
        // Estimates were replaced by real heights: lay out again, keeping
        // either the bottom or the first visible message in place.
        state->needs_redraw = true;
        if (info->was_at_bottom) {
            state->should_scroll_to_bottom = true;
        } else {
            state->feed_anchor = info->anchor;
        }
    }
    if (state->is_page_pending || state->window.count == 0) {
        return;
    }
    const MessageWindow *window = &state->window;
    if (window->has_older && info->first < APP_PAGE_TRIGGER) {
        app_request_page(state, DB_PAGE_BEFORE, mw_first_id(window));
    } else if (window->has_newer && info->end + APP_PAGE_TRIGGER > window->count) {
        app_request_page(state, DB_PAGE_AFTER, mw_last_id(window));
    }
}

// ===========================================================================
// Lifecycle
// ===========================================================================

static void app_on_stored_user(const DbUser *user, void *userdata) {
    AppState *state = userdata;
    if (dir_upsert_user(&state->dir, user->id, user->name, PROTO_PRESENCE_OFFLINE) != ERR_OK) {
        return;
    }
    if (user->e2ee.has_key || user->e2ee.has_pin) {
        E2eePublicBundle bundle = {0};
        if (user->e2ee.has_key) {
            memcpy(bundle.ed25519_pk, user->e2ee.ed25519_pk, E2EE_ED25519_PK_BYTES);
            memcpy(bundle.x25519_pk, user->e2ee.x25519_pk, E2EE_X25519_PK_BYTES);
            memcpy(bundle.signature, user->e2ee.signature, E2EE_SIG_BYTES);
        }
        dir_restore_e2ee_key(&state->dir, user->id, user->e2ee.has_key,
                             user->e2ee.has_key ? &bundle : NULL,
                             user->e2ee.has_pin,
                             user->e2ee.has_pin ? user->e2ee.pinned_ed25519_pk : NULL,
                             user->e2ee.key_changed);
    }
    if (user->profile_rev == 0) {
        return;
    }
    DirProfile profile = {
        .user_id = user->id,
        .revision = user->profile_rev,
        .display_name = user->display_name,
        .status = user->status,
        .bio = user->bio,
        .avatar = user->avatar,
    };
    if (dir_set_profile(&state->dir, &profile, NULL) != ERR_OK) {
        LOG_WARN("skipping a stored profile");
    }
}

static void app_on_stored_channel(const DbChannel *row, void *userdata) {
    AppState *state = userdata;
    DirChannel *channel = NULL;
    ErrCode err = ERR_OK;
    if (row->dm_peer_id != 0) {
        err = dir_upsert_dm(&state->dir, row->id, row->dm_peer_id, &channel);
    } else if (row->kind == DB_CHANNEL_GROUP_DM) {
        err = dir_upsert_group_dm(&state->dir, row->id, &channel);
    } else {
        err = dir_upsert_channel(&state->dir, row->id, row->name, &channel);
    }
    if (err == ERR_OK) {
        channel->last_message_id = row->last_message_id;
        channel->last_read_id = row->last_read_id;
        channel->unread_count = row->unread_count;
        channel->last_reaction_seq = row->last_reaction_seq;
    }
}

static void app_on_stored_member(uint64_t channel_id, uint64_t user_id, void *userdata) {
    AppState *state = userdata;
    dir_add_member(&state->dir, channel_id, user_id);
}

static void app_on_stored_emote(const DbEmote *row, void *userdata) {
    AppState *state = userdata;
    if (emote_table_add(&state->emotes, row->id, row->name, row->sha256, row->size, row->creator_id) != ERR_OK) {
        LOG_WARN("skipping a stored emote");
    }
}

// What the session record says about the account (secrets included).
static void app_take_session(AppState *state, const DbSession *session) {
    state->self_user_id = session->user_id;
    state->account.has_legacy_token = session->has_legacy_token;
    memcpy(state->account.legacy_token, session->legacy_token, sizeof(state->account.legacy_token));
    state->account.has_hub_identity = session->has_hub_identity;
    memcpy(state->account.hub_identity, session->hub_identity, sizeof(state->account.hub_identity));
    if (session->has_hub_identity) {
        auth_identity_fingerprint(session->hub_identity, state->account.hub_fingerprint);
    }
}

// --forget-hub-key: the operator confirmed a new hub identity; trust the
// next one seen (it is pinned again on first contact).
static ErrCode app_forget_hub_key(AppState *state, DbContext *db, DbSession *session) {
    if (!state->config.should_forget_hub_key || !session->has_hub_identity) {
        return ERR_OK;
    }
    ErrCode err = db_forget_hub_identity(db);
    if (err == ERR_OK) {
        session->has_hub_identity = false;
        memset(session->hub_identity, 0, sizeof(session->hub_identity));
        LOG_INFO("forgot the pinned hub identity; the next one will be trusted");
    }
    return err;
}

// A history file belongs to one account on one server: ids from another hub
// would collide.
static ErrCode app_check_session(AppState *state, DbContext *db, DbSession *out_session) {
    ErrCode err = db_load_session(db, out_session);
    if (err == ERR_NOT_FOUND) {
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    char server[DB_MAX_SERVER_BYTES + 1];
    app_server_label(&state->config, server, sizeof(server));
    if (strcmp(out_session->server, server) != 0 ||
        strcmp(out_session->user_name, state->config.user_name) != 0) {
        LOG_ERROR("%s belongs to %s on %s; pass a different --db", state->config.db_path,
                  out_session->user_name, out_session->server);
        return ERR_INVALID_ARG;
    }
    err = app_forget_hub_key(state, db, out_session);
    if (err == ERR_OK) {
        app_take_session(state, out_session);
    }
    return err;
}

// Synchronous: runs once at startup, before the window loop (like Part 1's
// history load). Afterwards the DbContext belongs to the store thread.
static ErrCode app_open_storage(AppState *state, DbSession *out_session, AppWakeFn wake_fn,
                                void *wake_userdata) {
    DbContext *db = NULL;
    ErrCode err = app_storage_open(state, &db);  // Encrypted at rest (Part 10).
    if (err == ERR_OK) {
        err = app_check_session(state, db, out_session);
    }
    if (err == ERR_OK) {
        err = db_load_users(db, app_on_stored_user, state);
    }
    if (err == ERR_OK) {
        err = db_load_channels(db, state->self_user_id, app_on_stored_channel, state);
    }
    if (err == ERR_OK) {
        err = db_load_members(db, app_on_stored_member, state);
    }
    if (err == ERR_OK) {
        err = db_load_emotes(db, app_on_stored_emote, state);
    }
    if (err == ERR_OK) {
        err = db_load_sender_keys(db, app_group_on_stored_key, state);
    }
    if (err == ERR_OK) {
        err = db_load_drafts(db, app_draft_on_loaded, state);
    }
    if (err == ERR_OK) {
        err = db_outbox_load(db, app_outbox_on_loaded, state);
    }
    if (err == ERR_OK) {
        err = db_load_pins(db, app_prod_on_stored_pin, state);  // Part 14A: offline pin badge.
    }
    if (err == ERR_OK) {
        err = db_load_bookmarks(db, DB_MAX_BOOKMARKS, app_prod_b_on_stored_bookmark, state);
    }
    if (err == ERR_OK) {
        err = db_load_reminders(db, DB_MAX_REMINDERS, app_prod_b_on_stored_reminder, state);
    }
    if (err == ERR_OK) {
        err = db_load_scheduled_drafts(db, DB_MAX_SCHEDULED_DRAFTS, app_prod_b_on_stored_scheduled, state);
    }
    if (err == ERR_OK && state->prod.b != NULL) {
        err = db_get_personal_sync_version(db, &state->prod.b->personal_sync_version);
    }
    if (err == ERR_OK) {
        err = db_load_channel_prefs(db, app_notify_on_stored_prefs, state);  // Part 15.
    }
    if (err == ERR_OK) {
        err = db_load_activity(db, DB_MAX_ACTIVITY, app_notify_on_stored_activity, state);
    }
    if (err == ERR_OK) {
        LOG_INFO("local cache: %zu users, %zu channels", state->dir.user_count,
                 state->dir.channel_count);
        err = store_start(&db, wake_fn, wake_userdata, &state->store);
    }
    db_close(&db);  // No-op once the store owns it.
    return err;
}

static bool app_open_channel_named(AppState *state, const char *name) {
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        if (strcmp(state->dir.channels[i].name, name) == 0) {
            app_switch_channel(state, state->dir.channels[i].id);
            return true;
        }
    }
    return false;
}

// --channel if cached (else open it once the hub announces it), then
// #general, then whatever comes first.
static void app_open_first_channel(AppState *state) {
    const char *wanted = state->config.initial_channel;
    if (wanted[0] != '\0' && !app_open_channel_named(state, wanted)) {
        snprintf(state->pending_channel, sizeof(state->pending_channel), "%s", wanted);
    }
    if (state->active_channel_id == 0 && !app_open_channel_named(state, "general") &&
        state->dir.channel_count > 0) {
        app_switch_channel(state, state->dir.channels[0].id);
    }
}

// Everything that does not depend on an account: the welcome screen needs
// only this.
static ErrCode app_init_base(AppState *state, const AppConfig *config, SDL_Renderer *renderer, AppWakeFn wake_fn,
                             void *wake_userdata) {
    memset(state, 0, sizeof(*state));
    state->config = *config;
    state->renderer = renderer;
    state->wake_fn = wake_fn;
    state->wake_userdata = wake_userdata;
    state->media_event_type = app_media_user_event_type();
    app_prefs_init(state);
    input_edit_clear(&state->input);
    state->input.multiline = true;
    input_edit_clear(&state->thread.input);
    state->thread.input.multiline = true;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    ErrCode err = dir_init(&state->dir);
    if (err == ERR_OK) {
        err = mw_init(&state->window);
    }
    if (err == ERR_OK) {
        err = mw_init(&state->thread.window);
    }
    if (err == ERR_OK) {
        // Drafts and the offline outbox grow on first use (Part 22).
        state->unfurl_cache = calloc(APP_UNFURL_CACHE_CAP, sizeof(AppUnfurlEntry));
        if (state->unfurl_cache == NULL) {
            err = ERR_OUT_OF_MEMORY;
        }
    }
    if (err == ERR_OK) {
        uint8_t seed[8] = {0};
        crypto_random_bytes(seed, sizeof(seed));
        // Keep top bits clear so increments never wrap to 0 in practice.
        state->next_client_nonce = clack_read_u64_le(seed) & ((1ull << 48) - 1ull);
        if (state->next_client_nonce == 0) {
            state->next_client_nonce = 1u;
        }
    }
    if (err == ERR_OK) {
        err = app_prod_b_init(state);
    }
    if (err == ERR_OK) {
        err = app_emoji_init(state);
    }
    if (err == ERR_OK) {
        err = app_profile_init(state);
    }
    if (err == ERR_OK) {
        err = app_account_init(state);
    }
    if (err == ERR_OK) {
        err = app_channels_init(state);
    }
    if (err == ERR_OK) {
        err = app_admin_init(state);
    }
    if (err == ERR_OK) {
        err = app_polish_init(state);
    }
    state->needs_redraw = true;
    return err;
}

// The account in state->config: its history, media cache and network.
static ErrCode app_open_account(AppState *state, NetCredentials *creds) {
    DbSession session = {0};
    ErrCode err = app_open_storage(state, &session, state->wake_fn, state->wake_userdata);
    if (err == ERR_OK) {
        err = app_e2ee_init(state, &session);
    }
    crypto_wipe(&session, sizeof(session));
    if (err == ERR_OK) {
        err = app_media_init(state, state->wake_fn, state->wake_userdata);
    }
    if (err == ERR_OK) {
        err = app_call_init(state, state->wake_fn, state->wake_userdata);
        if (err == ERR_OK) {
            app_huddle_init(state);
        }
    }
    state->has_account = err == ERR_OK;
    if (err == ERR_OK) {
        err = app_auth_start(state, creds);
    }
    if (err == ERR_OK) {
        app_open_first_channel(state);  // Cached history shows before the hub answers.
    }
    return err;
}

ErrCode app_init(AppState *state, const AppConfig *config, SDL_Renderer *renderer, AppWakeFn wake_fn,
                 void *wake_userdata) {
    if (state == NULL || config == NULL || renderer == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = app_init_base(state, config, renderer, wake_fn, wake_userdata);
    if (err != ERR_OK) {
        return err;
    }
    if (config->user_name[0] == '\0') {
        app_auth_open_welcome(state, "");  // Nobody has signed in on this computer yet.
        return ERR_OK;
    }
    return app_open_account(state, NULL);
}

void app_shutdown(AppState *state) {
    if (state == NULL) {
        return;
    }
    // Save active drafts before stopping storage; stop network first so no new messages arrive.
    app_draft_save_active(state);
    unfurl_worker_stop(&state->unfurl_worker);
    app_huddle_shutdown(state);
    app_call_shutdown(state);
    transport_stop(&state->transport);
    app_profile_shutdown(state);  // Before the media worker its jobs use.
    app_media_shutdown(state);
    store_stop(&state->store);
    crypto_wipe(&state->db_key, sizeof(state->db_key));  // The store no longer reads pages.
    app_emoji_shutdown(state);
    app_group_shutdown(state);
    app_e2ee_shutdown(state);
    app_auth_shutdown(state);
    app_prod_b_shutdown(state);
    app_account_shutdown(state);
    app_channels_shutdown(state);
    app_admin_shutdown(state);
    app_polish_shutdown(state);
    mw_destroy(&state->thread.window);
    mw_destroy(&state->window);
    dir_destroy(&state->dir);
    free(state->drafts);
    free(state->outbox);
    free(state->unfurl_cache);
    state->drafts = NULL;
    state->draft_count = 0;
    state->draft_cap = 0;
    state->outbox = NULL;
    state->outbox_count = 0;
    state->outbox_cap = 0;
    state->unfurl_cache = NULL;
    state->has_account = false;
}

// One SDL event type for every workspace's file dialogs (registered once).
uint32_t app_media_user_event_type(void) {
    static uint32_t s_media_event_type = 0;
    if (s_media_event_type == 0) {
        s_media_event_type = SDL_RegisterEvents(1);
    }
    return s_media_event_type;
}

// What ties an AppState to main.c's workspace list survives an account
// switch inside the same workspace (the state itself is reset).
typedef struct {
    bool is_added_workspace;
    bool (*is_account_open_elsewhere)(const AppState *self, const AppConfig *next, void *ctx);
    void *workspace_ctx;
    OsNotify *os;  // Part 15: the window's banners, badge and tray (borrowed).
} AppWorkspaceLink;

static AppWorkspaceLink app_workspace_link_save(const AppState *state) {
    AppWorkspaceLink link = {state->is_added_workspace, state->is_account_open_elsewhere, state->workspace_ctx,
                             state->notify.os};
    return link;
}

static void app_workspace_link_restore(AppState *state, const AppWorkspaceLink *link) {
    state->is_added_workspace = link->is_added_workspace;
    state->is_account_open_elsewhere = link->is_account_open_elsewhere;
    state->workspace_ctx = link->workspace_ctx;
    state->notify.os = link->os;
}

// Removes `path` if it exists (an empty directory, or a file).
static void app_remove_if_present(const char *path, const char *suffix) {
    char full[APP_MAX_PATH_BYTES + 16];
    int n = snprintf(full, sizeof(full), "%s%s", path, suffix);
    if (n > 0 && (size_t)n < sizeof(full)) {
        SDL_RemovePath(full);  // Fails harmlessly when absent (or a non-empty directory).
    }
}

bool app_discard_unused_account(AppState *state) {
    // Only files this run created for an account that never signed in: a
    // user id on file means it did, and its history is never touched.
    if (!state->has_account || state->self_user_id != 0 || state->config.has_explicit_db) {
        return false;
    }
    char db_path[APP_MAX_PATH_BYTES];
    memcpy(db_path, state->config.db_path, sizeof(db_path));
    AppConfig config = state->config;
    config.db_path[0] = '\0';
    SDL_Renderer *renderer = state->renderer;
    AppWakeFn wake_fn = state->wake_fn;
    void *wake_userdata = state->wake_userdata;
    uint32_t media_event_type = state->media_event_type;
    AppWorkspaceLink link = app_workspace_link_save(state);
    app_shutdown(state);  // Closes the database first.
    ErrCode err = app_init_base(state, &config, renderer, wake_fn, wake_userdata);
    state->media_event_type = media_event_type;
    app_workspace_link_restore(state, &link);
    if (err != ERR_OK) {
        LOG_ERROR("could not reset the app state: %s", err_str(err));
    }
    app_remove_if_present(db_path, "-wal");
    app_remove_if_present(db_path, "-shm");
    app_remove_if_present(db_path, "-journal");
    app_remove_if_present(db_path, "-media");  // Empty: nothing was ever downloaded.
    app_remove_if_present(db_path, "");
    LOG_INFO("removed the unused local files of an account that never signed in");
    return true;
}

void app_switch_account(AppState *state, const AppConfig *config, NetCredentials *creds) {
    // Copies first: `config` may point into the state about to be reset.
    AppConfig next = *config;
    SDL_Renderer *renderer = state->renderer;
    AppWakeFn wake_fn = state->wake_fn;
    void *wake_userdata = state->wake_userdata;
    uint32_t media_event_type = state->media_event_type;  // SDL event types are never freed.
    AppWorkspaceLink link = app_workspace_link_save(state);
    app_shutdown(state);
    ErrCode err = app_init_base(state, &next, renderer, wake_fn, wake_userdata);
    state->media_event_type = media_event_type;
    app_workspace_link_restore(state, &link);
    if (err == ERR_OK) {
        LOG_INFO("local database: %s", next.db_path);
        err = app_open_account(state, creds);
    }
    net_credentials_wipe(creds);
    if (err != ERR_OK) {
        LOG_ERROR("could not open the account: %s", err_str(err));
        transport_stop(&state->transport);
        char message[APP_MAX_NOTICE_BYTES];
        snprintf(message, sizeof(message), "Could not open this account's local history (%s).", err_str(err));
        app_auth_open_welcome(state, message);
    }
}
