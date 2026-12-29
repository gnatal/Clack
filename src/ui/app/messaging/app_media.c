#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/i18n.h"
#include "core/log.h"
#include "media/cache.h"
#include "ui/app/app_internal.h"

#define APP_MEDIA_IDLE_MS 30000u

typedef enum {
    APP_PICK_UPLOAD = 1,
    APP_PICK_SAVE = 2,
    APP_PICK_EMOTE = 3,
    APP_PICK_AVATAR = 4,
    APP_PICK_THEME = 5,
    APP_PICK_CAPTIONS_MODEL = 6,
} AppPickKind;

typedef struct {
    AppPickKind kind;
    uint32_t event_type;
    const AppState *owner;
    uint64_t channel_id;
    uint64_t thread_root_id;
    bool in_thread;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    char emote_name[EMOJI_MAX_NAME_BYTES + 1];
    char paths[APP_MAX_STAGED_ATTACHMENTS][MEDIA_MAX_PATH_BYTES];
    size_t path_count;
    uint32_t overflow_count;
    char overflow_name[ATTACH_MAX_NAME_BYTES + 1];
} AppPick;

static void app_media_free_texture(void *texture, void *userdata) {
    (void)userdata;
    SDL_DestroyTexture(texture);
}

static const Attachment *app_media_row_attachment(const AppState *state, uint32_t row) {
    if (row >= state->window.count) {
        return NULL;
    }
    return mw_msg_attachment(&state->window, &state->window.items[row]);
}

static const Attachment *app_media_thread_attachment(const AppState *state, uint32_t index) {
    if (!state->thread.is_open) {
        return NULL;
    }
    if (index == APP_THREAD_ROOT_MEDIA_INDEX) {
        return state->thread.root_has_attachment ? &state->thread.root_attachment : NULL;
    }
    if (index >= state->thread.window.count) {
        return NULL;
    }
    return mw_msg_attachment(&state->thread.window, &state->thread.window.items[index]);
}

static AppAttachmentTray *app_media_tray(AppState *state, bool in_thread) {
    return in_thread ? &state->thread.attachments : &state->attachments;
}

static void app_media_release_staged_slot(AppStagedAttachment *slot) {
    if (slot->preview != NULL) {
        SDL_DestroyTexture(slot->preview);
        slot->preview = NULL;
    }
    bigbuf_free(slot->bytes);
    slot->bytes = NULL;
    memset(slot, 0, sizeof(*slot));
}

void app_media_remove_staged(AppState *state, bool in_thread, uint32_t index) {
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    if (index >= tray->count) {
        return;
    }
    app_media_release_staged_slot(&tray->items[index]);
    for (size_t i = index; i + 1u < tray->count; i++) {
        tray->items[i] = tray->items[i + 1u];
    }
    tray->count--;
    memset(&tray->items[tray->count], 0, sizeof(tray->items[tray->count]));
    state->needs_redraw = true;
}

void app_media_dismiss_stage_error(AppState *state, bool in_thread) {
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    if (tray->error[0] == '\0' && tray->error_count == 0) {
        return;
    }
    tray->error[0] = '\0';
    tray->error_count = 0;
    state->needs_redraw = true;
}

void app_media_clear_staged(AppState *state, bool in_thread) {
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    for (size_t i = 0; i < tray->count; i++) {
        app_media_release_staged_slot(&tray->items[i]);
    }
    tray->count = 0;
    tray->error[0] = '\0';
    tray->error_count = 0;
    state->needs_redraw = true;
}

static void app_media_clean_name(const char *raw_name, char out[ATTACH_MAX_NAME_BYTES + 1]) {
    StrSlice raw = (raw_name != NULL && raw_name[0] != '\0') ? str_from_cstr(raw_name) : str_from_cstr("file");
    char clean[ATTACH_MAX_NAME_BYTES + 1];
    StrSlice shown = app_display_text(raw, clean, sizeof(clean));
    size_t len = utf8_floor_boundary(shown.ptr, shown.len, ATTACH_MAX_NAME_BYTES);
    if (len > 0) {
        memcpy(out, shown.ptr, len);
    }
    out[len] = '\0';
    if (out[0] == '\0') {
        snprintf(out, ATTACH_MAX_NAME_BYTES + 1u, "file");
    }
}

static void app_media_format_stage_error(const char *raw_name, ErrCode err, char *out, size_t cap) {
    char name[ATTACH_MAX_NAME_BYTES + 1];
    app_media_clean_name(raw_name, name);
    switch (err) {
    case ERR_TOO_LARGE:
        snprintf(out, cap, TR("Could not attach %s: larger than the %u MB limit."), name,
                 (unsigned)(ATTACH_MAX_BYTES / (1024u * 1024u)));
        break;
    case ERR_FRAME_EMPTY:
        snprintf(out, cap, TR("Could not attach %s: the file is empty."), name);
        break;
    case ERR_FORBIDDEN:
        snprintf(out, cap, TR("Could not attach %s: permission denied."), name);
        break;
    case ERR_NOT_FOUND:
        snprintf(out, cap, TR("Could not attach %s: the file could not be found."), name);
        break;
    case ERR_IO:
        snprintf(out, cap, TR("Could not attach %s: the file could not be read."), name);
        break;
    case ERR_OUT_OF_MEMORY:
        snprintf(out, cap, TR("Could not attach %s: not enough memory."), name);
        break;
    case ERR_LIMIT_REACHED:
        snprintf(out, cap, TR("Could not attach %s: at most %u files per message."), name,
                 (unsigned)APP_MAX_STAGED_ATTACHMENTS);
        break;
    default:
        snprintf(out, cap, TR("Could not attach %s (%s)."), name, err_str(err));
        break;
    }
}

void app_media_note_stage_error(AppState *state, bool in_thread, const char *name, ErrCode err) {
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    if (tray->error_count == 0) {
        app_media_format_stage_error(name, err, tray->error, sizeof(tray->error));
    }
    tray->error_count++;
    state->needs_redraw = true;
}

static void app_media_note_upload_error(AppState *state, const AppUpload *up, ErrCode err) {
    bool is_thread = up->parent_id != 0;
    bool matches = is_thread ? (state->thread.is_open && state->thread.channel_id == up->channel_id &&
                                state->thread.root_id == up->parent_id)
                             : (state->active_channel_id == up->channel_id);
    if (!matches) {
        return;
    }
    AppAttachmentTray *tray = app_media_tray(state, is_thread);
    if (tray->error_count == 0) {
        char name[ATTACH_MAX_NAME_BYTES + 1];
        app_media_clean_name(up->name, name);
        if (err == ERR_TOO_LARGE) {
            snprintf(tray->error, sizeof(tray->error),
                     TR("Could not upload %s: larger than the server's limit."), name);
        } else if (err == ERR_LIMIT_REACHED) {
            snprintf(tray->error, sizeof(tray->error),
                     TR("Could not upload %s: your storage quota is full."), name);
        } else if (err == ERR_NOT_CONNECTED) {
            snprintf(tray->error, sizeof(tray->error),
                     TR("Could not upload %s: not connected to the server."), name);
        } else {
            snprintf(tray->error, sizeof(tray->error), TR("Could not upload %s (%s)."), name, err_str(err));
        }
    }
    tray->error_count++;
    state->needs_redraw = true;
}

static bool app_media_ensure_worker(AppState *state) {
    if (state->media_worker != NULL) {
        return true;
    }
    if (state->media_cache == NULL) {
        return false;
    }
    return media_worker_start(state->media_cache, state->wake_fn, state->wake_userdata,
                              &state->media_worker) == ERR_OK;
}

bool app_media_submit_job(AppState *state, MediaJob *job) {
    if (!app_media_ensure_worker(state)) {
        media_job_release(job);
        return false;
    }
    ErrCode err = media_worker_submit(state->media_worker, job);
    if (err != ERR_OK) {
        media_job_release(job);
        LOG_WARN("media job dropped: %s", err_str(err));
        return false;
    }
    return true;
}

static uint32_t app_media_box_max_side(const AppState *state) {
    SDL_Window *win = SDL_GetRenderWindow(state->renderer);
    float density = SDL_GetWindowDisplayScale(win);
    if (density <= 0.0f) {
        density = SDL_GetWindowPixelDensity(win);
    }
    if (density < 1.0f) {
        density = 1.0f;
    }
    float side = (float)APP_MEDIA_BOX_MAX_POINTS * density;
    return (side >= (float)MEDIA_PLAYER_MAX_SIDE) ? MEDIA_PLAYER_MAX_SIDE : (uint32_t)side;
}

static bool app_media_request_load(AppState *state, MediaEntry *entry) {
    MediaJob job = {0};
    job.type = MEDIA_JOB_LOAD;
    memcpy(job.sha256, entry->sha256, sizeof(job.sha256));
    job.size = entry->size;
    job.kind = entry->kind;
    job.max_side = app_media_box_max_side(state);
    if (!app_media_submit_job(state, &job)) {
        return false;
    }
    entry->state = MEDIA_ENTRY_LOADING;
    return true;
}

static void app_media_request_fetch(AppState *state, MediaEntry *entry) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        entry->state = MEDIA_ENTRY_FAILED;
        entry->error = ERR_NOT_CONNECTED;
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_FETCH_BLOB;
    if (entry->e2ee.is_encrypted) {
        memcpy(cmd.data.fetch_blob.sha256, entry->e2ee.cipher_sha256,
               sizeof(cmd.data.fetch_blob.sha256));
        cmd.data.fetch_blob.size = entry->e2ee.cipher_size;
    } else {
        memcpy(cmd.data.fetch_blob.sha256, entry->sha256, sizeof(cmd.data.fetch_blob.sha256));
        cmd.data.fetch_blob.size = entry->size;
    }
    entry->state = MEDIA_ENTRY_FETCHING;
    entry->transfer_done = 0;
    entry->transfer_total = cmd.data.fetch_blob.size;
    app_send_command(state, &cmd);
}

static AppUpload *app_media_find_upload(AppState *state, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; i < APP_MAX_UPLOADS; i++) {
        AppUpload *up = &state->uploads[i];
        if (up->is_active && attachment_sha_equal(up->sha256, sha256)) {
            return up;
        }
    }
    return NULL;
}

AppUpload *app_media_track_upload(AppState *state, const Attachment *att) {
    AppUpload *slot = NULL;
    for (size_t i = 0; i < APP_MAX_UPLOADS && slot == NULL; i++) {
        slot = state->uploads[i].is_active ? NULL : &state->uploads[i];
    }
    if (slot != NULL) {
        *slot = (AppUpload){.is_active = true, .total = att->size};
        memcpy(slot->sha256, att->sha256, sizeof(slot->sha256));
        memcpy(slot->name, att->name, sizeof(slot->name));
    }
    return slot;
}

static size_t app_media_free_upload_slots(const AppState *state) {
    size_t count = 0;
    for (size_t i = 0; i < APP_MAX_UPLOADS; i++) {
        if (!state->uploads[i].is_active) {
            count++;
        }
    }
    return count;
}

static AppStagedAttachment *app_media_find_staged(AppState *state, uint32_t token, bool *out_in_thread,
                                                  uint32_t *out_index) {
    if (token == 0) {
        return NULL;
    }
    for (size_t i = 0; i < state->attachments.count; i++) {
        if (state->attachments.items[i].is_used && state->attachments.items[i].token == token) {
            *out_in_thread = false;
            *out_index = (uint32_t)i;
            return &state->attachments.items[i];
        }
    }
    for (size_t i = 0; i < state->thread.attachments.count; i++) {
        if (state->thread.attachments.items[i].is_used && state->thread.attachments.items[i].token == token) {
            *out_in_thread = true;
            *out_index = (uint32_t)i;
            return &state->thread.attachments.items[i];
        }
    }
    return NULL;
}

static SDL_Texture *app_media_make_texture(AppState *state, const MediaImage *img) {
    SDL_Texture *tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                         (int)img->width, (int)img->height);
    if (tex == NULL || !SDL_UpdateTexture(tex, NULL, img->pixels, (int)(img->width * 4u))) {
        SDL_DestroyTexture(tex);
        return NULL;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    return tex;
}

static void app_media_on_prepared_staged(AppState *state, MediaResult *result) {
    bool in_thread = false;
    uint32_t idx = 0;
    AppStagedAttachment *slot =
        app_media_find_staged(state, result->data.prepared.stage_token, &in_thread, &idx);
    if (slot == NULL) {
        return;
    }
    bool still_valid = in_thread ? (state->thread.is_open && slot->channel_id == state->thread.channel_id &&
                                    slot->parent_id == state->thread.root_id)
                                 : (slot->channel_id == state->active_channel_id);
    if (result->err != ERR_OK) {
        char failed_name[ATTACH_MAX_NAME_BYTES + 1];
        memcpy(failed_name, slot->display_name, sizeof(failed_name));
        app_media_remove_staged(state, in_thread, idx);
        if (still_valid) {
            app_media_note_stage_error(state, in_thread, failed_name, result->err);
        }
        return;
    }
    if (!still_valid) {
        app_media_remove_staged(state, in_thread, idx);
        return;
    }
    slot->attachment = result->data.prepared.attachment;
    slot->bytes = result->data.prepared.bytes;
    result->data.prepared.bytes = NULL;
    memcpy(slot->display_name, slot->attachment.name, sizeof(slot->display_name));
    if (result->data.prepared.has_preview) {
        slot->preview = app_media_make_texture(state, &result->data.prepared.preview);
        if (slot->preview != NULL) {
            slot->preview_w = result->data.prepared.preview.width;
            slot->preview_h = result->data.prepared.preview.height;
        }
    }
    slot->is_ready = true;
}

static bool app_media_send_one_staged(AppState *state, const DirChannel *channel, uint64_t parent_id,
                                      bool broadcast, StrSlice msg_text, AppStagedAttachment *slot,
                                      uint8_t *env) {
    const Attachment *att = &slot->attachment;
    if (!att->e2ee.is_encrypted) {
        LOG_WARN("refusing to send an unencrypted attachment");
        return false;
    }
    size_t env_len = 0;
    ErrCode err = (channel->dm_peer_id != 0)
                      ? app_e2ee_seal_attachment(state, channel, parent_id, broadcast, msg_text,
                                                 att, env, SK_MAX_ENVELOPE_BYTES, &env_len)
                      : app_group_seal_attachment(state, channel, parent_id, broadcast, msg_text,
                                                  att, env, SK_MAX_ENVELOPE_BYTES, &env_len);
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_e2ee_upload_ex(channel->id, parent_id, broadcast,
                                              att->e2ee.cipher_sha256, att->e2ee.cipher_size,
                                              bytes_make(env, env_len), &slot->bytes, &cmd);
    }
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
    }
    if (err != ERR_OK) {
        net_command_release(&cmd);
        LOG_WARN("could not send an attachment: %s", err_str(err));
        return false;
    }
    Attachment tracked = *att;
    memcpy(tracked.sha256, att->e2ee.cipher_sha256, ATTACH_SHA256_BYTES);
    tracked.size = att->e2ee.cipher_size;
    AppUpload *up = app_media_track_upload(state, &tracked);
    if (up != NULL) {
        up->channel_id = channel->id;
        up->parent_id = parent_id;
    }
    if (slot->preview != NULL) {
        SDL_DestroyTexture(slot->preview);
        slot->preview = NULL;
    }
    bigbuf_free(slot->bytes);
    slot->bytes = NULL;
    return true;
}

bool app_media_send_staged(AppState *state, const DirChannel *channel, uint64_t parent_id,
                           bool broadcast, StrSlice text, bool in_thread) {
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    if (tray->count == 0 || channel == NULL) {
        return false;
    }
    for (size_t i = 0; i < tray->count; i++) {
        if (!tray->items[i].is_ready || tray->items[i].bytes == NULL) {
            return false;
        }
    }
    if (state->conn_status != CONN_STATUS_ONLINE || app_media_free_upload_slots(state) < tray->count) {
        return false;
    }
    uint8_t *env = malloc(SK_MAX_ENVELOPE_BYTES);
    if (env == NULL) {
        return false;
    }
    size_t sent_count = 0;
    for (size_t i = 0; i < tray->count; i++) {
        StrSlice msg_text = (i == 0) ? text : str_make("", 0);
        if (!app_media_send_one_staged(state, channel, parent_id, broadcast, msg_text, &tray->items[i], env)) {
            break;
        }
        sent_count++;
    }
    free(env);
    if (sent_count == 0) {
        return false;
    }
    size_t remaining = tray->count - sent_count;
    for (size_t i = 0; i < remaining; i++) {
        tray->items[i] = tray->items[sent_count + i];
    }
    for (size_t i = remaining; i < tray->count; i++) {
        memset(&tray->items[i], 0, sizeof(tray->items[i]));
    }
    tray->count = remaining;
    tray->error[0] = '\0';
    tray->error_count = 0;
    state->needs_redraw = true;
    return true;
}

static void app_media_on_full_size(AppState *state, const MediaResult *result) {
    AppViewer *v = &state->viewer;
    bool is_wanted = v->is_open && v->is_loading && attachment_sha_equal(v->attachment.sha256, result->sha256);
    if (!is_wanted) {
        return;
    }
    v->is_loading = false;
    if (result->err != ERR_OK || !result->data.loaded.has_image) {
        return;
    }
    SDL_DestroyTexture(v->texture);
    v->texture = app_media_make_texture(state, &result->data.loaded.image);
    v->tex_width = (v->texture != NULL) ? result->data.loaded.image.width : 0u;
    v->tex_height = (v->texture != NULL) ? result->data.loaded.image.height : 0u;
}

static void app_media_on_loaded(AppState *state, MediaResult *result) {
    if (result->is_full_size) {
        app_media_on_full_size(state, result);
        return;
    }
    MediaEntry *entry = media_table_find(&state->media, result->sha256);
    if (entry == NULL) {
        return;
    }
    if (result->err == ERR_NOT_FOUND && result->type == MEDIA_JOB_LOAD) {
        app_media_request_fetch(state, entry);
        return;
    }
    if (result->err != ERR_OK) {
        entry->state = MEDIA_ENTRY_FAILED;
        entry->error = result->err;
        return;
    }
    entry->state = MEDIA_ENTRY_READY;
    if (!result->data.loaded.has_image) {
        return;
    }
    const MediaImage *img = &result->data.loaded.image;
    SDL_Texture *tex = app_media_make_texture(state, img);
    if (tex == NULL) {
        entry->state = MEDIA_ENTRY_FAILED;
        entry->error = ERR_OUT_OF_MEMORY;
        return;
    }
    media_table_set_texture(&state->media, entry, tex, img->width, img->height);
}

static void app_media_on_read(AppState *state, MediaResult *result) {
    if (app_prod_b_on_media_read(state, result)) {
        return;
    }
    AppPlayback *pb = &state->playback;
    bool is_wanted = pb->is_active && pb->is_loading && attachment_sha_equal(pb->sha256, result->sha256);
    if (!is_wanted) {
        return;
    }
    pb->is_loading = false;
    ErrCode err = result->err;
    if (err == ERR_OK) {
        err = media_player_open(&result->data.read.bytes, result->data.read.len, pb->max_side, false,
                                &pb->player);
    }
    if (err != ERR_OK) {
        pb->is_active = false;
    }
}

static void app_media_apply_result(AppState *state, MediaResult *result) {
    switch (result->type) {
    case MEDIA_JOB_PREPARE_UPLOAD:
        if (state->preparing_uploads > 0) {
            state->preparing_uploads--;
        }
        app_media_on_prepared_staged(state, result);
        break;
    case MEDIA_JOB_PREPARE_MEMORY:
        app_prod_b_on_media_prepared(state, result);
        break;
    case MEDIA_JOB_LOAD:
    case MEDIA_JOB_STORE:  app_media_on_loaded(state, result); break;
    case MEDIA_JOB_READ:   app_media_on_read(state, result); break;
    case MEDIA_JOB_EXPORT:
        if (result->err != ERR_OK) {
            LOG_WARN("could not save a file: %s", err_str(result->err));
        }
        break;
    case MEDIA_JOB_PREPARE_EMOTE:
    case MEDIA_JOB_LOAD_EMOTE:
    case MEDIA_JOB_STORE_EMOTE:
        app_emoji_on_media_result(state, result);
        break;
    case MEDIA_JOB_OPEN_AVATAR:
    case MEDIA_JOB_PREPARE_AVATAR:
    case MEDIA_JOB_LOAD_AVATAR:
    case MEDIA_JOB_STORE_AVATAR:
        app_profile_on_media_result(state, result);
        break;
    }
}

static void app_media_stop_playback(AppState *state) {
    AppPlayback *pb = &state->playback;
    media_player_close(&pb->player);
    SDL_DestroyTexture(pb->texture);
    pb->texture = NULL;
    memset(pb, 0, sizeof(*pb));
}

static void app_media_upload_frame(AppState *state, const MediaPlayerStatus *status) {
    AppPlayback *pb = &state->playback;
    const MediaVideoFrame *f = &status->frame;
    float tw = 0.0f;
    float th = 0.0f;
    if (pb->texture != NULL) {
        SDL_GetTextureSize(pb->texture, &tw, &th);
    }
    if (pb->texture == NULL || (uint32_t)tw != f->width || (uint32_t)th != f->height) {
        SDL_DestroyTexture(pb->texture);
        pb->texture = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING,
                                        (int)f->width, (int)f->height);
    }
    if (pb->texture != NULL) {
        SDL_UpdateYUVTexture(pb->texture, NULL, f->planes[0], f->pitches[0], f->planes[1], f->pitches[1],
                             f->planes[2], f->pitches[2]);
    }
}

static void app_media_tick_playback(AppState *state) {
    AppPlayback *pb = &state->playback;
    if (pb->player == NULL) {
        return;
    }
    MediaPlayerStatus status = media_player_update(pb->player);
    if (status.has_new_frame) {
        app_media_upload_frame(state, &status);
    }
    if (status.state == MEDIA_PLAYER_FAILED && pb->status.state != MEDIA_PLAYER_FAILED) {
        LOG_WARN("could not play a file: %s", err_str(status.error));
    }
    bool has_changed = status.has_new_frame || status.state != pb->status.state ||
                       status.position_ms / 250u != pb->status.position_ms / 250u ||
                       status.is_paused != pb->status.is_paused;
    pb->status = status;
    state->needs_redraw |= has_changed;
    if (status.state == MEDIA_PLAYER_ENDED || status.state == MEDIA_PLAYER_FAILED) {
        media_player_close(&pb->player);
    }
}

void app_media_on_channel_switch(AppState *state) {
    app_media_close_viewer(state);
    app_media_stop_playback(state);
    state->needs_redraw = true;
}

bool app_media_is_animating(const AppState *state) {
    const AppPlayback *pb = &state->playback;
    bool is_playing = pb->player != NULL && !pb->status.is_paused &&
                      (pb->status.state == MEDIA_PLAYER_PLAYING || pb->status.state == MEDIA_PLAYER_LOADING);
    return is_playing || pb->is_loading;
}

static void app_media_toggle_attachment(AppState *state, const Attachment *att) {
    if (att == NULL || (att->kind != ATTACH_KIND_AUDIO && att->kind != ATTACH_KIND_VIDEO)) {
        return;
    }
    AppPlayback *pb = &state->playback;
    bool is_current = pb->is_active && attachment_sha_equal(pb->sha256, att->sha256);
    if (is_current && (pb->player != NULL || pb->is_loading)) {
        media_player_toggle_pause(pb->player);
        return;
    }
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    if (entry == NULL || entry->state != MEDIA_ENTRY_READY) {
        return;
    }
    app_media_stop_playback(state);
    MediaJob job = {0};
    job.type = MEDIA_JOB_READ;
    memcpy(job.sha256, att->sha256, sizeof(job.sha256));
    job.size = att->size;
    if (app_media_submit_job(state, &job)) {
        pb->is_active = true;
        pb->is_loading = true;
        memcpy(pb->sha256, att->sha256, sizeof(pb->sha256));
        pb->max_side = state->viewer.is_open ? MEDIA_PLAYER_MAX_SIDE : app_media_box_max_side(state);
    }
}

void app_media_toggle_play(AppState *state, uint32_t row) {
    app_media_toggle_attachment(state, app_media_row_attachment(state, row));
}

void app_media_thread_toggle_play(AppState *state, uint32_t index) {
    app_media_toggle_attachment(state, app_media_thread_attachment(state, index));
}

static void app_media_scrub_attachment(AppState *state, const Attachment *att, float fraction) {
    AppPlayback *pb = &state->playback;
    if (att == NULL || pb->player == NULL || !attachment_sha_equal(pb->sha256, att->sha256)) {
        app_media_toggle_attachment(state, att);
        return;
    }
    uint32_t duration = (pb->status.duration_ms > 0) ? pb->status.duration_ms : att->duration_ms;
    if (fraction < 0.0f) {
        fraction = 0.0f;
    }
    if (fraction > 1.0f) {
        fraction = 1.0f;
    }
    media_player_seek(pb->player, (uint32_t)((float)duration * fraction));
    state->needs_redraw = true;
}

void app_media_scrub(AppState *state, uint32_t row, float fraction) {
    app_media_scrub_attachment(state, app_media_row_attachment(state, row), fraction);
}

void app_media_thread_scrub(AppState *state, uint32_t index, float fraction) {
    app_media_scrub_attachment(state, app_media_thread_attachment(state, index), fraction);
}

static void app_media_open_viewer_attachment(AppState *state, const Attachment *att) {
    if (att == NULL || (att->kind != ATTACH_KIND_IMAGE && att->kind != ATTACH_KIND_VIDEO)) {
        return;
    }
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    if (entry == NULL || entry->state != MEDIA_ENTRY_READY) {
        return;
    }
    app_media_close_viewer(state);
    AppViewer *v = &state->viewer;
    v->is_open = true;
    v->attachment = *att;
    state->needs_redraw = true;
    if (att->kind == ATTACH_KIND_VIDEO) {
        AppPlayback *pb = &state->playback;
        bool is_current = pb->is_active && attachment_sha_equal(pb->sha256, att->sha256);
        if (!is_current) {
            app_media_toggle_attachment(state, &v->attachment);
        }
        return;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_LOAD;
    memcpy(job.sha256, att->sha256, sizeof(job.sha256));
    job.size = att->size;
    job.kind = att->kind;
    job.max_side = MEDIA_MAX_THUMB_SIDE;
    job.is_full_size = true;
    v->is_loading = app_media_submit_job(state, &job);
}

void app_media_open_viewer(AppState *state, uint32_t row) {
    app_media_open_viewer_attachment(state, app_media_row_attachment(state, row));
}

void app_media_thread_open_viewer(AppState *state, uint32_t index) {
    app_media_open_viewer_attachment(state, app_media_thread_attachment(state, index));
}

void app_media_close_viewer(AppState *state) {
    AppViewer *v = &state->viewer;
    if (!v->is_open) {
        return;
    }
    if (v->did_set_fullscreen) {
        SDL_SetWindowFullscreen(SDL_GetRenderWindow(state->renderer), false);
    }
    SDL_DestroyTexture(v->texture);
    v->texture = NULL;
    memset(v, 0, sizeof(*v));
    state->needs_redraw = true;
}

void app_media_viewer_toggle_play(AppState *state) {
    if (state->viewer.is_open) {
        app_media_toggle_attachment(state, &state->viewer.attachment);
        state->needs_redraw = true;
    }
}

void app_media_viewer_scrub(AppState *state, float fraction) {
    if (state->viewer.is_open) {
        app_media_scrub_attachment(state, &state->viewer.attachment, fraction);
    }
}

void app_media_viewer_seek_by(AppState *state, int32_t delta_ms) {
    AppPlayback *pb = &state->playback;
    bool is_current = state->viewer.is_open && pb->player != NULL &&
                      attachment_sha_equal(pb->sha256, state->viewer.attachment.sha256);
    if (!is_current) {
        return;
    }
    int64_t target = (int64_t)pb->status.position_ms + delta_ms;
    int64_t duration = (int64_t)pb->status.duration_ms;
    if (duration > 0 && target > duration) {
        target = duration;
    }
    media_player_seek(pb->player, (target < 0) ? 0u : (uint32_t)target);
    state->needs_redraw = true;
}

void app_media_viewer_toggle_fullscreen(AppState *state) {
    AppViewer *v = &state->viewer;
    if (!v->is_open) {
        return;
    }
    SDL_Window *window = SDL_GetRenderWindow(state->renderer);
    bool is_fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    if (SDL_SetWindowFullscreen(window, !is_fullscreen)) {
        v->did_set_fullscreen = !is_fullscreen;
    }
    state->needs_redraw = true;
}

static void SDLCALL app_media_dialog_done(void *userdata, const char *const *filelist, int filter) {
    (void)filter;
    AppPick *pick = userdata;
    if (filelist != NULL) {
        for (size_t i = 0; filelist[i] != NULL; i++) {
            if (pick->path_count >= APP_MAX_STAGED_ATTACHMENTS) {
                if (pick->overflow_count == 0) {
                    Attachment tmp = {0};
                    attachment_set_name_from_path(&tmp, str_from_cstr(filelist[i]));
                    memcpy(pick->overflow_name, tmp.name, sizeof(pick->overflow_name));
                }
                pick->overflow_count++;
                continue;
            }
            int n = snprintf(pick->paths[pick->path_count], sizeof(pick->paths[pick->path_count]), "%s",
                             filelist[i]);
            if (n > 0 && (size_t)n < sizeof(pick->paths[pick->path_count])) {
                pick->path_count++;
            }
        }
    }
    SDL_Event event = {0};
    event.type = pick->event_type;
    event.user.code = (Sint32)pick->kind;
    event.user.data1 = pick;
    if (!SDL_PushEvent(&event)) {
        free(pick);
    }
}

static AppPick *app_media_new_pick(const AppState *state, AppPickKind kind) {
    AppPick *pick = calloc(1, sizeof(*pick));
    if (pick != NULL) {
        pick->kind = kind;
        pick->event_type = state->media_event_type;
        pick->owner = state;
    }
    return pick;
}

void app_media_pick_file_in(AppState *state, bool in_thread) {
    if (!in_thread && state->editing_message_id != 0) {
        return;
    }
    if (in_thread && (!state->thread.is_open || state->thread.root_id == 0)) {
        return;
    }
    uint64_t channel_id = in_thread ? state->thread.channel_id : state->active_channel_id;
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    AppPick *pick = (channel != NULL) ? app_media_new_pick(state, APP_PICK_UPLOAD) : NULL;
    if (pick == NULL) {
        return;
    }
    pick->channel_id = channel->id;
    pick->in_thread = in_thread;
    pick->thread_root_id = in_thread ? state->thread.root_id : 0u;
    SDL_ShowOpenFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), NULL, 0, NULL,
                           true);
}

void app_media_pick_emote_file(AppState *state, StrSlice name) {
    if (name.len == 0 || name.len > EMOJI_MAX_NAME_BYTES) {
        return;
    }
    AppPick *pick = app_media_new_pick(state, APP_PICK_EMOTE);
    if (pick == NULL) {
        return;
    }
    memcpy(pick->emote_name, name.ptr, name.len);
    static const SDL_DialogFileFilter filters[] = {{"Images", "png;apng;jpg;jpeg;gif;webp"}};
    SDL_ShowOpenFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), filters, 1, NULL,
                           false);
}

void app_media_pick_avatar_file(AppState *state) {
    AppPick *pick = app_media_new_pick(state, APP_PICK_AVATAR);
    if (pick == NULL) {
        app_profile_on_avatar_file(state, false, NULL);
        return;
    }
    static const SDL_DialogFileFilter filters[] = {{"Images", "png;jpg;jpeg;gif;webp;heic"}};
    SDL_ShowOpenFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), filters, 1, NULL,
                           false);
}

void app_media_pick_theme_file(AppState *state) {
    AppPick *pick = app_media_new_pick(state, APP_PICK_THEME);
    if (pick == NULL) {
        return;
    }
    static const SDL_DialogFileFilter filters[] = {{"VS Code Theme JSON", "json"}};
    SDL_ShowOpenFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), filters, 1, NULL,
                           false);
}

void app_media_pick_captions_model(AppState *state) {
    AppPick *pick = app_media_new_pick(state, APP_PICK_CAPTIONS_MODEL);
    if (pick == NULL) {
        return;
    }
    static const SDL_DialogFileFilter filters[] = {{"Whisper model (ggml)", "bin"}};
    SDL_ShowOpenFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), filters, 1, NULL,
                           false);
}

static void app_media_prepare_emote(AppState *state, const AppPick *pick) {
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_EMOTE;
    memcpy(job.emote_name, pick->emote_name, sizeof(job.emote_name));
    memcpy(job.path, pick->paths[0], sizeof(job.path));
    app_media_submit_job(state, &job);
}

void app_media_stage_path(AppState *state, bool in_thread, const char *path) {
    if (path == NULL) {
        return;
    }
    if (!in_thread && state->editing_message_id != 0) {
        return;
    }
    uint64_t channel_id = in_thread ? state->thread.channel_id : state->active_channel_id;
    uint64_t parent_id = in_thread ? state->thread.root_id : 0u;
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL || (in_thread && (!state->thread.is_open || parent_id == 0))) {
        return;
    }
    Attachment tmp = {0};
    attachment_set_name_from_path(&tmp, str_from_cstr(path));
    AppAttachmentTray *tray = app_media_tray(state, in_thread);
    if (tray->count >= APP_MAX_STAGED_ATTACHMENTS) {
        app_media_note_stage_error(state, in_thread, tmp.name, ERR_LIMIT_REACHED);
        return;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_UPLOAD;
    job.channel_id = channel_id;
    job.encrypt_e2ee = true;
    int n = snprintf(job.path, sizeof(job.path), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(job.path)) {
        app_media_note_stage_error(state, in_thread, tmp.name, ERR_IO);
        return;
    }
    state->next_stage_token++;
    if (state->next_stage_token == 0) {
        state->next_stage_token = 1u;
    }
    uint32_t token = state->next_stage_token;
    job.stage_token = token;
    if (!app_media_submit_job(state, &job)) {
        app_media_note_stage_error(state, in_thread, tmp.name, ERR_BUSY);
        return;
    }
    AppStagedAttachment *slot = &tray->items[tray->count++];
    memset(slot, 0, sizeof(*slot));
    slot->is_used = true;
    slot->token = token;
    slot->channel_id = channel_id;
    slot->parent_id = parent_id;
    memcpy(slot->display_name, tmp.name, sizeof(slot->display_name));
    state->preparing_uploads++;
    state->needs_redraw = true;
}

void app_media_attach_path(AppState *state, const char *path) {
    bool in_thread = state->thread.is_open && state->thread.has_focus;
    app_media_stage_path(state, in_thread, path);
}

static void app_media_save_attachment(AppState *state, const Attachment *att) {
    const MediaEntry *entry = (att != NULL) ? media_table_find_const(&state->media, att->sha256) : NULL;
    if (att == NULL) {
        return;
    }
    if (entry == NULL || (entry->state != MEDIA_ENTRY_READY && entry->state != MEDIA_ENTRY_NONE)) {
        return;
    }
    AppPick *pick = app_media_new_pick(state, APP_PICK_SAVE);
    if (pick == NULL) {
        return;
    }
    memcpy(pick->sha256, att->sha256, sizeof(pick->sha256));
    SDL_ShowSaveFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), NULL, 0,
                           att->name);
}

void app_media_save(AppState *state, uint32_t row) {
    app_media_save_attachment(state, app_media_row_attachment(state, row));
}

void app_media_thread_save(AppState *state, uint32_t index) {
    app_media_save_attachment(state, app_media_thread_attachment(state, index));
}

void app_media_viewer_save(AppState *state) {
    if (state->viewer.is_open) {
        app_media_save_attachment(state, &state->viewer.attachment);
    }
}

bool app_media_event_is_for(const AppState *state, const SDL_Event *event) {
    const AppPick *pick = event->user.data1;
    return pick != NULL && pick->owner == state;
}

void app_media_drop_user_event(const SDL_Event *event) {
    free(event->user.data1);
}

void app_media_on_user_event(AppState *state, const SDL_Event *event) {
    AppPick *pick = event->user.data1;
    if (pick == NULL) {
        return;
    }
    bool has_path = pick->path_count > 0;
    if (has_path && pick->kind == APP_PICK_UPLOAD) {
        bool target_ok = pick->in_thread
                             ? (state->thread.is_open && state->thread.channel_id == pick->channel_id &&
                                state->thread.root_id == pick->thread_root_id)
                             : (state->active_channel_id == pick->channel_id);
        if (target_ok) {
            for (size_t i = 0; i < pick->path_count; i++) {
                app_media_stage_path(state, pick->in_thread, pick->paths[i]);
            }
            for (uint32_t i = 0; i < pick->overflow_count; i++) {
                app_media_note_stage_error(state, pick->in_thread, pick->overflow_name, ERR_LIMIT_REACHED);
            }
        }
    } else if (pick->kind == APP_PICK_EMOTE) {
        app_emoji_on_emote_file(state, has_path);
        if (has_path && state->modal == MODAL_ADD_EMOTE && state->add_emote_stage == ADD_EMOTE_CHECKING) {
            app_media_prepare_emote(state, pick);
        }
    } else if (pick->kind == APP_PICK_AVATAR) {
        app_profile_on_avatar_file(state, has_path, has_path ? pick->paths[0] : NULL);
    } else if (pick->kind == APP_PICK_THEME) {
        if (has_path) {
            app_prefs_import_theme_file(state, pick->paths[0]);
        }
    } else if (has_path && pick->kind == APP_PICK_CAPTIONS_MODEL) {
        app_captions_set_model(state, pick->paths[0]);
    } else if (has_path && pick->kind == APP_PICK_SAVE) {
        MediaJob job = {0};
        job.type = MEDIA_JOB_EXPORT;
        memcpy(job.sha256, pick->sha256, sizeof(job.sha256));
        memcpy(job.path, pick->paths[0], sizeof(job.path));
        app_media_submit_job(state, &job);
    }
    free(pick);
}

static void app_media_on_progress(AppState *state, const NetEvent *evt) {
    if (evt->data.progress.is_upload) {
        AppUpload *up = app_media_find_upload(state, evt->data.progress.sha256);
        if (up != NULL) {
            up->done = evt->data.progress.done;
            up->total = evt->data.progress.total;
        }
        return;
    }
    MediaEntry *entry = media_table_find(&state->media, evt->data.progress.sha256);
    if (entry == NULL) {
        entry = media_table_find_by_cipher(&state->media, evt->data.progress.sha256);
    }
    if (entry != NULL && entry->state == MEDIA_ENTRY_FETCHING) {
        entry->transfer_done = evt->data.progress.done;
        entry->transfer_total = evt->data.progress.total;
    }
}

static void app_media_on_fetched(AppState *state, NetEvent *evt) {
    MediaEntry *entry = media_table_find(&state->media, evt->data.blob.sha256);
    if (entry == NULL) {
        entry = media_table_find_by_cipher(&state->media, evt->data.blob.sha256);
    }
    uint64_t expected_size = (entry != NULL && entry->e2ee.is_encrypted) ? entry->e2ee.cipher_size
                                                                          : ((entry != NULL) ? entry->size : 0u);
    if (entry == NULL || entry->state != MEDIA_ENTRY_FETCHING || evt->data.blob.size != expected_size) {
        return;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_STORE;
    memcpy(job.sha256, entry->sha256, sizeof(job.sha256));
    job.size = entry->size;
    job.kind = entry->kind;
    job.e2ee = entry->e2ee;
    job.max_side = app_media_box_max_side(state);
    job.bytes = evt->data.blob.bytes;
    evt->data.blob.bytes = NULL;
    if (app_media_submit_job(state, &job)) {
        entry->state = MEDIA_ENTRY_LOADING;
    } else {
        entry->state = MEDIA_ENTRY_NONE;
    }
}

void app_media_on_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_TRANSFER_PROGRESS: app_media_on_progress(state, evt); break;
    case NET_EVT_BLOB_FETCHED:      app_media_on_fetched(state, evt); break;
    case NET_EVT_UPLOAD_DONE:
    case NET_EVT_UPLOAD_FAILED: {
        AppUpload *up = app_media_find_upload(state, evt->data.transfer.sha256);
        if (evt->type == NET_EVT_UPLOAD_FAILED &&
            !app_emoji_on_upload_failed(state, evt->data.transfer.sha256, evt->data.transfer.reason)) {
            LOG_WARN("an upload failed: %s", err_str(evt->data.transfer.reason));
            if (up != NULL) {
                app_media_note_upload_error(state, up, evt->data.transfer.reason);
            }
        }
        if (up != NULL) {
            memset(up, 0, sizeof(*up));
        }
        break;
    }
    case NET_EVT_BLOB_FAILED: {
        MediaEntry *entry = media_table_find(&state->media, evt->data.transfer.sha256);
        if (entry == NULL) {
            entry = media_table_find_by_cipher(&state->media, evt->data.transfer.sha256);
        }
        if (entry != NULL && entry->state == MEDIA_ENTRY_FETCHING) {
            entry->state = MEDIA_ENTRY_FAILED;
            entry->error = evt->data.transfer.reason;
        }
        break;
    }
    default:
        break;
    }
}

void app_media_on_connection_change(AppState *state, bool is_online) {
    for (size_t i = 0; state->media.entries != NULL && i < MEDIA_TABLE_CAPACITY; i++) {
        MediaEntry *entry = &state->media.entries[i];
        bool was_offline = entry->state == MEDIA_ENTRY_FAILED && entry->error == ERR_NOT_CONNECTED;
        if ((is_online && was_offline) || (!is_online && entry->state == MEDIA_ENTRY_FETCHING)) {
            entry->state = MEDIA_ENTRY_NONE;
        }
    }
    if (!is_online) {
        memset(state->uploads, 0, sizeof(state->uploads));
    }
}

static void app_media_touch_attachment(AppState *state, const Attachment *att, uint64_t now_ms) {
    MediaEntry *entry = (att != NULL) ? media_table_get(&state->media, att) : NULL;
    if (entry == NULL) {
        return;
    }
    media_table_touch(&state->media, entry, now_ms);
    if (entry->state == MEDIA_ENTRY_NONE) {
        app_media_request_load(state, entry);
    }
}

void app_media_after_layout(AppState *state, const FeedLayoutInfo *info) {
    media_table_begin_frame(&state->media);
    uint64_t now_ms = SDL_GetTicks();
    for (size_t i = info->first; i < info->end && i < state->window.count; i++) {
        const ChatMessage *msg = &state->window.items[i];
        const Attachment *att = mw_msg_attachment(&state->window, msg);
        if (att != NULL) {
            app_media_touch_attachment(state, att, now_ms);
            SnippetMeta meta = {0};
            if (snippet_parse_caption(mw_msg_body(&state->window, msg), &meta)) {
                const MediaEntry *me = media_table_find(&state->media, att->sha256);
                if (me != NULL && me->state == MEDIA_ENTRY_READY) {
                    app_prod_snippet_request_load(state, att->sha256, att->size);
                }
            }
        }
    }
    if (state->thread.is_open) {
        if (state->thread.root_has_attachment) {
            app_media_touch_attachment(state, &state->thread.root_attachment, now_ms);
        }
        for (size_t i = 0; i < state->thread.window.count; i++) {
            const Attachment *att = mw_msg_attachment(&state->thread.window, &state->thread.window.items[i]);
            if (att != NULL) {
                app_media_touch_attachment(state, att, now_ms);
            }
        }
    }
    if (state->viewer.is_open) {
        app_media_touch_attachment(state, &state->viewer.attachment, now_ms);
    }
}

void app_media_drain(AppState *state) {
    MediaResult result = {0};
    uint32_t handled = 0;
    while (handled < APP_MAX_EVENTS_PER_DRAIN && media_worker_poll(state->media_worker, &result)) {
        app_media_apply_result(state, &result);
        media_result_release(&result);
        state->needs_redraw = true;
        handled++;
    }
    state->has_backlog |= handled == APP_MAX_EVENTS_PER_DRAIN;
    app_media_tick_playback(state);
    media_table_trim(&state->media, SDL_GetTicks(), APP_MEDIA_IDLE_MS);
}

ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata) {
    char dir[APP_MAX_PATH_BYTES + 8];
    int n = snprintf(dir, sizeof(dir), "%s-media", state->config.db_path);
    if (n <= 0 || (size_t)n >= sizeof(dir)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (state->media_event_type == 0) {
        state->media_event_type = SDL_RegisterEvents(1);
    }
    if (state->media_event_type == 0) {
        return ERR_IO;
    }
    ErrCode err = media_table_init(&state->media, MEDIA_TABLE_BUDGET_BYTES, app_media_free_texture, NULL);
    if (err == ERR_OK) {
        err = media_cache_open(dir, &state->media_cache);
        if (err == ERR_OK && state->config.cache_max_mb > 0) {
            media_cache_set_max_bytes(state->media_cache,
                                      (uint64_t)state->config.cache_max_mb * 1024ull * 1024ull);
        }
    }
    (void)wake_fn;
    (void)wake_userdata;
    if (err == ERR_OK) {
        LOG_INFO("media cache: %s", dir);
    }
    return err;
}

void app_media_shutdown(AppState *state) {
    app_media_clear_staged(state, false);
    app_media_clear_staged(state, true);
    app_media_close_viewer(state);
    app_media_stop_playback(state);
    media_worker_stop(&state->media_worker);
    media_cache_close(&state->media_cache);
    media_table_destroy(&state->media);
}
