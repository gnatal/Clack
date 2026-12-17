// Emoji (Part 4), on the wiring layer: custom emotes, reactions, the picker
// and `:shortcode:` autocomplete.
//
// Life of a custom emote on screen:
//   drawn -> LOAD_EMOTE job (disk cache, decode) -> texture strip
//              \-> not cached: FETCH_BLOB -> STORE_EMOTE job (digest check,
//                  cache, decode) -> texture strip
// Adding one: modal (name) -> file dialog -> PREPARE_EMOTE job (read, check
//             limits, cache) -> upload + EMOTE_ADD -> the hub broadcasts it.
//             The modal stays open throughout (AddEmoteStage) and shows any
//             refusal: which limit the image broke, a taken name, a failed
//             upload. It closes when the hub announces the emote.
//
// Reactions are never counted from live events. Every change is written to
// the database (idempotent by its hub-wide seq), then the loaded window's
// reactions are re-read from it, so live, backfilled and reloaded views can
// never disagree.

#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "core/unicode.h"
#include "ui/app_internal.h"
#include "ui/emoji_search.h"

// Adding an emote (defined below, used by the network handlers).
static bool app_emoji_is_adding(const AppState *state, AddEmoteStage stage);
CLACK_PRINTF(2, 3)
static void app_emoji_add_failed(AppState *state, const char *fmt, ...);
static void app_emoji_on_announced(AppState *state, const NetEvent *evt);

// ===========================================================================
// Lifecycle
// ===========================================================================

static void app_emoji_free_texture(void *texture, void *userdata) {
    (void)userdata;
    SDL_DestroyTexture(texture);
}

ErrCode app_emoji_init(AppState *state) {
    state->autocomplete_dismissed_at = SIZE_MAX;
    return emote_table_init(&state->emotes, EMOTE_TABLE_BUDGET_BYTES, app_emoji_free_texture, NULL);
}

void app_emoji_shutdown(AppState *state) {
    emote_table_destroy(&state->emotes);
}

// ===========================================================================
// Network events
// ===========================================================================

// Part 21: an admin removed or renamed a known emote.
static bool app_emoji_on_emote_change(AppState *state, const NetEvent *evt, StrSlice name) {
    uint64_t id = evt->data.emote.emote_id;
    if (evt->data.emote.is_deleted) {
        emote_table_remove(&state->emotes, id);
        store_delete_emote(state->store, id);
        state->needs_redraw = true;
        return true;
    }
    int32_t index = emote_table_find(&state->emotes, name);
    const Emote *same_name = (index >= 0) ? emote_table_at_const(&state->emotes, (size_t)index) : NULL;
    if (same_name != NULL && same_name->id == id) {
        return false;  // A repeat: nothing changed.
    }
    if (emote_table_rename(&state->emotes, id, name) != ERR_OK) {
        return false;  // Unknown id: a new emote.
    }
    DbEmote row = {
        .id = id,
        .creator_id = evt->data.emote.creator_id,
        .name = name,
        .sha256 = evt->data.emote.sha256,
        .size = evt->data.emote.size,
    };
    store_upsert_emote(state->store, &row);
    state->needs_redraw = true;
    return true;
}

static void app_emoji_on_emote(AppState *state, const NetEvent *evt) {
    StrSlice name = str_from_cstr(evt->data.emote.name);
    if (app_emoji_on_emote_change(state, evt, name)) {
        return;
    }
    ErrCode err = emote_table_add(&state->emotes, evt->data.emote.emote_id, name, evt->data.emote.sha256,
                                  evt->data.emote.size, evt->data.emote.creator_id);
    if (err != ERR_OK) {
        LOG_WARN("ignoring emote announcement: %s", err_str(err));
        return;
    }
    DbEmote row = {
        .id = evt->data.emote.emote_id,
        .creator_id = evt->data.emote.creator_id,
        .name = name,
        .sha256 = evt->data.emote.sha256,
        .size = evt->data.emote.size,
    };
    store_upsert_emote(state->store, &row);
    app_emoji_on_announced(state, evt);
    // Messages already on screen may mention it: draw them again.
    state->needs_redraw = true;
}

static void app_emoji_on_reaction(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.reaction.channel_id);
    if (channel == NULL) {
        return;
    }
    // The database ignores a change older than the one it holds, so a copy
    // that arrives twice (live and in a backfill) is harmless.
    store_apply_reaction(state->store, channel->id, evt->data.reaction.message_id, evt->data.reaction.user_id,
                         str_from_cstr(evt->data.reaction.name), evt->data.reaction.is_active,
                         evt->data.reaction.seq);
    // During a sync, SYNC_DONE moves the watermark: reactions of a backfill
    // arrive in seq order but may be split across pages.
    bool is_live = channel->sync == CHANNEL_SYNC_DONE;
    if (is_live && evt->data.reaction.seq > channel->last_reaction_seq) {
        channel->last_reaction_seq = evt->data.reaction.seq;
    }
    bool is_loaded = channel->id == state->active_channel_id &&
                     mw_find(&state->window, evt->data.reaction.message_id) >= 0;
    state->needs_reaction_refresh |= is_loaded;
    bool is_thread_loaded = state->thread.is_open && channel->id == state->thread.channel_id &&
                            mw_find(&state->thread.window, evt->data.reaction.message_id) >= 0;
    state->needs_thread_reaction_refresh |= is_thread_loaded;
    if (is_live && evt->data.reaction.is_active) {
        app_notify_on_reaction(state, channel->id, evt->data.reaction.message_id, evt->data.reaction.user_id,
                               str_from_cstr(evt->data.reaction.name));
    }
}

void app_emoji_on_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_EMOTE:    app_emoji_on_emote(state, evt); break;
    case NET_EVT_REACTION: app_emoji_on_reaction(state, evt); break;
    default:               break;
    }
}

void app_emoji_on_connection_change(AppState *state, bool is_online) {
    if (!is_online && app_emoji_is_adding(state, ADD_EMOTE_UPLOADING)) {
        app_emoji_add_failed(state, "Lost the connection to the server; the emote was not added. Try again.");
    }
    for (size_t i = 0; i < state->emotes.count; i++) {
        Emote *e = emote_table_at(&state->emotes, i);
        bool was_offline = e->state == EMOTE_STATE_FAILED && e->error == ERR_NOT_CONNECTED;
        if ((is_online && was_offline) || (!is_online && e->state == EMOTE_STATE_FETCHING)) {
            e->state = EMOTE_STATE_NONE;  // Asked for again when next drawn.
        }
    }
}

// ===========================================================================
// Reactions
// ===========================================================================

static void app_emoji_apply_to_window(MessageWindow *win, const StorePage *page, uint64_t first_id,
                                      uint64_t last_id) {
    mw_clear_reactions(win, first_id, last_id);
    for (uint32_t i = 0; i < page->reaction_count; i++) {
        const StoreReactionRow *r = &page->reactions[i];
        mw_add_reaction(win, r->message_id, str_from_cstr(r->name), r->count, r->is_mine);
    }
}

void app_emoji_apply_reactions(AppState *state, const StorePage *page) {
    if (page->has_failed) {
        return;
    }
    bool is_thread_target = state->thread.is_open && page->channel_id == state->thread.channel_id &&
                            (page->is_thread ||
                             (page->is_reactions_only &&
                              page->request_id == state->thread_reaction_request_id));
    if (is_thread_target) {
        uint64_t first_id = page->first_id;
        uint64_t last_id = page->last_id;
        if (!page->is_reactions_only) {
            if (page->count == 0) {
                return;
            }
            first_id = page->rows[0].id;
            last_id = page->rows[page->count - 1u].id;
        }
        app_emoji_apply_to_window(&state->thread.window, page, first_id, last_id);
        state->needs_redraw = true;
        return;
    }
    if (page->channel_id != state->window.channel_id) {
        return;
    }
    uint64_t first_id = page->first_id;
    uint64_t last_id = page->last_id;
    if (page->is_reactions_only) {
        if (page->request_id != state->reaction_request_id) {
            return;  // A newer refresh is on its way.
        }
    } else if (page->count > 0) {
        first_id = page->rows[0].id;
        last_id = page->rows[page->count - 1u].id;
    } else {
        return;
    }
    app_emoji_apply_to_window(&state->window, page, first_id, last_id);
    state->needs_redraw = true;
}

static void app_emoji_send_react_in(AppState *state, uint64_t channel_id, uint64_t message_id,
                                    StrSlice name, bool is_add) {
    if (channel_id == 0 || name.len == 0 || name.len > EMOJI_MAX_NAME_BYTES) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Not connected: reactions need the server.");
        return;
    }
    // Not applied locally: the hub's echo goes through the database like
    // everyone else's, so counts never drift.
    NetCommand cmd = {0};
    cmd.type = NET_CMD_REACT;
    cmd.data.react.channel_id = channel_id;
    cmd.data.react.message_id = message_id;
    memcpy(cmd.data.react.name, name.ptr, name.len);
    cmd.data.react.is_add = is_add;
    app_send_command(state, &cmd);
}

void app_emoji_toggle_reaction(AppState *state, uint32_t row, uint32_t slot) {
    if (row >= state->window.count) {
        return;
    }
    const ChatMessage *msg = &state->window.items[row];
    const MsgReaction *r = mw_msg_reaction(&state->window, msg, slot);
    if (r == NULL) {
        return;
    }
    app_emoji_send_react_in(state, state->active_channel_id, msg->id, str_from_cstr(r->name), !r->is_mine);
}

void app_emoji_toggle_thread_reaction(AppState *state, uint32_t row, uint32_t slot) {
    if (!state->thread.is_open || row >= state->thread.window.count) {
        return;
    }
    const ChatMessage *msg = &state->thread.window.items[row];
    const MsgReaction *r = mw_msg_reaction(&state->thread.window, msg, slot);
    if (r == NULL) {
        return;
    }
    app_emoji_send_react_in(state, state->thread.channel_id, msg->id, str_from_cstr(r->name), !r->is_mine);
}

// Adds our reaction `name` unless it is already there (then removes it,
// like clicking the chip).
static void app_emoji_react_with(AppState *state, uint64_t message_id, StrSlice name) {
    uint64_t channel_id = state->active_channel_id;
    const ChatMessage *msg = NULL;
    const MessageWindow *window = &state->window;
    int64_t row = mw_find(&state->window, message_id);
    if (row >= 0) {
        msg = &state->window.items[row];
    } else if (state->thread.is_open) {
        int64_t trow = mw_find(&state->thread.window, message_id);
        if (trow >= 0) {
            msg = &state->thread.window.items[trow];
            window = &state->thread.window;
            channel_id = state->thread.channel_id;
        }
    }
    if (msg == NULL) {
        return;
    }
    bool is_mine = false;
    for (uint32_t i = 0; i < msg->reaction_count; i++) {
        const MsgReaction *r = mw_msg_reaction(window, msg, i);
        if (r != NULL && str_equals(str_from_cstr(r->name), name)) {
            is_mine = r->is_mine;
        }
    }
    app_emoji_send_react_in(state, channel_id, message_id, name, !is_mine);
}

// ===========================================================================
// Emote textures
// ===========================================================================

// Several emotes may share one image (same digest, different names): every
// download and decode result applies to all of them.
static bool app_emoji_sha_is_fetching(const EmoteTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; i < table->count; i++) {
        const Emote *e = &table->items[i];
        if (e->state == EMOTE_STATE_FETCHING && attachment_sha_equal(e->sha256, sha256)) {
            return true;
        }
    }
    return false;
}

static void app_emoji_set_state_sha(EmoteTable *table, const uint8_t sha256[ATTACH_SHA256_BYTES], EmoteState from,
                                    EmoteState to, ErrCode error) {
    for (size_t i = 0; i < table->count; i++) {
        Emote *e = &table->items[i];
        if (e->state == from && attachment_sha_equal(e->sha256, sha256)) {
            e->state = to;
            e->error = error;
        }
    }
}

static void app_emoji_request_fetch(AppState *state, Emote *emote) {
    if (app_emoji_sha_is_fetching(&state->emotes, emote->sha256)) {
        emote->state = EMOTE_STATE_FETCHING;  // One download serves every name.
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        emote->state = EMOTE_STATE_FAILED;  // Retried on reconnect.
        emote->error = ERR_NOT_CONNECTED;
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_FETCH_BLOB;
    memcpy(cmd.data.fetch_blob.sha256, emote->sha256, sizeof(cmd.data.fetch_blob.sha256));
    cmd.data.fetch_blob.size = emote->size;
    emote->state = EMOTE_STATE_FETCHING;
    app_send_command(state, &cmd);
}

static void app_emoji_request_load(AppState *state, Emote *emote) {
    MediaJob job = {0};
    job.type = MEDIA_JOB_LOAD_EMOTE;
    memcpy(job.sha256, emote->sha256, sizeof(job.sha256));
    job.size = emote->size;
    job.max_side = EMOTE_DISPLAY_PX;
    if (app_media_submit_job(state, &job)) {
        emote->state = EMOTE_STATE_LOADING;
    }
}

bool app_emoji_on_blob(AppState *state, NetEvent *evt) {
    bool is_fetched = evt->type == NET_EVT_BLOB_FETCHED;
    const uint8_t *sha = is_fetched ? evt->data.blob.sha256 : evt->data.transfer.sha256;
    if (!app_emoji_sha_is_fetching(&state->emotes, sha)) {
        return false;
    }
    Emote *emote = NULL;
    for (size_t i = 0; i < state->emotes.count && emote == NULL; i++) {
        Emote *e = &state->emotes.items[i];
        emote = (e->state == EMOTE_STATE_FETCHING && attachment_sha_equal(e->sha256, sha)) ? e : NULL;
    }
    if (!is_fetched || evt->data.blob.size != emote->size) {
        ErrCode reason = is_fetched ? ERR_MALFORMED_PACKET : evt->data.transfer.reason;
        app_emoji_set_state_sha(&state->emotes, sha, EMOTE_STATE_FETCHING, EMOTE_STATE_FAILED, reason);
        return true;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_STORE_EMOTE;
    memcpy(job.sha256, emote->sha256, sizeof(job.sha256));
    job.size = emote->size;
    job.max_side = EMOTE_DISPLAY_PX;
    job.bytes = evt->data.blob.bytes;
    evt->data.blob.bytes = NULL;  // Moves into the job (released by submit on failure).
    EmoteState next = app_media_submit_job(state, &job) ? EMOTE_STATE_LOADING : EMOTE_STATE_NONE;
    app_emoji_set_state_sha(&state->emotes, sha, EMOTE_STATE_FETCHING, next, ERR_OK);
    return true;
}

// UI thread (SDL rendering): uploads the decoded strip for one emote.
static void app_emoji_upload_strip(AppState *state, Emote *emote, const MediaResult *result) {
    const MediaEmote *frames = &result->data.emote.frames;
    SDL_Texture *tex = NULL;
    if (result->err == ERR_OK) {
        tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                (int)(frames->frame_px * frames->frame_count), (int)frames->frame_px);
    }
    if (tex == NULL ||
        !SDL_UpdateTexture(tex, NULL, frames->pixels, (int)(frames->frame_px * frames->frame_count * 4u))) {
        SDL_DestroyTexture(tex);
        emote->state = EMOTE_STATE_FAILED;
        emote->error = (result->err != ERR_OK) ? result->err : ERR_OUT_OF_MEMORY;
        LOG_WARN("emote '%s' unusable: %s", emote->name, err_str(emote->error));
        return;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    emote_table_set_texture(&state->emotes, emote, tex, frames->frame_px, frames->frame_count,
                            frames->delays_ms);
}

static void app_emoji_on_decoded(AppState *state, MediaResult *result) {
    for (size_t i = 0; i < state->emotes.count; i++) {
        Emote *emote = &state->emotes.items[i];
        if (emote->state != EMOTE_STATE_LOADING || !attachment_sha_equal(emote->sha256, result->sha256)) {
            continue;
        }
        if (result->err == ERR_NOT_FOUND && result->type == MEDIA_JOB_LOAD_EMOTE) {
            app_emoji_request_fetch(state, emote);
        } else {
            // Each name gets its own small texture, so eviction stays per emote.
            app_emoji_upload_strip(state, emote, result);
        }
    }
}

// ===========================================================================
// Adding an emote: every outcome is reported inside the dialog
// ===========================================================================

static bool app_emoji_is_adding(const AppState *state, AddEmoteStage stage) {
    return state->modal == MODAL_ADD_EMOTE && state->add_emote_stage == stage;
}

// Back to naming with the reason shown in red; the typed name is kept so
// another file can be picked straight away.
static void app_emoji_add_failed(AppState *state, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(state->modal_error, sizeof(state->modal_error), fmt, args);
    va_end(args);
    if (n < 0) {
        state->modal_error[0] = '\0';
    }
    state->add_emote_stage = ADD_EMOTE_NAMING;
    state->needs_redraw = true;
}

static void app_emoji_report_rejected(AppState *state, const MediaResult *result) {
    const EmoteReject *reject = &result->data.prepared.reject;
    switch (reject->kind) {
    case EMOTE_REJECT_FILE_SIZE:
        app_emoji_add_failed(state, "That file is over %u MB. Pick an image of at most %u MB.",
                             EMOTE_MAX_SOURCE_BYTES / (1024u * 1024u), EMOTE_MAX_SOURCE_BYTES / (1024u * 1024u));
        break;
    case EMOTE_REJECT_DIMENSIONS:
        app_emoji_add_failed(state, "That image is %ux%u pixels. Pick one of at most %ux%u.", reject->width,
                             reject->height, EMOTE_MAX_SOURCE_SIDE, EMOTE_MAX_SOURCE_SIDE);
        break;
    case EMOTE_REJECT_FRAMES:
        app_emoji_add_failed(state, "That animation has more than %u frames.", EMOTE_MAX_SOURCE_FRAMES);
        break;
    case EMOTE_REJECT_FORMAT:
        app_emoji_add_failed(state, "That file is not a PNG, JPEG, GIF or WebP image (or it is damaged).");
        break;
    case EMOTE_REJECT_TOO_COMPLEX:
        app_emoji_add_failed(state, "That image stays over %u KB even when shrunk. Try a simpler or shorter "
                             "one.", EMOTE_MAX_BYTES / 1024u);
        break;
    case EMOTE_REJECT_NONE:
        app_emoji_add_failed(state, "Could not read that file (%s).", err_str(result->err));
        break;
    }
}

static void app_emoji_send_emote(AppState *state, MediaResult *result) {
    const Attachment *att = &result->data.prepared.attachment;
    StrSlice name = str_from_cstr(state->add_emote_name);
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_emoji_add_failed(state, "Not connected to the server: try again once it is back.");
        return;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_emote_upload(name, att, &result->data.prepared.bytes, &cmd);
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
    }
    if (err != ERR_OK) {
        net_command_release(&cmd);
        app_emoji_add_failed(state, "Could not upload the image (%s).", err_str(err));
        return;
    }
    app_media_track_upload(state, att);
    memcpy(state->add_emote_sha256, att->sha256, sizeof(state->add_emote_sha256));
    state->add_emote_stage = ADD_EMOTE_UPLOADING;
    state->needs_redraw = true;
}

static void app_emoji_on_prepared(AppState *state, MediaResult *result) {
    // A dialog cancelled (or restarted) meanwhile: drop it, upload nothing.
    if (!app_emoji_is_adding(state, ADD_EMOTE_CHECKING) ||
        strcmp(result->data.prepared.emote_name, state->add_emote_name) != 0) {
        return;
    }
    if (result->err != ERR_OK) {
        app_emoji_report_rejected(state, result);
        return;
    }
    app_emoji_send_emote(state, result);
}

void app_emoji_on_emote_file(AppState *state, bool has_path) {
    if (!app_emoji_is_adding(state, ADD_EMOTE_CHOOSING)) {
        return;
    }
    state->add_emote_stage = has_path ? ADD_EMOTE_CHECKING : ADD_EMOTE_NAMING;
    state->needs_redraw = true;
}

// The hub announced an emote: if it is ours, the dialog is done.
static void app_emoji_on_announced(AppState *state, const NetEvent *evt) {
    if (!app_emoji_is_adding(state, ADD_EMOTE_UPLOADING) ||
        strcmp(evt->data.emote.name, state->add_emote_name) != 0 ||
        evt->data.emote.creator_id != state->self_user_id) {
        return;
    }
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    input_edit_clear(&state->modal_inputs[0]);
    state->add_emote_stage = ADD_EMOTE_NAMING;
    app_notice(state, "Added :%s:. Use it in messages and reactions.", state->add_emote_name);
}

bool app_emoji_on_server_error(AppState *state, ErrCode code) {
    if (!app_emoji_is_adding(state, ADD_EMOTE_UPLOADING)) {
        return false;
    }
    switch (code) {
    case ERR_EMOTE_EXISTS:
        app_emoji_add_failed(state, "An emote named :%s: was just added by someone else. Pick another name.",
                             state->add_emote_name);
        return true;
    case ERR_LIMIT_REACHED:
        app_emoji_add_failed(state, "This server already has the maximum of %u emotes.", EMOTE_MAX_COUNT);
        return true;
    case ERR_RATE_LIMITED:
        app_emoji_add_failed(state, "Too many requests: wait a moment and try again.");
        return true;
    case ERR_NO_SUCH_BLOB:
    case ERR_INTEGRITY:
    case ERR_TOO_LARGE:
    case ERR_BUSY:
        app_emoji_add_failed(state, "The server refused the image (%s). Try again.", err_str(code));
        return true;
    default:
        return false;  // Not about the emote.
    }
}

bool app_emoji_on_upload_failed(AppState *state, const uint8_t *sha256, ErrCode reason) {
    if (!app_emoji_is_adding(state, ADD_EMOTE_UPLOADING) || !attachment_sha_equal(sha256, state->add_emote_sha256)) {
        return false;
    }
    app_emoji_add_failed(state, "The upload failed (%s). Try again.", err_str(reason));
    return true;
}

void app_emoji_on_media_result(AppState *state, MediaResult *result) {
    switch (result->type) {
    case MEDIA_JOB_PREPARE_EMOTE: app_emoji_on_prepared(state, result); break;
    case MEDIA_JOB_LOAD_EMOTE:
    case MEDIA_JOB_STORE_EMOTE:   app_emoji_on_decoded(state, result); break;
    case MEDIA_JOB_PREPARE_UPLOAD:
    case MEDIA_JOB_PREPARE_MEMORY:
    case MEDIA_JOB_LOAD:
    case MEDIA_JOB_STORE:
    case MEDIA_JOB_READ:
    case MEDIA_JOB_EXPORT:
    case MEDIA_JOB_PREPARE_AVATAR:
    case MEDIA_JOB_LOAD_AVATAR:
    case MEDIA_JOB_STORE_AVATAR:  break;
    }
}

void app_emoji_submit_emote_name(AppState *state, StrSlice name) {
    if (state->add_emote_stage != ADD_EMOTE_NAMING) {
        return;  // Already choosing, checking or uploading.
    }
    if (!emote_name_is_valid(name)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Use 1-32 lowercase letters, digits, '_', '+' or '-' (not a standard emoji name).");
        return;
    }
    if (emote_table_find(&state->emotes, name) >= 0) {
        snprintf(state->modal_error, sizeof(state->modal_error), "An emote with that name already exists.");
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    // The dialog stays open: the image check and the upload report here.
    state->modal_error[0] = '\0';
    memcpy(state->add_emote_name, name.ptr, name.len);  // name.len <= EMOJI_MAX_NAME_BYTES (validated).
    state->add_emote_name[name.len] = '\0';
    state->add_emote_stage = ADD_EMOTE_CHOOSING;
    app_media_pick_emote_file(state, name);
}

// ===========================================================================
// Per frame
// ===========================================================================

static void app_emoji_use(AppState *state, StrSlice name) {
    int32_t index = emote_table_find(&state->emotes, name);
    Emote *emote = (index >= 0) ? emote_table_at(&state->emotes, (size_t)index) : NULL;
    if (emote == NULL) {
        return;
    }
    emote_table_touch(&state->emotes, emote);
    if (emote->state == EMOTE_STATE_NONE) {
        app_emoji_request_load(state, emote);
    }
}

// Marks every ":name:" of a custom emote in `text` as drawn.
static void app_emoji_use_text(AppState *state, StrSlice text) {
    size_t open = SIZE_MAX;
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] != ':') {
            continue;
        }
        size_t len = (open == SIZE_MAX) ? 0 : i - open - 1u;
        if (open != SIZE_MAX && len > 0 && len <= EMOJI_MAX_NAME_BYTES &&
            emoji_name_is_valid(str_make(&text.ptr[open + 1u], len))) {
            app_emoji_use(state, str_make(&text.ptr[open + 1u], len));
            open = SIZE_MAX;  // "a:b:c" shares no colon between two names.
            continue;
        }
        open = i;
    }
}

static void app_emoji_use_reactions(AppState *state, const MessageWindow *window, const ChatMessage *msg) {
    for (uint32_t slot = 0; slot < msg->reaction_count; slot++) {
        const MsgReaction *r = mw_msg_reaction(window, msg, slot);
        if (r != NULL) {
            app_emoji_use(state, str_from_cstr(r->name));
        }
    }
}

static void app_emoji_use_visible(AppState *state, const FeedLayoutInfo *info) {
    for (size_t i = info->first; i < info->end && i < state->window.count; i++) {
        const ChatMessage *msg = &state->window.items[i];
        app_emoji_use_text(state, mw_msg_body(&state->window, msg));
        app_emoji_use_reactions(state, &state->window, msg);
    }
    if (state->thread.is_open) {
        if (!state->thread.root_is_deleted && state->thread.root_body_len > 0) {
            app_emoji_use_text(state, str_make(state->thread.root_body, state->thread.root_body_len));
        }
        for (size_t i = 0; i < state->thread.window.count; i++) {
            const ChatMessage *msg = &state->thread.window.items[i];
            app_emoji_use_text(state, mw_msg_body(&state->thread.window, msg));
            app_emoji_use_reactions(state, &state->thread.window, msg);
        }
    }
    if (state->is_picker_open && state->picker_category == EMOJI_CAT_COUNT) {
        for (size_t i = 0; i < state->emotes.count; i++) {
            app_emoji_use(state, str_from_cstr(state->emotes.items[i].name));
        }
    }
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, NULL);
    for (size_t i = 0; i < count; i++) {
        if (matches[i].is_custom) {
            app_emoji_use(state, str_from_cstr(state->emotes.items[matches[i].index].name));
        }
    }
}

void app_emoji_after_layout(AppState *state, const FeedLayoutInfo *info) {
    emote_table_begin_frame(&state->emotes);
    app_emoji_use_visible(state, info);
    if (state->needs_reaction_refresh && state->window.count > 0 && state->store != NULL) {
        // One refresh per frame however many reactions arrived meanwhile.
        state->needs_reaction_refresh = false;
        state->reaction_request_id++;
        store_request_reactions(state->store, state->reaction_request_id, state->window.channel_id,
                                mw_first_id(&state->window), mw_last_id(&state->window), state->self_user_id);
    }
    if (state->needs_thread_reaction_refresh && state->thread.is_open &&
        state->thread.window.count > 0 && state->store != NULL) {
        state->needs_thread_reaction_refresh = false;
        state->thread_reaction_request_id++;
        store_request_reactions(state->store, state->thread_reaction_request_id,
                                state->thread.channel_id, mw_first_id(&state->thread.window),
                                mw_last_id(&state->thread.window), state->self_user_id);
    }
}

uint32_t app_emoji_next_frame_ms(const AppState *state) {
    uint32_t best = UINT32_MAX;
    uint64_t now_ms = SDL_GetTicks();
    for (size_t i = 0; i < state->emotes.count; i++) {
        const Emote *e = &state->emotes.items[i];
        bool is_drawn = e->state == EMOTE_STATE_READY && e->last_used_frame == state->emotes.frame;
        if (!is_drawn || e->total_ms == 0) {
            continue;
        }
        uint32_t wait = UINT32_MAX;
        emote_frame_at(e, now_ms, &wait);
        best = (wait < best) ? wait : best;
    }
    return best;
}

// ===========================================================================
// Picker and autocomplete
// ===========================================================================

void app_emoji_open_picker_in(AppState *state, uint64_t react_message_id, bool in_thread) {
    bool is_same = state->is_picker_open && state->picker_message_id == react_message_id &&
                   state->picker_in_thread == in_thread;
    state->is_picker_open = !is_same;
    state->picker_message_id = react_message_id;
    state->picker_in_thread = in_thread;
    state->needs_redraw = true;
}

void app_emoji_open_picker(AppState *state, uint64_t react_message_id) {
    app_emoji_open_picker_in(state, react_message_id, false);
}

void app_emoji_close_picker(AppState *state) {
    state->is_picker_open = false;
    state->picker_message_id = 0;
    state->picker_in_thread = false;
    state->needs_redraw = true;
}

void app_emoji_set_picker_category(AppState *state, uint32_t category) {
    if (category <= EMOJI_CAT_COUNT) {
        state->picker_category = category;
        state->needs_redraw = true;
    }
}

// The text an item puts in the composer: the emoji itself, or ":name:" for
// a custom emote. Followed by a space so typing can go on.
static StrSlice app_emoji_item_text(const AppState *state, bool is_custom, uint32_t index, char *buf,
                                    size_t cap) {
    int n = 0;
    if (is_custom && index < state->emotes.count) {
        n = snprintf(buf, cap, ":%s: ", state->emotes.items[index].name);
    } else if (!is_custom && index < emoji_count()) {
        n = snprintf(buf, cap, "%s ", emoji_at(index)->utf8);
    }
    return (n > 0 && (size_t)n < cap) ? str_make(buf, (size_t)n) : str_make(buf, 0);
}

static StrSlice app_emoji_item_name(const AppState *state, bool is_custom, uint32_t index) {
    if (is_custom) {
        return (index < state->emotes.count) ? str_from_cstr(state->emotes.items[index].name) : str_make("", 0);
    }
    return (index < emoji_count()) ? str_from_cstr(emoji_at(index)->name) : str_make("", 0);
}

static InputEdit *app_emoji_active_composer(AppState *state) {
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

static const InputEdit *app_emoji_active_composer_const(const AppState *state) {
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

void app_emoji_pick_item(AppState *state, uint32_t item) {
    bool is_custom = (item & UI_PICK_ITEM_CUSTOM_BIT) != 0;
    uint32_t index = item & ~UI_PICK_ITEM_CUSTOM_BIT;
    if (state->picker_message_id != 0) {
        app_emoji_react_with(state, state->picker_message_id, app_emoji_item_name(state, is_custom, index));
    } else {
        char buf[EMOJI_MAX_NAME_BYTES + 8];
        InputEdit *target = (state->picker_in_thread && state->thread.is_open)
                                ? &state->thread.input
                                : &state->input;
        if (state->picker_in_thread && state->thread.is_open) {
            state->thread.has_focus = true;
        }
        input_edit_insert(target, app_emoji_item_text(state, is_custom, index, buf, sizeof(buf)));
        app_draft_save_active(state);
    }
    app_emoji_close_picker(state);
}

size_t app_emoji_suggestions(const AppState *state, EmojiMatch *out, size_t cap, size_t *out_start) {
    size_t start = 0;
    StrSlice query = {0};
    const InputEdit *edit = app_emoji_active_composer_const(state);
    bool is_open = state->modal == MODAL_NONE && !state->is_picker_open &&
                   emoji_search_active_query(input_edit_text(edit), edit->cursor, &start, &query);
    if (!is_open || query.len < EMOJI_SEARCH_MIN_QUERY || start == state->autocomplete_dismissed_at) {
        return 0;
    }
    StrSlice names[EMOTE_MAX_COUNT];
    size_t count = (state->emotes.count < EMOTE_MAX_COUNT) ? state->emotes.count : EMOTE_MAX_COUNT;
    for (size_t i = 0; i < count; i++) {
        names[i] = str_from_cstr(state->emotes.items[i].name);
    }
    if (out_start != NULL) {
        *out_start = start;
    }
    return emoji_search(query, names, count, out, cap);
}

void app_emoji_accept_suggestion(AppState *state, uint32_t index) {
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t start = 0;
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, &start);
    if (index >= count) {
        return;
    }
    char buf[EMOJI_MAX_NAME_BYTES + 8];
    StrSlice text = app_emoji_item_text(state, matches[index].is_custom, matches[index].index, buf, sizeof(buf));
    // Replaces the ":partial" typed so far in whichever composer has focus.
    InputEdit *edit = app_emoji_active_composer(state);
    input_edit_delete_range(edit, start, edit->cursor);
    input_edit_insert(edit, text);
    app_draft_save_active(state);
    state->autocomplete_index = 0;
    state->needs_redraw = true;
}

bool app_emoji_handle_key(AppState *state, SDL_Keycode key) {
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t start = 0;
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, &start);
    if (count == 0) {
        state->autocomplete_index = 0;
        return false;
    }
    uint32_t n = (uint32_t)count;
    uint32_t current = (state->autocomplete_index < n) ? state->autocomplete_index : 0u;
    switch (key) {
    case SDLK_UP:     state->autocomplete_index = (current + n - 1u) % n; break;
    case SDLK_DOWN:   state->autocomplete_index = (current + 1u) % n; break;
    case SDLK_TAB:
    case SDLK_RETURN:
    case SDLK_KP_ENTER: app_emoji_accept_suggestion(state, current); break;
    case SDLK_ESCAPE: state->autocomplete_dismissed_at = start; break;
    default:          return false;
    }
    state->needs_redraw = true;
    return true;
}
