#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "platform/plat_time.h"
#include "ui/app/app_internal.h"

#define APP_PROFILE_MAX_MEMBER_AVATARS 200u

static void app_profile_free_texture(void *texture, void *userdata) {
    (void)userdata;
    SDL_DestroyTexture(texture);
}

ErrCode app_profile_init(AppState *state) {
    return avatar_table_init(&state->avatars, app_profile_free_texture, NULL);
}

void app_profile_shutdown(AppState *state) {
    app_profile_discard_edit(state);
    avatar_table_destroy(&state->avatars);
}

static void app_profile_store(AppState *state, const NetEvent *evt) {
    DbProfile *row = calloc(1, sizeof(*row));
    if (row == NULL) {
        return;
    }
    row->user_id = evt->data.profile.user_id;
    row->revision = evt->data.profile.revision;
    memcpy(row->display_name, evt->data.profile.display_name, sizeof(row->display_name));
    memcpy(row->status, evt->data.profile.status, sizeof(row->status));
    memcpy(row->bio, evt->data.profile.bio, sizeof(row->bio));
    row->avatar = evt->data.profile.avatar;
    ErrCode err = store_set_profile(state->store, row);
    free(row);
    row = NULL;
    if (err != ERR_OK) {
        LOG_ERROR("could not queue a profile write: %s", err_str(err));
    }
}

void app_profile_on_net_event(AppState *state, const NetEvent *evt) {
    if (evt->type != NET_EVT_PROFILE) {
        return;
    }
    DirProfile profile = {
        .user_id = evt->data.profile.user_id,
        .revision = evt->data.profile.revision,
        .display_name = str_from_cstr(evt->data.profile.display_name),
        .status = str_from_cstr(evt->data.profile.status),
        .bio = str_from_cstr(evt->data.profile.bio),
        .avatar = evt->data.profile.avatar,
        .extras = &evt->data.profile.extras,
    };
    uint32_t change = DIR_PROFILE_UNCHANGED;
    ErrCode err = dir_set_profile(&state->dir, &profile, &change);
    if (err != ERR_OK && err != ERR_NOT_FOUND) {
        LOG_WARN("ignoring a profile: %s", err_str(err));
        return;
    }
    app_profile_store(state, evt);
    if ((change & DIR_PROFILE_AVATAR_CHANGED) != 0) {
        LOG_INFO("user %llu changed avatar", (unsigned long long)profile.user_id);
    }
}

static void app_profile_request_fetch(AppState *state, AvatarEntry *entry) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        entry->state = AVATAR_STATE_FAILED;
        entry->error = ERR_NOT_CONNECTED;
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_FETCH_BLOB;
    memcpy(cmd.data.fetch_blob.sha256, entry->ref.sha256, sizeof(cmd.data.fetch_blob.sha256));
    cmd.data.fetch_blob.size = entry->ref.size;
    entry->state = AVATAR_STATE_FETCHING;
    app_send_command(state, &cmd);
}

static void app_profile_request_load(AppState *state, AvatarEntry *entry) {
    MediaJob job = {0};
    job.type = MEDIA_JOB_LOAD_AVATAR;
    memcpy(job.sha256, entry->ref.sha256, sizeof(job.sha256));
    job.size = entry->ref.size;
    job.max_side = entry->px;
    if (app_media_submit_job(state, &job)) {
        entry->state = AVATAR_STATE_LOADING;
    }
}

static void app_profile_use(AppState *state, const AvatarPair *avatar, bool is_large) {
    if (!avatar->has_avatar) {
        return;
    }
    const AvatarRef *ref = is_large ? &avatar->large : &avatar->small;
    AvatarEntry *entry = avatar_table_get(&state->avatars, ref);
    if (entry == NULL) {
        return;
    }
    avatar_table_touch(&state->avatars, entry);
    if (entry->state == AVATAR_STATE_NONE) {
        entry->px = is_large ? AVATAR_LARGE_PX : AVATAR_SMALL_PX;
        app_profile_request_load(state, entry);
    }
}

static void app_profile_use_user(AppState *state, uint64_t user_id, bool is_large) {
    const DirUser *user = dir_find_user(&state->dir, user_id);
    if (user != NULL) {
        app_profile_use(state, &user->avatar, is_large);
    }
}

void app_profile_after_layout(AppState *state, const FeedLayoutInfo *info) {
    avatar_table_begin_frame(&state->avatars);
    app_profile_use_user(state, state->self_user_id, false);
    if (state->modal == MODAL_PROFILE) {
        app_profile_use_user(state, state->self_user_id, true);
    }
    for (size_t i = info->first; i < info->end && i < state->window.count; i++) {
        app_profile_use_user(state, state->window.items[i].author_id, false);
    }
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, state->active_channel_id, &first);
    for (size_t i = 0; i < count && i < APP_PROFILE_MAX_MEMBER_AVATARS; i++) {
        app_profile_use_user(state, state->dir.members[first + i].user_id, false);
    }
}

bool app_profile_on_blob(AppState *state, NetEvent *evt) {
    bool is_fetched = evt->type == NET_EVT_BLOB_FETCHED;
    if (!is_fetched && evt->type != NET_EVT_BLOB_FAILED) {
        return false;
    }
    const uint8_t *sha = is_fetched ? evt->data.blob.sha256 : evt->data.transfer.sha256;
    AvatarEntry *entry = avatar_table_find(&state->avatars, sha);
    if (entry == NULL || entry->state != AVATAR_STATE_FETCHING) {
        return false;
    }
    if (!is_fetched || evt->data.blob.size != entry->ref.size) {
        entry->state = AVATAR_STATE_FAILED;
        entry->error = is_fetched ? ERR_MALFORMED_PACKET : evt->data.transfer.reason;
        return true;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_STORE_AVATAR;
    memcpy(job.sha256, entry->ref.sha256, sizeof(job.sha256));
    job.size = entry->ref.size;
    job.max_side = entry->px;
    job.bytes = evt->data.blob.bytes;
    evt->data.blob.bytes = NULL;
    entry->state = app_media_submit_job(state, &job) ? AVATAR_STATE_LOADING : AVATAR_STATE_NONE;
    return true;
}

static SDL_Texture *app_profile_texture(AppState *state, const MediaImage *image) {
    SDL_Texture *tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                         (int)image->width, (int)image->height);
    if (tex == NULL || !SDL_UpdateTexture(tex, NULL, image->pixels, (int)(image->width * 4u))) {
        SDL_DestroyTexture(tex);
        return NULL;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    return tex;
}

static void app_profile_on_decoded(AppState *state, MediaResult *result) {
    AvatarEntry *entry = avatar_table_find(&state->avatars, result->sha256);
    if (entry == NULL || entry->state != AVATAR_STATE_LOADING) {
        return;
    }
    if (result->err == ERR_NOT_FOUND && result->type == MEDIA_JOB_LOAD_AVATAR) {
        app_profile_request_fetch(state, entry);
        return;
    }
    SDL_Texture *tex = (result->err == ERR_OK) ? app_profile_texture(state, &result->data.avatar.image) : NULL;
    if (tex == NULL) {
        entry->state = AVATAR_STATE_FAILED;
        entry->error = (result->err != ERR_OK) ? result->err : ERR_OUT_OF_MEMORY;
        LOG_WARN("avatar unusable: %s", err_str(entry->error));
        return;
    }
    avatar_table_set_texture(&state->avatars, entry, tex);
}

void app_profile_on_connection_change(AppState *state, bool is_online) {
    for (size_t i = 0; state->avatars.items != NULL && i < AVATAR_TABLE_CAPACITY; i++) {
        AvatarEntry *entry = &state->avatars.items[i];
        bool was_offline = entry->state == AVATAR_STATE_FAILED && entry->error == ERR_NOT_CONNECTED;
        if ((is_online && was_offline) || (!is_online && entry->state == AVATAR_STATE_FETCHING)) {
            entry->state = AVATAR_STATE_NONE;
        }
    }
}

void app_profile_discard_edit(AppState *state) {
    AppAvatarEdit *edit = &state->avatar_edit;
    uint32_t next_token = edit->token + 1u;
    SDL_DestroyTexture(edit->preview);
    bigbuf_free(edit->source);
    bigbuf_free(edit->bytes);
    memset(edit, 0, sizeof(*edit));
    edit->token = next_token;
}

static void app_profile_fill(InputEdit *edit, const char *text) {
    input_edit_clear(edit);
    input_edit_insert(edit, str_from_cstr(text));
}

void app_profile_open(AppState *state) {
    app_profile_discard_edit(state);
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    if (self == NULL) {
        return;
    }
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_NAME], self->display_name);
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_STATUS], self->status);
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_BIO], self->bio);
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_PRONOUNS], self->extras.pronouns);
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_TITLE], self->extras.title);
    app_profile_fill(&state->modal_inputs[PROFILE_FIELD_TIMEZONE], self->extras.timezone);
    for (uint32_t i = 0; i < state->workspace.profile_field_count && i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        app_profile_fill(&state->modal_inputs[PROFILE_FIELD_CUSTOM + i], self->extras.field_values[i]);
    }
}

static int16_t app_profile_local_offset_min(void) {
    int32_t minutes = plat_utc_offset_seconds(time(NULL)) / 60;
    if (minutes < PROFILE_MIN_UTC_OFFSET_MIN || minutes > PROFILE_MAX_UTC_OFFSET_MIN) {
        return 0;
    }
    return (int16_t)minutes;
}

static bool app_profile_copy_field(char *dst, size_t cap, StrSlice text) {
    if (text.len >= cap) {
        return false;
    }
    if (text.len > 0) {
        memcpy(dst, text.ptr, text.len);
    }
    dst[text.len] = '\0';
    return true;
}

static bool app_profile_read_extras(AppState *state, const DirUser *self, ProfileExtrasText *out) {
    memset(out, 0, sizeof(*out));
    if (self != NULL) {
        *out = self->extras;
    }
    bool is_ok = app_profile_copy_field(out->pronouns, sizeof(out->pronouns),
                                        input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_PRONOUNS])) &&
                 app_profile_copy_field(out->title, sizeof(out->title),
                                        input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_TITLE])) &&
                 app_profile_copy_field(out->timezone, sizeof(out->timezone),
                                        input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_TIMEZONE]));
    for (uint32_t i = 0; is_ok && i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        StrSlice value = (i < state->workspace.profile_field_count)
                             ? input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_CUSTOM + i])
                             : (StrSlice){0};
        is_ok = app_profile_copy_field(out->field_values[i], sizeof(out->field_values[i]), value);
    }
    out->utc_offset_min = app_profile_local_offset_min();
    ProfileExtras view = profile_extras_view(out);
    return is_ok && profile_extras_is_valid(&view);
}

static bool app_profile_send(AppState *state, StrSlice name, StrSlice status, StrSlice bio,
                             const ProfileExtrasText *extras) {
    ProfileExtras view = profile_extras_view(extras);
    NetCommand cmd = {0};
    if (net_command_make_set_profile_ex(name, status, bio, &view, &cmd) != ERR_OK) {
        return false;
    }
    app_send_command(state, &cmd);
    return true;
}

void app_profile_pick_avatar(AppState *state) {
    if (state->modal != MODAL_PROFILE || app_avatar_edit_is_busy(state)) {
        return;
    }
    state->avatar_edit.stage = AVATAR_EDIT_CHOOSING;
    state->modal_error[0] = '\0';
    app_media_pick_avatar_file(state);
}

void app_profile_on_avatar_file(AppState *state, bool has_path, const char *path) {
    if (state->modal != MODAL_PROFILE || state->avatar_edit.stage != AVATAR_EDIT_CHOOSING) {
        return;
    }
    app_profile_discard_edit(state);
    MediaJob job = {0};
    job.type = MEDIA_JOB_OPEN_AVATAR;
    job.avatar_token = state->avatar_edit.token;
    int n = has_path ? snprintf(job.path, sizeof(job.path), "%s", path) : 0;
    if (n <= 0 || (size_t)n >= sizeof(job.path)) {
        return;
    }
    if (app_media_submit_job(state, &job)) {
        state->avatar_edit.stage = AVATAR_EDIT_PREPARING;
    }
}

static bool app_profile_take_preview(AppState *state, ErrCode err, const MediaImage *image) {
    AppAvatarEdit *edit = &state->avatar_edit;
    if (err != ERR_OK) {
        app_profile_discard_edit(state);
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Could not use that picture (%s). Pick a PNG, JPEG, GIF or WebP up to %u MB.",
                 err_str(err), AVATAR_MAX_PICK_BYTES / (1024u * 1024u));
        return false;
    }
    SDL_DestroyTexture(edit->preview);
    edit->preview = app_profile_texture(state, image);
    if (edit->preview == NULL) {
        app_profile_discard_edit(state);
        snprintf(state->modal_error, sizeof(state->modal_error), "Out of memory for the preview.");
        return false;
    }
    edit->preview_w = image->width;
    edit->preview_h = image->height;
    return true;
}

static void app_profile_on_opened(AppState *state, MediaResult *result) {
    AppAvatarEdit *edit = &state->avatar_edit;
    if (state->modal != MODAL_PROFILE || edit->stage != AVATAR_EDIT_PREPARING ||
        result->data.avatar_opened.token != edit->token) {
        return;
    }
    if (!app_profile_take_preview(state, result->err, &result->data.avatar_opened.preview)) {
        return;
    }
    edit->source = result->data.avatar_opened.bytes;
    edit->source_len = result->data.avatar_opened.len;
    result->data.avatar_opened.bytes = NULL;
    edit->crop = avatar_crop_centered();
    edit->stage = AVATAR_EDIT_CROPPING;
}

static void app_profile_start_crop(AppState *state) {
    AppAvatarEdit *edit = &state->avatar_edit;
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_AVATAR;
    job.avatar_token = edit->token;
    job.avatar_crop = edit->crop;
    job.bytes = edit->source;
    job.size = edit->source_len;
    edit->source = NULL;
    edit->source_len = 0;
    edit->drag = AVATAR_DRAG_NONE;
    if (!app_media_submit_job(state, &job)) {
        app_profile_discard_edit(state);
        snprintf(state->modal_error, sizeof(state->modal_error), "Could not crop the picture. Pick it again.");
        return;
    }
    edit->stage = AVATAR_EDIT_SAVING;
    state->modal_error[0] = '\0';
}

static void app_profile_on_prepared(AppState *state, MediaResult *result) {
    AppAvatarEdit *edit = &state->avatar_edit;
    if (state->modal != MODAL_PROFILE || edit->stage != AVATAR_EDIT_SAVING ||
        result->data.avatar_prepared.token != edit->token) {
        return;
    }
    if (!app_profile_take_preview(state, result->err, &result->data.avatar_prepared.preview)) {
        return;
    }
    edit->attachment = result->data.avatar_prepared.attachment;
    edit->bytes = result->data.avatar_prepared.bytes;
    result->data.avatar_prepared.bytes = NULL;
    edit->stage = AVATAR_EDIT_NEW;
    app_profile_submit(state);
}

void app_profile_remove_avatar(AppState *state) {
    if (state->modal != MODAL_PROFILE) {
        return;
    }
    app_profile_discard_edit(state);
    state->avatar_edit.stage = AVATAR_EDIT_REMOVE;
}

void app_profile_on_media_result(AppState *state, MediaResult *result) {
    switch (result->type) {
    case MEDIA_JOB_OPEN_AVATAR:    app_profile_on_opened(state, result); break;
    case MEDIA_JOB_PREPARE_AVATAR: app_profile_on_prepared(state, result); break;
    case MEDIA_JOB_LOAD_AVATAR:
    case MEDIA_JOB_STORE_AVATAR:   app_profile_on_decoded(state, result); break;
    case MEDIA_JOB_PREPARE_UPLOAD:
    case MEDIA_JOB_PREPARE_MEMORY:
    case MEDIA_JOB_LOAD:
    case MEDIA_JOB_STORE:
    case MEDIA_JOB_READ:
    case MEDIA_JOB_EXPORT:
    case MEDIA_JOB_PREPARE_EMOTE:
    case MEDIA_JOB_LOAD_EMOTE:
    case MEDIA_JOB_STORE_EMOTE:    break;
    }
}

static bool app_profile_check_texts(AppState *state, StrSlice name, StrSlice status, StrSlice bio) {
    const char *problem = NULL;
    if (!profile_display_name_is_valid(name)) {
        problem = "Display names are up to 64 bytes of plain text.";
    } else if (!profile_status_is_valid(status)) {
        problem = "Status messages are up to 128 bytes of plain text.";
    } else if (!profile_bio_is_valid(bio)) {
        problem = "The bio is up to 512 bytes of plain text.";
    }
    if (problem != NULL) {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s", problem);
        return false;
    }
    return true;
}

static void app_profile_send_avatar(AppState *state) {
    AppAvatarEdit *edit = &state->avatar_edit;
    NetCommand cmd = {0};
    if (edit->stage == AVATAR_EDIT_REMOVE) {
        cmd.type = NET_CMD_CLEAR_AVATAR;
        app_send_command(state, &cmd);
    } else if (edit->stage == AVATAR_EDIT_NEW &&
               net_command_make_avatar_upload(&edit->attachment, &edit->bytes, &cmd) == ERR_OK) {
        app_send_command(state, &cmd);
    }
    app_profile_discard_edit(state);
}

void app_profile_submit(AppState *state) {
    if (app_avatar_edit_is_busy(state)) {
        return;
    }
    StrSlice name = input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_NAME]);
    StrSlice status = input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_STATUS]);
    StrSlice bio = input_edit_trimmed(&state->modal_inputs[PROFILE_FIELD_BIO]);
    if (!app_profile_check_texts(state, name, status, bio)) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    ProfileExtrasText extras;
    if (!app_profile_read_extras(state, self, &extras)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Pronouns are up to 32 bytes, title 64, time zone 48 and each field 128, as plain text.");
        return;
    }
    if (state->avatar_edit.stage == AVATAR_EDIT_CROPPING) {
        app_profile_start_crop(state);
        return;
    }
    bool is_same = self != NULL && str_equals(name, str_from_cstr(self->display_name)) &&
                   str_equals(status, str_from_cstr(self->status)) && str_equals(bio, str_from_cstr(self->bio)) &&
                   profile_extras_text_equal(&extras, &self->extras);
    if (!is_same) {
        app_profile_send(state, name, status, bio, &extras);
    }
    app_profile_send_avatar(state);
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal = MODAL_NONE;
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

bool app_profile_on_server_error(ErrCode code) {
    return code == ERR_UNSUPPORTED_FORMAT;
}

static const char *const STATUS_DEFAULT_EMOJI = "speech_balloon";

void app_status_open(AppState *state) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    state->notify.status_clear = STATUS_CLEAR_NEVER;
    if (self != NULL) {
        app_profile_fill(&state->modal_inputs[0], self->extras.status_emoji);
        app_profile_fill(&state->modal_inputs[1], self->status);
    }
    state->modal_focus = 1;
}

static int64_t app_status_expiry_ms(StatusClearChoice choice) {
    time_t now = time(NULL);
    int64_t now_ms = (int64_t)now * 1000;
    struct tm local = {0};
    switch (choice) {
    case STATUS_CLEAR_NEVER:   return 0;
    case STATUS_CLEAR_30_MIN:  return now_ms + 30 * 60 * 1000;
    case STATUS_CLEAR_1_HOUR:  return now_ms + 60 * 60 * 1000;
    case STATUS_CLEAR_4_HOURS: return now_ms + 4 * 60 * 60 * 1000;
    case STATUS_CLEAR_TODAY:
    case STATUS_CLEAR_WEEK:
        if (localtime_r(&now, &local) == NULL) {
            return now_ms + 24 * 60 * 60 * 1000;
        }
        local.tm_hour = 23;
        local.tm_min = 59;
        local.tm_sec = 59;
        if (choice == STATUS_CLEAR_WEEK) {
            local.tm_mday += (7 - local.tm_wday) % 7;
        }
        return (int64_t)mktime(&local) * 1000;
    case STATUS_CLEAR_COUNT:   return 0;
    }
    return 0;
}

static void app_status_send(AppState *state, StrSlice emoji, StrSlice text, int64_t expires_at_ms) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    if (self == NULL || state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    ProfileExtrasText extras = self->extras;
    if (!profile_status_is_valid(text) || !app_profile_copy_field(extras.status_emoji, sizeof(extras.status_emoji), emoji)) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Statuses are up to 128 bytes of plain text.");
        return;
    }
    bool is_empty = emoji.len == 0 && text.len == 0;
    extras.status_expires_at_ms = is_empty ? 0 : expires_at_ms;
    ProfileExtras view = profile_extras_view(&extras);
    if (!profile_extras_is_valid(&view)) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Use an emoji shortcode such as palm_tree.");
        return;
    }
    if (!app_profile_send(state, str_from_cstr(self->display_name), text, str_from_cstr(self->bio), &extras)) {
        snprintf(state->modal_error, sizeof(state->modal_error), "That status cannot be sent.");
        return;
    }
    for (size_t i = 0; i < 2; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_status_submit(AppState *state) {
    StrSlice emoji = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice text = input_edit_trimmed(&state->modal_inputs[1]);
    if (emoji.len >= 2 && emoji.ptr[0] == ':' && emoji.ptr[emoji.len - 1] == ':') {
        emoji = str_make(emoji.ptr + 1, emoji.len - 2);
    }
    if (emoji.len == 0 && text.len > 0) {
        emoji = str_from_cstr(STATUS_DEFAULT_EMOJI);
    }
    app_status_send(state, emoji, text, app_status_expiry_ms(state->notify.status_clear));
}

void app_status_clear(AppState *state) {
    app_status_send(state, (StrSlice){0}, (StrSlice){0}, 0);
}

void app_user_card_open(AppState *state, uint64_t user_id) {
    if (dir_find_user(&state->dir, user_id) == NULL || state->modal == MODAL_SIGN_IN) {
        return;
    }
    if (state->modal != MODAL_NONE) {
        app_modal_close(state);
    }
    state->notify.card_user_id = user_id;
    state->notify.is_profile_open = true;
    state->notify.is_profile_menu_open = false;
    state->prod.is_pins_open = false;
    state->thread.has_focus = false;
    state->needs_redraw = true;
}

void app_profile_close(AppState *state) {
    state->notify.is_profile_open = false;
    state->notify.is_profile_menu_open = false;
    state->needs_redraw = true;
}

static void app_profile_clip(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (!SDL_SetClipboardText(text)) {
        LOG_WARN("could not copy to the clipboard: %s", SDL_GetError());
    }
}

static void app_profile_clip_field(AppState *state, const DirUser *user, uint32_t index) {
    if (!user->has_extras || index >= state->workspace.profile_field_count || index >= PROFILE_MAX_CUSTOM_FIELDS) {
        return;
    }
    app_profile_clip(user->extras.field_values[index]);
}

static void app_profile_open_channel(AppState *state, uint32_t index) {
    if (index < state->dir.channel_count) {
        app_switch_channel(state, state->dir.channels[index].id);
    }
}

static void app_profile_user_action(AppState *state, const DirUser *user, AccountAction action, uint32_t param) {
    char text[PROTO_MAX_NAME_BYTES + 32];
    switch (action) {
    case ACCT_ACT_CARD_MESSAGE:
        app_open_dm(state, user->id);
        break;
    case ACCT_ACT_PROFILE_COPY_NAME:
        snprintf(text, sizeof(text), "@%s", user->name);
        app_profile_clip(text);
        break;
    case ACCT_ACT_PROFILE_COPY_ID:
        snprintf(text, sizeof(text), "%llu", (unsigned long long)user->id);
        app_profile_clip(text);
        break;
    case ACCT_ACT_PROFILE_COPY_FIELD:
    case ACCT_ACT_PROFILE_MENU_FIELD:
        app_profile_clip_field(state, user, param);
        break;
    case ACCT_ACT_PROFILE_TRUST_KEY:
        app_e2ee_trust_peer(state, user->id);
        break;
    default:
        break;
    }
}

void app_profile_action(AppState *state, AccountAction action, uint32_t param) {
    state->needs_redraw = true;
    switch (action) {
    case ACCT_ACT_PROFILE_CLOSE:
        app_profile_close(state);
        return;
    case ACCT_ACT_PROFILE_MENU:
        state->notify.is_profile_menu_open = !state->notify.is_profile_menu_open;
        return;
    case ACCT_ACT_PROFILE_CHANNEL:
        app_profile_open_channel(state, param);
        return;
    case ACCT_ACT_PROFILE_EDIT:
        state->settings_tab = SETTINGS_TAB_PROFILE;
        app_modal_open(state, MODAL_PROFILE);
        return;
    default:
        break;
    }
    const DirUser *user = dir_find_user(&state->dir, state->notify.card_user_id);
    if (user != NULL) {
        app_profile_user_action(state, user, action, param);
    }
}
