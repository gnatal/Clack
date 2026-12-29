#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "ui/app/app.h"

static void huddle_video_clear(AppHuddleVideo *video) {
    if (video->texture != NULL) {
        SDL_DestroyTexture(video->texture);
    }
    memset(video, 0, sizeof(*video));
}

static void huddle_videos_clear(AppHuddle *h) {
    for (uint32_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        huddle_video_clear(&h->videos[i]);
    }
}

ErrCode app_huddle_media_open(AppState *state, uint64_t huddle_id) {
    AppHuddle *h = &state->huddle;
    if (h->frame_buf == NULL) {
        h->frame_buf = bigbuf_alloc(CALL_I420_MAX_BYTES);
    }
    if (h->frame_buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = call_engine_create(state->wake_fn, state->wake_userdata, &h->engine);
    if (err == ERR_OK) {
        err = huddle_media_create(huddle_id, state->self_user_id, &h->media);
    }
    if (err != ERR_OK) {
        app_huddle_media_close(state);
        return err;
    }
    call_engine_set_blur(h->engine, state->prefs.call_background_blur);
    app_huddle_media_use_devices(state);
    return ERR_OK;
}

void app_huddle_media_use_devices(AppState *state) {
    if (state->call.engine == NULL || state->huddle.engine == NULL) {
        return;
    }
    uint32_t mic = 0;
    uint32_t speaker = 0;
    uint32_t camera = 0;
    call_engine_selected_devices(state->call.engine, &mic, &speaker, &camera);
    call_engine_select_devices(state->huddle.engine, mic, speaker, camera);
}

void app_huddle_media_start(AppState *state) {
    AppHuddle *h = &state->huddle;
    CallHuddleParams params = {
        .media = h->media,
        .hub_host = state->config.server_host,
        .relay_udp_port = h->relay_udp_port,
        .is_muted = (h->self_flags & PROTO_HUDDLE_MUTED) != 0,
    };
    memcpy(params.relay_token, h->relay_token, PROTO_RELAY_TOKEN_BYTES);
    ErrCode err = call_engine_start_huddle(h->engine, &params);
    crypto_wipe(params.relay_token, sizeof(params.relay_token));
    h->is_media_running = err == ERR_OK;
    h->has_media_failed = err != ERR_OK;
    if (err != ERR_OK) {
        LOG_WARN("huddle media could not start: %s", err_str(err));
        return;
    }
    if (params.is_muted) {
        h->self_flags = 0;
        app_huddle_sync_flags(state, (uint8_t)PROTO_HUDDLE_MUTED);
    }
    app_captions_start(state);
}

void app_huddle_media_stop(AppState *state) {
    AppHuddle *h = &state->huddle;
    call_engine_stop(h->engine);
    app_captions_stop(state);
    h->is_media_running = false;
    h->has_media_failed = false;
    h->self_flags &= (uint8_t)PROTO_HUDDLE_MUTED;
    memset(&h->snap, 0, sizeof(h->snap));
}

void app_huddle_media_close(AppState *state) {
    AppHuddle *h = &state->huddle;
    app_huddle_media_stop(state);
    call_engine_destroy(&h->engine);
    huddle_media_destroy(&h->media);
    huddle_videos_clear(h);
    bigbuf_free(h->frame_buf);
    h->frame_buf = NULL;
}

const AppHuddleVideo *app_huddle_video(const AppState *state, uint64_t user_id) {
    for (uint32_t i = 0; user_id != 0 && i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (state->huddle.videos[i].user_id == user_id) {
            return &state->huddle.videos[i];
        }
    }
    return NULL;
}

static bool huddle_room_has(const AppHuddleRoom *room, uint64_t user_id) {
    for (uint8_t i = 0; i < room->count; i++) {
        if (room->members[i].user_id == user_id) {
            return true;
        }
    }
    return false;
}

static AppHuddleVideo *huddle_video_slot(AppHuddle *h, uint64_t user_id) {
    AppHuddleVideo *slot = NULL;
    for (uint32_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (h->videos[i].user_id == user_id) {
            return &h->videos[i];
        }
        if (slot == NULL && h->videos[i].user_id == 0) {
            slot = &h->videos[i];
        }
    }
    if (slot != NULL) {
        slot->user_id = user_id;
    }
    return slot;
}

static void huddle_update_video(AppState *state, const ProtoHuddleMember *member) {
    AppHuddle *h = &state->huddle;
    AppHuddleVideo *video = huddle_video_slot(h, member->user_id);
    if (video == NULL) {
        return;
    }
    bool is_self = member->user_id == state->self_user_id;
    HuddlePeerView view = {.has_video = h->snap.cam_enabled || h->snap.screen_enabled,
                           .is_screen = h->snap.screen_enabled};
    if (!is_self) {
        view = huddle_media_peer_view(h->media, member->user_id);
        view.has_video = view.has_video && (member->state_flags & (PROTO_HUDDLE_VIDEO | PROTO_HUDDLE_SCREEN)) != 0;
    }
    if (view.has_video != video->has_video || view.is_screen != video->is_screen) {
        video->has_video = view.has_video;
        video->is_screen = view.is_screen;
        state->needs_redraw = true;
    }
    uint32_t w = 0;
    uint32_t height = 0;
    uint32_t gen = 0;
    bool has_frame = is_self ? call_engine_copy_video_frame(h->engine, true, video->generation, h->frame_buf,
                                                            CALL_I420_MAX_BYTES, &w, &height, &gen)
                             : huddle_media_copy_frame(h->media, member->user_id, video->generation, h->frame_buf,
                                                       CALL_I420_MAX_BYTES, &w, &height, &gen);
    if (has_frame && state->renderer != NULL &&
        app_call_store_frame(state->renderer, &video->texture, h->frame_buf, w, height, &video->width,
                             &video->height)) {
        video->generation = gen;
        state->needs_redraw = true;
    }
}

static uint8_t huddle_flags_from_engine(const AppHuddle *h) {
    uint8_t flags = h->self_flags & (uint8_t)(PROTO_HUDDLE_MUTED | PROTO_HUDDLE_RECORDING);
    if (h->snap.cam_enabled) {
        flags |= (uint8_t)PROTO_HUDDLE_VIDEO;
    }
    if (h->snap.screen_enabled) {
        flags |= (uint8_t)PROTO_HUDDLE_SCREEN;
    }
    return flags;
}

void app_huddle_drain(AppState *state) {
    AppHuddle *h = &state->huddle;
    const AppHuddleRoom *room = app_huddle_find_channel(state, h->channel_id);
    if (!h->is_media_running || room == NULL) {
        return;
    }
    CallSnapshot next = call_engine_snapshot(h->engine);
    uint64_t speaker_id = huddle_media_active_speaker(h->media);
    if (next.is_local_speaking != h->snap.is_local_speaking ||
        next.is_screen_starting != h->snap.is_screen_starting || speaker_id != h->active_speaker_id) {
        state->needs_redraw = true;
    }
    h->snap = next;
    h->active_speaker_id = speaker_id;
    app_huddle_sync_flags(state, huddle_flags_from_engine(h));
    for (uint32_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (h->videos[i].user_id != 0 && !huddle_room_has(room, h->videos[i].user_id)) {
            huddle_video_clear(&h->videos[i]);
        }
    }
    for (uint8_t i = 0; i < room->count; i++) {
        huddle_update_video(state, &room->members[i]);
    }
    app_captions_drain(state);
}
