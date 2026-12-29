#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"
#include "ui/app/app.h"

static AppHuddleRoom *huddle_find_room_by_channel(AppHuddle *h, uint64_t channel_id) {
    if (channel_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < APP_MAX_HUDDLE_ROOMS; i++) {
        if (h->rooms[i].is_active && h->rooms[i].channel_id == channel_id) {
            return &h->rooms[i];
        }
    }
    return NULL;
}

static AppHuddleRoom *huddle_find_or_alloc_room(AppHuddle *h, uint64_t channel_id) {
    AppHuddleRoom *existing = huddle_find_room_by_channel(h, channel_id);
    if (existing != NULL) {
        return existing;
    }
    for (uint32_t i = 0; i < APP_MAX_HUDDLE_ROOMS; i++) {
        if (!h->rooms[i].is_active) {
            memset(&h->rooms[i], 0, sizeof(h->rooms[i]));
            h->rooms[i].is_active = true;
            h->rooms[i].channel_id = channel_id;
            return &h->rooms[i];
        }
    }
    return NULL;
}

static void huddle_refresh_derived_flags(AppState *state) {
    AppHuddle *h = &state->huddle;
    h->any_recording = (h->self_flags & PROTO_HUDDLE_RECORDING) != 0;
    h->sharing_user_id = ((h->self_flags & PROTO_HUDDLE_SCREEN) != 0) ? state->self_user_id : 0u;
    const AppHuddleRoom *room = huddle_find_room_by_channel(h, h->channel_id);
    if (room == NULL) {
        return;
    }
    for (uint8_t i = 0; i < room->count; i++) {
        if (room->members[i].user_id == state->self_user_id) {
            continue;
        }
        if ((room->members[i].state_flags & PROTO_HUDDLE_RECORDING) != 0) {
            h->any_recording = true;
        }
        if ((room->members[i].state_flags & PROTO_HUDDLE_SCREEN) != 0) {
            h->sharing_user_id = room->members[i].user_id;
        }
    }
}

static void huddle_send_state(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_joined || h->huddle_id == 0 || state->transport == NULL) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_HUDDLE_STATE;
    cmd.data.huddle_state.huddle_id = h->huddle_id;
    cmd.data.huddle_state.thread_id = h->thread_id;
    cmd.data.huddle_state.state_flags = h->self_flags;
    app_send_command(state, &cmd);
}

static void huddle_distribute_keys(AppState *state, const AppHuddleRoom *room) {
    AppHuddle *h = &state->huddle;
    if (h->media == NULL || room == NULL || state->transport == NULL) {
        return;
    }
    for (uint8_t i = 0; i < room->count; i++) {
        const ProtoHuddleMember *m = &room->members[i];
        if (m->user_id == 0 || m->user_id == state->self_user_id) {
            continue;
        }
        NetCommand cmd = {0};
        cmd.type = NET_CMD_HUDDLE_KEY;
        cmd.data.huddle_key.huddle_id = h->huddle_id;
        cmd.data.huddle_key.recipient_id = m->user_id;
        if (huddle_media_seal_key(h->media, m->media_pubkey, cmd.data.huddle_key.sealed_key,
                                  &cmd.data.huddle_key.epoch) == ERR_OK) {
            app_send_command(state, &cmd);
        }
    }
}

static void huddle_reset_joined(AppState *state) {
    AppHuddle *h = &state->huddle;
    app_huddle_media_close(state);
    crypto_wipe(h->relay_token, sizeof(h->relay_token));
    captions_clear(&h->captions);
    h->is_joined = false;
    h->huddle_id = 0;
    h->channel_id = 0;
    h->thread_id = 0;
    h->relay_udp_port = 0;
    h->self_flags = 0;
    h->active_speaker_id = 0;
    h->sharing_user_id = 0;
    h->any_recording = false;
    state->needs_redraw = true;
}

void app_huddle_init(AppState *state) {
    AppHuddle *h = &state->huddle;
    memset(h, 0, sizeof(*h));
    captions_init(&h->captions);
    h->captions.enabled = state->prefs.call_live_captions;
    if (state->prefs.calendar_ics_path[0] != '\0') {
        app_huddle_load_calendar(state, state->prefs.calendar_ics_path);
    }
}

void app_huddle_shutdown(AppState *state) {
    if (state->huddle.is_joined) {
        app_huddle_leave(state);
    }
    huddle_reset_joined(state);
}

const AppHuddleRoom *app_huddle_find_channel(const AppState *state, uint64_t channel_id) {
    if (channel_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < APP_MAX_HUDDLE_ROOMS; i++) {
        if (state->huddle.rooms[i].is_active &&
            state->huddle.rooms[i].channel_id == channel_id &&
            state->huddle.rooms[i].count > 0) {
            return &state->huddle.rooms[i];
        }
    }
    return NULL;
}

void app_huddle_toggle_current(AppState *state) {
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL || state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    if (ch->dm_peer_id == state->self_user_id) {
        return;
    }
    AppHuddle *h = &state->huddle;
    if (h->is_joined && h->channel_id == ch->id) {
        app_huddle_leave(state);
        return;
    }
    app_huddle_leave(state);
    if (state->call.state == CALL_STATE_OUTGOING || state->call.state == CALL_STATE_ACTIVE) {
        app_call_hangup(state, PROTO_CALL_END_NORMAL);
    }
    const AppHuddleRoom *existing = app_huddle_find_channel(state, ch->id);
    uint64_t temp_id = (existing != NULL && existing->huddle_id != 0) ? existing->huddle_id : ch->id;
    if (app_huddle_media_open(state, temp_id) != ERR_OK) {
        return;
    }
    uint8_t pubkey[PROTO_KEY_BYTES];
    huddle_media_public_key(h->media, pubkey);
    h->is_joined = true;
    h->channel_id = ch->id;
    h->huddle_id = (existing != NULL) ? existing->huddle_id : 0u;
    h->thread_id = (existing != NULL) ? existing->thread_id : 0u;
    h->self_flags = 0u;
    h->captions.enabled = state->prefs.call_live_captions;

    NetCommand cmd = {0};
    if (existing != NULL && existing->huddle_id != 0) {
        cmd.type = NET_CMD_HUDDLE_JOIN;
        cmd.data.huddle_join.huddle_id = existing->huddle_id;
        cmd.data.huddle_join.want_video = false;
        memcpy(cmd.data.huddle_join.media_pubkey, pubkey, PROTO_KEY_BYTES);
    } else {
        cmd.type = NET_CMD_HUDDLE_START;
        cmd.data.huddle_start.channel_id = ch->id;
        cmd.data.huddle_start.thread_id = state->thread.is_open ? state->thread.root_id : 0u;
        cmd.data.huddle_start.want_video = false;
        memcpy(cmd.data.huddle_start.media_pubkey, pubkey, PROTO_KEY_BYTES);
    }
    app_send_command(state, &cmd);
    state->needs_redraw = true;
}

void app_huddle_leave(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_joined) {
        return;
    }
    if (h->huddle_id != 0 && state->transport != NULL) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_HUDDLE_LEAVE;
        cmd.data.huddle_leave.huddle_id = h->huddle_id;
        app_send_command(state, &cmd);
    }
    huddle_reset_joined(state);
}

void app_huddle_sync_flags(AppState *state, uint8_t flags) {
    if (state->huddle.self_flags == flags) {
        return;
    }
    state->huddle.self_flags = flags;
    huddle_refresh_derived_flags(state);
    huddle_send_state(state);
    state->needs_redraw = true;
}

void app_huddle_toggle_mute(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_joined) {
        return;
    }
    uint8_t flags = h->self_flags ^ (uint8_t)PROTO_HUDDLE_MUTED;
    call_engine_set_muted(h->engine, (flags & PROTO_HUDDLE_MUTED) != 0);
    app_huddle_sync_flags(state, flags);
}

void app_huddle_toggle_video(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (h->is_media_running) {
        call_engine_set_camera(h->engine, !h->snap.cam_enabled);
    }
}

void app_huddle_toggle_screen_share(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (h->is_media_running) {
        call_engine_set_screen_share(h->engine, !h->snap.screen_enabled);
    }
}

static bool huddle_recording_path(const AppState *state, char *out, size_t cap) {
    int dir_len = snprintf(out, cap, "%s/recordings", state->config.data_dir);
    if (dir_len < 0 || (size_t)dir_len >= cap) {
        return false;
    }
    (void)plat_mkdir_private(out);
    int path_len = snprintf(out, cap, "%s/recordings/huddle-%llu-%lld.mkv", state->config.data_dir,
                            (unsigned long long)state->huddle.huddle_id, (long long)time(NULL));
    return path_len >= 0 && (size_t)path_len < cap;
}

void app_huddle_toggle_recording(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_media_running) {
        return;
    }
    if ((h->self_flags & PROTO_HUDDLE_RECORDING) != 0) {
        call_engine_stop_recording(h->engine);
        app_huddle_sync_flags(state, h->self_flags & (uint8_t)~PROTO_HUDDLE_RECORDING);
        return;
    }
    char path[APP_MAX_PATH_BYTES];
    if (!huddle_recording_path(state, path, sizeof(path))) {
        return;
    }
    CallRecorder *recorder = NULL;
    if (call_recorder_open(path, CALL_AUDIO_RATE, 0u, 0u, &recorder) != ERR_OK) {
        return;
    }
    call_engine_start_recording(h->engine, &recorder);
    app_huddle_sync_flags(state, h->self_flags | (uint8_t)PROTO_HUDDLE_RECORDING);
}

void app_huddle_toggle_blur(AppState *state) {
    state->prefs.call_background_blur = !state->prefs.call_background_blur;
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
    app_call_apply_blur(state);
    state->needs_redraw = true;
}

void app_huddle_toggle_captions(AppState *state) {
    state->prefs.call_live_captions = !state->prefs.call_live_captions;
    state->huddle.captions.enabled = state->prefs.call_live_captions;
    if (!state->huddle.captions.enabled) {
        captions_clear(&state->huddle.captions);
    }
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
    state->needs_redraw = true;
}

void app_huddle_open_thread(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_joined || h->thread_id == 0) {
        return;
    }
    app_thread_open(state, h->channel_id, h->thread_id);
}

void app_huddle_load_calendar(AppState *state, const char *ics_path) {
    if (ics_path == NULL || ics_path[0] == '\0') {
        return;
    }
    ErrCode err = calendar_load_file(ics_path, &state->huddle.calendar);
    if (err == ERR_OK) {
        state->huddle.calendar_loaded = true;
        if (ics_path != state->prefs.calendar_ics_path) {
            snprintf(state->prefs.calendar_ics_path, sizeof(state->prefs.calendar_ics_path), "%s",
                     ics_path);
        }
        (void)ui_prefs_save(state->prefs_path, &state->prefs);
    }
    state->needs_redraw = true;
}

static const ProtoHuddleMember *huddle_find_member(const AppHuddleRoom *room, uint64_t user_id) {
    for (uint8_t i = 0; i < room->count; i++) {
        if (room->members[i].user_id == user_id) {
            return &room->members[i];
        }
    }
    return NULL;
}

static bool huddle_has_same_key(const AppHuddleRoom *room, uint64_t user_id, const uint8_t key[PROTO_KEY_BYTES]) {
    const ProtoHuddleMember *member = huddle_find_member(room, user_id);
    return member != NULL && memcmp(member->media_pubkey, key, PROTO_KEY_BYTES) == 0;
}

static bool huddle_is_taken_over(const AppState *state, const AppHuddleRoom *room) {
    const AppHuddle *h = &state->huddle;
    if (h->relay_udp_port == 0 || h->media == NULL) {
        return false;
    }
    uint8_t own_key[PROTO_KEY_BYTES];
    huddle_media_public_key(h->media, own_key);
    return !huddle_has_same_key(room, state->self_user_id, own_key);
}

static void huddle_apply_relay(AppState *state, const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    uint16_t port = evt->data.huddle_participants.relay_udp_port;
    const uint8_t *token = evt->data.huddle_participants.relay_token;
    if (port == 0) {
        return;
    }
    if (h->relay_udp_port != port || memcmp(h->relay_token, token, PROTO_RELAY_TOKEN_BYTES) != 0) {
        app_huddle_media_stop(state);
        h->relay_udp_port = port;
        memcpy(h->relay_token, token, PROTO_RELAY_TOKEN_BYTES);
        app_huddle_media_start(state);
    }
}

static void huddle_apply_joined_room(AppState *state, const AppHuddleRoom *room, const AppHuddleRoom *before,
                                     const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    if (room->huddle_id == 0 || room->count == 0 || huddle_is_taken_over(state, room)) {
        huddle_reset_joined(state);
        return;
    }
    bool is_id_new = h->huddle_id != room->huddle_id;
    h->huddle_id = room->huddle_id;
    if (room->thread_id != 0) {
        h->thread_id = room->thread_id;
    }
    for (uint8_t i = 0; i < before->count; i++) {
        const ProtoHuddleMember *old = &before->members[i];
        if (old->user_id != state->self_user_id && !huddle_has_same_key(room, old->user_id, old->media_pubkey)) {
            huddle_media_remove_peer(h->media, old->user_id);
        }
    }
    ErrCode err = is_id_new ? huddle_media_bind(h->media, h->huddle_id) : huddle_media_rotate(h->media);
    if (err != ERR_OK) {
        app_huddle_leave(state);
        return;
    }
    huddle_distribute_keys(state, room);
    call_engine_force_keyframe(h->engine);
    huddle_apply_relay(state, evt);
    huddle_refresh_derived_flags(state);
}

static void huddle_on_participants(AppState *state, const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    AppHuddleRoom *room = huddle_find_or_alloc_room(h, evt->data.huddle_participants.channel_id);
    if (room == NULL) {
        return;
    }
    AppHuddleRoom before = *room;
    room->huddle_id = evt->data.huddle_participants.huddle_id;
    room->thread_id = evt->data.huddle_participants.thread_id;
    room->count = evt->data.huddle_participants.count;
    memcpy(room->members, evt->data.huddle_participants.members, sizeof(ProtoHuddleMember) * room->count);
    room->is_active = room->count > 0;
    if (h->is_joined && h->channel_id == room->channel_id) {
        huddle_apply_joined_room(state, room, &before, evt);
    }
    state->needs_redraw = true;
}

static void huddle_on_state(AppState *state, const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    for (uint32_t i = 0; i < APP_MAX_HUDDLE_ROOMS; i++) {
        AppHuddleRoom *room = &h->rooms[i];
        if (!room->is_active || room->huddle_id != evt->data.huddle_state.huddle_id) {
            continue;
        }
        if (evt->data.huddle_state.thread_id != 0) {
            room->thread_id = evt->data.huddle_state.thread_id;
        }
        for (uint8_t m = 0; m < room->count; m++) {
            if (room->members[m].user_id == evt->data.huddle_state.user_id) {
                room->members[m].state_flags = evt->data.huddle_state.state_flags;
            }
        }
        if (h->is_joined && h->huddle_id == room->huddle_id) {
            h->thread_id = (room->thread_id != 0) ? room->thread_id : h->thread_id;
            huddle_refresh_derived_flags(state);
        }
        state->needs_redraw = true;
        return;
    }
}

static void huddle_on_key(AppState *state, const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    const AppHuddleRoom *room = huddle_find_room_by_channel(h, h->channel_id);
    if (!h->is_joined || h->huddle_id != evt->data.huddle_key.huddle_id || room == NULL) {
        return;
    }
    const ProtoHuddleMember *sender = huddle_find_member(room, evt->data.huddle_key.sender_id);
    if (sender == NULL) {
        return;
    }
    ErrCode err = huddle_media_install_key(h->media, sender->user_id, sender->media_pubkey,
                                           evt->data.huddle_key.sealed_key);
    if (err != ERR_OK) {
        LOG_WARN("huddle key refused: %s", err_str(err));
    }
}

void app_huddle_on_net_event(AppState *state, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_HUDDLE_PARTICIPANTS: huddle_on_participants(state, evt); break;
    case NET_EVT_HUDDLE_STATE:        huddle_on_state(state, evt); break;
    case NET_EVT_HUDDLE_KEY:          huddle_on_key(state, evt); break;
    default:                          break;
    }
}

bool app_huddle_on_server_error(AppState *state, ErrCode code) {
    bool is_refusal = code == ERR_NO_SUCH_CALL || code == ERR_LIMIT_REACHED || code == ERR_FORBIDDEN ||
                      code == ERR_ARCHIVED || code == ERR_RATE_LIMITED;
    if (is_refusal && state->huddle.is_joined && state->huddle.relay_udp_port == 0) {
        app_huddle_leave(state);
    }
    return false;
}

void app_huddle_on_connection_change(AppState *state, bool is_online) {
    if (!is_online) {
        huddle_reset_joined(state);
        memset(state->huddle.rooms, 0, sizeof(state->huddle.rooms));
    }
}
