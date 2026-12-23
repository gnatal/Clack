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

static void huddle_refresh_derived_flags(AppHuddle *h) {
    h->any_recording = (h->self_flags & PROTO_HUDDLE_RECORDING) != 0;
    h->sharing_user_id = ((h->self_flags & PROTO_HUDDLE_SCREEN) != 0) ? 1u : 0u;
    const AppHuddleRoom *room = huddle_find_room_by_channel(h, h->channel_id);
    if (room == NULL) {
        return;
    }
    for (uint8_t i = 0; i < room->count; i++) {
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
    if (h->crypto == NULL || room == NULL || state->transport == NULL) {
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
        cmd.data.huddle_key.epoch = group_media_crypto_epoch(h->crypto);
        if (group_media_crypto_seal_key(h->crypto, m->media_pubkey,
                                        cmd.data.huddle_key.sealed_key) == ERR_OK) {
            app_send_command(state, &cmd);
        }
    }
}

static void huddle_reset_joined(AppState *state) {
    AppHuddle *h = &state->huddle;
    call_recorder_close(&h->recorder);
    screen_capture_close(&h->screen_cap);
    group_media_crypto_destroy(&h->crypto);
    multi_jitter_destroy(&h->jitter);
    crypto_wipe(h->relay_token, sizeof(h->relay_token));
    annotate_canvas_clear(&h->annotations);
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
    h->is_annotating = false;
    h->joined_at_ms = 0;
    state->needs_redraw = true;
}

void app_huddle_init(AppState *state) {
    AppHuddle *h = &state->huddle;
    memset(h, 0, sizeof(*h));
    annotate_canvas_init(&h->annotations);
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
        app_notice(state, "Connect to a channel to start or join a huddle.");
        return;
    }
    if (ch->dm_peer_id == state->self_user_id) {
        app_notice(state, "Cannot start a huddle in notes to self.");
        return;
    }
    AppHuddle *h = &state->huddle;
    if (h->is_joined && h->channel_id == ch->id) {
        app_huddle_leave(state);
        return;
    }
    if (h->is_joined) {
        app_huddle_leave(state);
    }
    const AppHuddleRoom *existing = app_huddle_find_channel(state, ch->id);
    uint64_t temp_id = (existing != NULL && existing->huddle_id != 0) ? existing->huddle_id : ch->id;
    ErrCode err = group_media_crypto_create(temp_id, state->self_user_id, &h->crypto);
    if (err != ERR_OK) {
        app_notice(state, "Could not initialize huddle crypto (%s).", err_str(err));
        return;
    }
    err = multi_jitter_create(&h->jitter);
    if (err != ERR_OK) {
        group_media_crypto_destroy(&h->crypto);
        app_notice(state, "Out of memory starting huddle.");
        return;
    }
    uint8_t pubkey[PROTO_KEY_BYTES];
    group_media_crypto_public_key(h->crypto, pubkey);
    h->is_joined = true;
    h->channel_id = ch->id;
    h->huddle_id = (existing != NULL) ? existing->huddle_id : 0u;
    h->thread_id = (existing != NULL) ? existing->thread_id : 0u;
    h->self_flags = 0u;
    h->joined_at_ms = (int64_t)SDL_GetTicks();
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

void app_huddle_toggle_mute(AppState *state) {
    if (!state->huddle.is_joined) {
        return;
    }
    state->huddle.self_flags ^= (uint8_t)PROTO_HUDDLE_MUTED;
    huddle_send_state(state);
    state->needs_redraw = true;
}

void app_huddle_toggle_video(AppState *state) {
    if (!state->huddle.is_joined) {
        return;
    }
    state->huddle.self_flags ^= (uint8_t)PROTO_HUDDLE_VIDEO;
    huddle_send_state(state);
    state->needs_redraw = true;
}

void app_huddle_toggle_screen_share(AppState *state) {
    AppHuddle *h = &state->huddle;
    if (!h->is_joined) {
        return;
    }
    if ((h->self_flags & PROTO_HUDDLE_SCREEN) != 0) {
        screen_capture_close(&h->screen_cap);
        h->self_flags &= (uint8_t)~PROTO_HUDDLE_SCREEN;
        huddle_refresh_derived_flags(h);
        huddle_send_state(state);
        state->needs_redraw = true;
        return;
    }
    if (!screen_capture_has_permission() && !screen_capture_request_permission()) {
        app_notice(state, "Allow Screen Recording in System Settings, then restart Clack.");
        return;
    }
    h->screen_source_count = 0;
    screen_capture_list_sources(h->screen_sources, SCREEN_MAX_SOURCES, &h->screen_source_count);
    uint64_t src_id = (h->screen_source_count > 0) ? h->screen_sources[0].id : 0u;
    bool is_win = (h->screen_source_count > 0) ? h->screen_sources[0].is_window : false;
    ErrCode err = screen_capture_open(src_id, is_win, 640u, 360u, &h->screen_cap);
    if (err != ERR_OK) {
        app_notice(state, "Could not start screen sharing (%s).", err_str(err));
        return;
    }
    h->self_flags |= (uint8_t)PROTO_HUDDLE_SCREEN;
    huddle_refresh_derived_flags(h);
    huddle_send_state(state);
    state->needs_redraw = true;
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
    if (!h->is_joined) {
        return;
    }
    if (h->recorder != NULL) {
        call_recorder_close(&h->recorder);
        h->self_flags &= (uint8_t)~PROTO_HUDDLE_RECORDING;
        huddle_refresh_derived_flags(h);
        huddle_send_state(state);
        app_notice(state, "Huddle recording saved.");
        state->needs_redraw = true;
        return;
    }
    char path[APP_MAX_PATH_BYTES];
    if (!huddle_recording_path(state, path, sizeof(path))) {
        app_notice(state, "Could not start local recording (the data folder path is too long).");
        return;
    }
    ErrCode err = call_recorder_open(path, 48000u, 0u, 0u, &h->recorder);
    if (err != ERR_OK) {
        app_notice(state, "Could not start local recording (%s).", err_str(err));
        return;
    }
    h->self_flags |= (uint8_t)PROTO_HUDDLE_RECORDING;
    huddle_refresh_derived_flags(h);
    huddle_send_state(state);
    app_notice(state, "Recording started (all participants notified).");
    state->needs_redraw = true;
}

void app_huddle_toggle_blur(AppState *state) {
    state->prefs.call_background_blur = !state->prefs.call_background_blur;
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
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
        app_notice(state, "No huddle thread linked yet.");
        return;
    }
    app_thread_open(state, h->channel_id, h->thread_id);
}

void app_huddle_clear_annotations(AppState *state) {
    annotate_canvas_clear(&state->huddle.annotations);
    state->needs_redraw = true;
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
        app_notice(state, "Loaded %u calendar event(s).", (unsigned)state->huddle.calendar.count);
    } else {
        app_notice(state, "Could not load calendar file (%s).", err_str(err));
    }
    state->needs_redraw = true;
}

void app_huddle_on_net_event(AppState *state, const NetEvent *evt) {
    AppHuddle *h = &state->huddle;
    switch (evt->type) {
    case NET_EVT_HUDDLE_PARTICIPANTS: {
        const uint64_t ch_id = evt->data.huddle_participants.channel_id;
        AppHuddleRoom *room = huddle_find_or_alloc_room(h, ch_id);
        if (room == NULL) {
            return;
        }
        bool had_prev = room->count > 0;
        uint8_t prev_count = room->count;
        ProtoHuddleMember prev_members[PROTO_HUDDLE_MAX_PARTICIPANTS];
        if (prev_count > 0) {
            memcpy(prev_members, room->members, sizeof(ProtoHuddleMember) * prev_count);
        }

        room->huddle_id = evt->data.huddle_participants.huddle_id;
        room->thread_id = evt->data.huddle_participants.thread_id;
        room->count = evt->data.huddle_participants.count;
        if (room->count > 0) {
            memcpy(room->members, evt->data.huddle_participants.members,
                   sizeof(ProtoHuddleMember) * room->count);
        } else {
            room->is_active = false;
        }

        if (h->is_joined && h->channel_id == ch_id) {
            if (room->huddle_id == 0 || room->count == 0) {
                huddle_reset_joined(state);
                return;
            }
            bool huddle_id_assigned = (h->huddle_id == 0 && room->huddle_id != 0);
            h->huddle_id = room->huddle_id;
            if (room->thread_id != 0) {
                h->thread_id = room->thread_id;
            }
            if (evt->data.huddle_participants.relay_udp_port != 0) {
                h->relay_udp_port = evt->data.huddle_participants.relay_udp_port;
                memcpy(h->relay_token, evt->data.huddle_participants.relay_token,
                       PROTO_RELAY_TOKEN_BYTES);
            }
            if (huddle_id_assigned && h->crypto != NULL) {
                group_media_crypto_destroy(&h->crypto);
                if (group_media_crypto_create(h->huddle_id, state->self_user_id, &h->crypto) == ERR_OK) {
                    huddle_distribute_keys(state, room);
                }
            } else if (had_prev && h->crypto != NULL) {
                for (uint8_t i = 0; i < prev_count; i++) {
                    bool still_here = false;
                    for (uint8_t j = 0; j < room->count; j++) {
                        if (room->members[j].user_id == prev_members[i].user_id) {
                            still_here = true;
                            break;
                        }
                    }
                    if (!still_here && prev_members[i].user_id != state->self_user_id) {
                        group_media_crypto_remove_peer(h->crypto, prev_members[i].user_id);
                        if (h->jitter != NULL) {
                            multi_jitter_remove(h->jitter, prev_members[i].user_id);
                        }
                    }
                }
                if (group_media_crypto_rotate(h->crypto) == ERR_OK) {
                    huddle_distribute_keys(state, room);
                }
            }
            huddle_refresh_derived_flags(h);
        }
        state->needs_redraw = true;
        break;
    }
    case NET_EVT_HUDDLE_STATE: {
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
                    break;
                }
            }
            if (h->is_joined && h->huddle_id == room->huddle_id) {
                if (evt->data.huddle_state.thread_id != 0) {
                    h->thread_id = evt->data.huddle_state.thread_id;
                }
                huddle_refresh_derived_flags(h);
            }
            state->needs_redraw = true;
            break;
        }
        break;
    }
    case NET_EVT_HUDDLE_KEY: {
        if (!h->is_joined || h->huddle_id != evt->data.huddle_key.huddle_id || h->crypto == NULL) {
            break;
        }
        const AppHuddleRoom *room = huddle_find_room_by_channel(h, h->channel_id);
        if (room == NULL) {
            break;
        }
        for (uint8_t i = 0; i < room->count; i++) {
            if (room->members[i].user_id == evt->data.huddle_key.sender_id) {
                (void)group_media_crypto_install_peer_key(h->crypto, evt->data.huddle_key.sender_id,
                                                          room->members[i].media_pubkey,
                                                          evt->data.huddle_key.sealed_key);
                break;
            }
        }
        break;
    }
    default:
        break;
    }
}

void app_huddle_on_connection_change(AppState *state, bool is_online) {
    if (!is_online) {
        huddle_reset_joined(state);
        memset(state->huddle.rooms, 0, sizeof(state->huddle.rooms));
    }
}
