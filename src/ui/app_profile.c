// Profiles (Part 5), on the wiring layer: profile announcements, avatar
// pictures and the profile settings dialog.
//
// Life of an avatar on screen (keyed by the rendition's SHA-256):
//   drawn -> LOAD_AVATAR job (disk cache, decode, circle mask) -> texture
//              \-> not cached: FETCH_BLOB -> STORE_AVATAR job (digest check,
//                  cache, decode) -> texture
// A profile change announces new digests. Entries for the old digests are
// simply no longer drawn and age out; digests that did not change keep
// their texture and file, so nothing is downloaded twice.
//
// Changing ours: dialog -> file dialog -> PREPARE_AVATAR job (crop square,
// shrink, re-encode as PNG: EXIF and every other metadata dropped) ->
// preview -> "Save" uploads it -> the hub re-encodes it into the 64 and
// 256 px renditions and announces our new profile to everyone, us included.

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "ui/app_internal.h"

// Members whose avatars are loaded per frame (the member list draws at most
// this many rows).
#define APP_PROFILE_MAX_MEMBER_AVATARS 200u

// ===========================================================================
// Lifecycle
// ===========================================================================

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

// ===========================================================================
// Profile announcements
// ===========================================================================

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
    ErrCode err = store_set_profile(state->store, row);  // Copies it; keeps revisions monotonic.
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

// ===========================================================================
// Avatar textures
// ===========================================================================

static void app_profile_request_fetch(AppState *state, AvatarEntry *entry) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        entry->state = AVATAR_STATE_FAILED;  // Retried on reconnect.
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

// Marks an avatar as drawn this frame and loads it if needed.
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
    app_profile_use_user(state, state->self_user_id, false);  // Sidebar.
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
    evt->data.blob.bytes = NULL;  // Moves into the job (released by submit on failure).
    entry->state = app_media_submit_job(state, &job) ? AVATAR_STATE_LOADING : AVATAR_STATE_NONE;
    return true;
}

// UI thread (SDL rendering). NULL when the image cannot become a texture.
static SDL_Texture *app_profile_texture(AppState *state, const MediaImage *image) {
    SDL_Texture *tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                         (int)image->width, (int)image->height);
    if (tex == NULL || !SDL_UpdateTexture(tex, NULL, image->pixels, (int)(image->width * 4u))) {
        SDL_DestroyTexture(tex);
        return NULL;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);  // The circle mask is alpha.
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    return tex;
}

static void app_profile_on_decoded(AppState *state, MediaResult *result) {
    AvatarEntry *entry = avatar_table_find(&state->avatars, result->sha256);
    if (entry == NULL || entry->state != AVATAR_STATE_LOADING) {
        return;  // Recycled meanwhile.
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
            entry->state = AVATAR_STATE_NONE;  // Asked for again when next drawn.
        }
    }
}

// ===========================================================================
// The profile dialog
// ===========================================================================

void app_profile_discard_edit(AppState *state) {
    AppAvatarEdit *edit = &state->avatar_edit;
    SDL_DestroyTexture(edit->preview);
    bigbuf_free(edit->bytes);
    memset(edit, 0, sizeof(*edit));  // stage = AVATAR_EDIT_KEEP.
}

static void app_profile_fill(InputEdit *edit, const char *text) {
    input_edit_clear(edit);
    input_edit_insert(edit, str_from_cstr(text));
}

void app_profile_open(AppState *state) {
    app_profile_discard_edit(state);
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    if (self != NULL) {
        app_profile_fill(&state->modal_inputs[0], self->display_name);
        app_profile_fill(&state->modal_inputs[1], self->status);
        app_profile_fill(&state->modal_inputs[2], self->bio);
    }
}

void app_profile_pick_avatar(AppState *state) {
    AvatarEditStage stage = state->avatar_edit.stage;
    if (state->modal != MODAL_PROFILE || stage == AVATAR_EDIT_CHOOSING || stage == AVATAR_EDIT_PREPARING) {
        return;
    }
    state->avatar_edit.stage = AVATAR_EDIT_CHOOSING;
    state->modal_error[0] = '\0';
    app_media_pick_avatar_file(state);
}

void app_profile_on_avatar_file(AppState *state, bool has_path, const char *path) {
    if (state->modal != MODAL_PROFILE || state->avatar_edit.stage != AVATAR_EDIT_CHOOSING) {
        return;  // The dialog closed meanwhile.
    }
    app_profile_discard_edit(state);
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_AVATAR;
    int n = has_path ? snprintf(job.path, sizeof(job.path), "%s", path) : 0;
    if (n <= 0 || (size_t)n >= sizeof(job.path)) {
        return;  // Cancelled (or an unusable path): keep the current avatar.
    }
    if (app_media_submit_job(state, &job)) {
        state->avatar_edit.stage = AVATAR_EDIT_PREPARING;
    }
}

static void app_profile_on_prepared(AppState *state, MediaResult *result) {
    if (state->modal != MODAL_PROFILE || state->avatar_edit.stage != AVATAR_EDIT_PREPARING) {
        return;  // Abandoned; media_result_release frees the bytes.
    }
    AppAvatarEdit *edit = &state->avatar_edit;
    edit->stage = AVATAR_EDIT_KEEP;
    if (result->err != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Could not use that picture (%s). Pick a PNG, JPEG, GIF or WebP up to %u MB.",
                 err_str(result->err), AVATAR_MAX_PICK_BYTES / (1024u * 1024u));
        return;
    }
    edit->preview = app_profile_texture(state, &result->data.avatar_prepared.preview);
    if (edit->preview == NULL) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Out of memory for the preview.");
        return;
    }
    edit->attachment = result->data.avatar_prepared.attachment;
    edit->bytes = result->data.avatar_prepared.bytes;
    result->data.avatar_prepared.bytes = NULL;  // Ours now.
    edit->stage = AVATAR_EDIT_NEW;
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

// The three texts as typed, checked; false with modal_error set.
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
        app_send_command(state, &cmd);  // Took the bytes; released on failure.
    }
    app_profile_discard_edit(state);
}

void app_profile_submit(AppState *state) {
    AvatarEditStage stage = state->avatar_edit.stage;
    if (stage == AVATAR_EDIT_CHOOSING || stage == AVATAR_EDIT_PREPARING) {
        return;  // Wait for the picture.
    }
    StrSlice name = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice status = input_edit_trimmed(&state->modal_inputs[1]);
    StrSlice bio = input_edit_trimmed(&state->modal_inputs[2]);
    if (!app_profile_check_texts(state, name, status, bio)) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    bool is_same = self != NULL && str_equals(name, str_from_cstr(self->display_name)) &&
                   str_equals(status, str_from_cstr(self->status)) && str_equals(bio, str_from_cstr(self->bio));
    NetCommand cmd = {0};
    if (!is_same && net_command_make_set_profile(name, status, bio, &cmd) == ERR_OK) {
        app_send_command(state, &cmd);
    }
    app_profile_send_avatar(state);
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal = MODAL_NONE;
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    app_notice(state, "Profile saved. Everyone sees it once the server confirms.");
}

bool app_profile_on_server_error(AppState *state, ErrCode code) {
    if (code != ERR_UNSUPPORTED_FORMAT) {
        return false;
    }
    app_notice(state, "The server could not use that picture as an avatar.");
    return true;
}
