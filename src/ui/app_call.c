// Voice & video call controller (Part 6). Bridges hub signaling, the real-time
// CallEngine, hardware hot-plug events, and UI video textures.

#include <stdio.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app.h"

static void app_call_destroy_textures(AppCall *c) {
    if (c->local_tex != NULL) {
        SDL_DestroyTexture(c->local_tex);
        c->local_tex = NULL;
    }
    if (c->remote_tex != NULL) {
        SDL_DestroyTexture(c->remote_tex);
        c->remote_tex = NULL;
    }
    c->local_tex_w = 0;
    c->local_tex_h = 0;
    c->local_tex_gen = 0;
    c->remote_tex_w = 0;
    c->remote_tex_h = 0;
    c->remote_tex_gen = 0;
}

static void app_call_reset_state(AppState *state) {
    AppCall *c = &state->call;
    call_engine_stop(c->engine);
    app_call_destroy_textures(c);
    crypto_wipe(c->incoming_relay_token, sizeof(c->incoming_relay_token));
    c->state = CALL_STATE_IDLE;
    c->call_id = 0;
    c->channel_id = 0;
    c->peer_user_id = 0;
    c->is_caller = false;
    c->want_video = false;
    c->incoming_peer_ip_be = 0;
    c->incoming_peer_udp_port = 0;
    c->incoming_relay_udp_port = 0;
    c->incoming_relay_only = false;
    c->peer_is_muted = false;
    c->peer_has_video = false;
    c->peer_is_speaking = false;
    c->sent_muted = false;
    c->sent_video = false;
    c->sent_speaking = false;
    c->connected_at_ms = 0;
    memset(&c->snap, 0, sizeof(c->snap));
    state->needs_redraw = true;
}

ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata) {
    AppCall *c = &state->call;
    memset(c, 0, sizeof(*c));
    c->frame_copy_buf = bigbuf_alloc(CALL_I420_MAX_BYTES);
    if (c->frame_copy_buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = call_engine_create(wake_fn, wake_userdata, &c->engine);
    if (err != ERR_OK) {
        bigbuf_free(c->frame_copy_buf);
        c->frame_copy_buf = NULL;
        return err;
    }
    // Part 22: devices are listed when a device picker opens (every one
    // calls app_call_refresh_devices), not here: listing initializes SDL's
    // audio and camera subsystems, which took 100-500 ms of every cold start.
    // Calls open the system default devices until one is picked.
    return ERR_OK;
}

void app_call_shutdown(AppState *state) {
    AppCall *c = &state->call;
    if (c->state != CALL_STATE_IDLE && c->call_id != 0 && state->transport != NULL) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_CALL_HANGUP;
        cmd.data.call_hangup.call_id = c->call_id;
        cmd.data.call_hangup.reason = PROTO_CALL_END_NORMAL;
        app_send_command(state, &cmd);
    }
    app_call_destroy_textures(c);
    call_engine_destroy(&c->engine);
    bigbuf_free(c->frame_copy_buf);
    c->frame_copy_buf = NULL;
    crypto_wipe(c->incoming_relay_token, sizeof(c->incoming_relay_token));
    c->state = CALL_STATE_IDLE;
}

// ===========================================================================
// User actions
// ===========================================================================

void app_call_start(AppState *state, bool want_video) {
    AppCall *c = &state->call;
    if (c->engine == NULL) {
        return;
    }
    if (c->state != CALL_STATE_IDLE) {
        app_notice(state, "You are already on a call.");
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Cannot start a call while offline.");
        return;
    }
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL) {
        return;
    }
    if (ch->dm_peer_id == state->self_user_id) {
        app_notice(state, "You cannot call yourself.");
        return;
    }
    uint8_t pubkey[PROTO_KEY_BYTES];
    uint32_t local_ip = 0;
    uint16_t udp_port = 0;
    ErrCode err = call_engine_prepare_outgoing(c->engine, c->relay_only_pref, pubkey,
                                               &local_ip, &udp_port);
    if (err != ERR_OK) {
        app_notice(state, "Could not start call (%s).", err_str(err));
        return;
    }
    c->state = CALL_STATE_OUTGOING;
    c->channel_id = ch->id;
    c->peer_user_id = ch->dm_peer_id;  // 0 for named channel until someone accepts.
    c->is_caller = true;
    c->want_video = want_video;

    NetCommand cmd = {0};
    cmd.type = NET_CMD_CALL_START;
    cmd.data.call_start.channel_id = ch->id;
    cmd.data.call_start.want_video = want_video;
    cmd.data.call_start.relay_only = c->relay_only_pref;
    memcpy(cmd.data.call_start.media_pubkey, pubkey, PROTO_KEY_BYTES);
    cmd.data.call_start.local_ip_be = local_ip;
    cmd.data.call_start.udp_port = udp_port;
    app_send_command(state, &cmd);
    state->needs_redraw = true;
}

void app_call_accept(AppState *state, bool want_video) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->state != CALL_STATE_INCOMING || c->call_id == 0) {
        return;
    }
    uint8_t pubkey[PROTO_KEY_BYTES];
    uint32_t local_ip = 0;
    uint16_t udp_port = 0;
    bool effective_relay = c->relay_only_pref || c->incoming_relay_only;
    ErrCode err = call_engine_prepare_answer(c->engine, effective_relay, pubkey,
                                             &local_ip, &udp_port);
    if (err != ERR_OK) {
        app_notice(state, "Could not answer call (%s).", err_str(err));
        app_call_hangup(state, PROTO_CALL_END_DECLINED);
        return;
    }
    c->want_video = want_video;
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CALL_ACCEPT;
    cmd.data.call_accept.call_id = c->call_id;
    cmd.data.call_accept.want_video = want_video;
    cmd.data.call_accept.relay_only = effective_relay;
    memcpy(cmd.data.call_accept.media_pubkey, pubkey, PROTO_KEY_BYTES);
    cmd.data.call_accept.local_ip_be = local_ip;
    cmd.data.call_accept.udp_port = udp_port;
    app_send_command(state, &cmd);
    state->needs_redraw = true;
}

void app_call_hangup(AppState *state, ProtoCallEndReason reason) {
    AppCall *c = &state->call;
    if (c->state == CALL_STATE_IDLE) {
        return;
    }
    uint64_t call_id = c->call_id;
    app_call_reset_state(state);
    if (call_id != 0 && state->conn_status == CONN_STATUS_ONLINE) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_CALL_HANGUP;
        cmd.data.call_hangup.call_id = call_id;
        cmd.data.call_hangup.reason = reason;
        app_send_command(state, &cmd);
    }
}

void app_call_toggle_mute(AppState *state) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->state != CALL_STATE_ACTIVE) {
        return;
    }
    call_engine_set_muted(c->engine, !c->snap.is_muted);
    c->snap = call_engine_snapshot(c->engine);
    state->needs_redraw = true;
}

void app_call_toggle_camera(AppState *state) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->state != CALL_STATE_ACTIVE) {
        return;
    }
    bool next = !c->snap.cam_enabled;
    call_engine_set_camera(c->engine, next);
    if (!next && c->local_tex != NULL) {
        SDL_DestroyTexture(c->local_tex);
        c->local_tex = NULL;
        c->local_tex_w = 0;
        c->local_tex_h = 0;
    }
    c->snap = call_engine_snapshot(c->engine);
    state->needs_redraw = true;
}

void app_call_toggle_screen_share(AppState *state) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->state != CALL_STATE_ACTIVE) {
        return;
    }
    bool next = !c->snap.screen_enabled;
    call_engine_set_screen_share(c->engine, next);
    if (!next && !c->snap.cam_enabled && c->local_tex != NULL) {
        SDL_DestroyTexture(c->local_tex);
        c->local_tex = NULL;
        c->local_tex_w = 0;
        c->local_tex_h = 0;
    }
    c->snap = call_engine_snapshot(c->engine);
    state->needs_redraw = true;
}

void app_call_toggle_blur(AppState *state) {
    AppCall *c = &state->call;
    state->prefs.call_background_blur = !state->prefs.call_background_blur;
    (void)ui_prefs_save(state->prefs_path, &state->prefs);
    if (c->engine != NULL) {
        call_engine_set_blur(c->engine, state->prefs.call_background_blur);
        c->snap = call_engine_snapshot(c->engine);
    }
    state->needs_redraw = true;
}

void app_call_toggle_relay_only(AppState *state) {
    AppCall *c = &state->call;
    c->relay_only_pref = !c->relay_only_pref;
    if (c->engine != NULL) {
        call_engine_set_relay_only(c->engine, c->relay_only_pref);
        c->snap = call_engine_snapshot(c->engine);
    }
    app_notice(state, c->relay_only_pref
                          ? "Relay-Only privacy mode ON (your IP address stays hidden)."
                          : "Relay-Only privacy mode OFF (direct P2P allowed).");
}

void app_call_refresh_devices(AppState *state) {
    call_engine_list_devices(&state->call.devices);
    state->needs_redraw = true;
}

void app_call_select_mic(AppState *state, uint32_t index) {
    AppCall *c = &state->call;
    if (c->engine == NULL || index >= c->devices.mic_count) {
        return;
    }
    uint32_t mic = 0, spk = 0, cam = 0;
    call_engine_selected_devices(c->engine, &mic, &spk, &cam);
    call_engine_select_devices(c->engine, c->devices.mics[index].id, spk, cam);
    state->needs_redraw = true;
}

void app_call_select_speaker(AppState *state, uint32_t index) {
    AppCall *c = &state->call;
    if (c->engine == NULL || index >= c->devices.speaker_count) {
        return;
    }
    uint32_t mic = 0, spk = 0, cam = 0;
    call_engine_selected_devices(c->engine, &mic, &spk, &cam);
    call_engine_select_devices(c->engine, mic, c->devices.speakers[index].id, cam);
    state->needs_redraw = true;
}

void app_call_select_camera(AppState *state, uint32_t index) {
    AppCall *c = &state->call;
    if (c->engine == NULL || index >= c->devices.camera_count) {
        return;
    }
    uint32_t mic = 0, spk = 0, cam = 0;
    call_engine_selected_devices(c->engine, &mic, &spk, &cam);
    call_engine_select_devices(c->engine, mic, spk, c->devices.cameras[index].id);
    state->needs_redraw = true;
}

// ===========================================================================
// Network signaling events
// ===========================================================================

static void app_call_on_ring(AppState *state, const NetEvent *evt) {
    AppCall *c = &state->call;
    if (evt->data.call_ring.caller_id == state->self_user_id) {
        // Hub confirmation of our outgoing call with its call_id.
        if (c->state == CALL_STATE_OUTGOING) {
            c->call_id = evt->data.call_ring.call_id;
            c->incoming_relay_udp_port = evt->data.call_ring.relay_udp_port;
            memcpy(c->incoming_relay_token, evt->data.call_ring.relay_token,
                   PROTO_RELAY_TOKEN_BYTES);
        }
        return;
    }
    if (c->state != CALL_STATE_IDLE) {
        // Already busy on another call; decline politely.
        NetCommand cmd = {0};
        cmd.type = NET_CMD_CALL_HANGUP;
        cmd.data.call_hangup.call_id = evt->data.call_ring.call_id;
        cmd.data.call_hangup.reason = PROTO_CALL_END_BUSY;
        app_send_command(state, &cmd);
        return;
    }
    c->state = CALL_STATE_INCOMING;
    c->call_id = evt->data.call_ring.call_id;
    c->channel_id = evt->data.call_ring.channel_id;
    c->peer_user_id = evt->data.call_ring.caller_id;
    c->is_caller = false;
    c->want_video = evt->data.call_ring.want_video;
    c->incoming_relay_only = evt->data.call_ring.relay_only;
    memcpy(c->incoming_pubkey, evt->data.call_ring.media_pubkey, PROTO_KEY_BYTES);
    c->incoming_peer_ip_be = evt->data.call_ring.peer_ip_be;
    c->incoming_peer_udp_port = evt->data.call_ring.peer_udp_port;
    c->incoming_relay_udp_port = evt->data.call_ring.relay_udp_port;
    memcpy(c->incoming_relay_token, evt->data.call_ring.relay_token, PROTO_RELAY_TOKEN_BYTES);
}

static void app_call_on_answered(AppState *state, const NetEvent *evt) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->call_id != evt->data.call_answered.call_id ||
        (c->state != CALL_STATE_OUTGOING && c->state != CALL_STATE_INCOMING)) {
        return;
    }
    if (c->is_caller) {
        c->peer_user_id = evt->data.call_answered.callee_id;
    }
    CallActiveParams params = {0};
    params.call_id = c->call_id;
    params.is_caller = c->is_caller;
    params.want_video = c->want_video;
    params.relay_only = evt->data.call_answered.relay_only || c->relay_only_pref;
    memcpy(params.peer_pubkey, evt->data.call_answered.media_pubkey, PROTO_KEY_BYTES);
    params.peer_ip_be = evt->data.call_answered.peer_ip_be;
    params.peer_udp_port = evt->data.call_answered.peer_udp_port;
    params.hub_host = state->config.server_host;
    params.relay_udp_port = evt->data.call_answered.relay_udp_port;
    memcpy(params.relay_token, evt->data.call_answered.relay_token, PROTO_RELAY_TOKEN_BYTES);

    ErrCode err = call_engine_start_active(c->engine, &params);
    if (err != ERR_OK) {
        app_notice(state, "Could not start encrypted media (%s).", err_str(err));
        app_call_hangup(state, PROTO_CALL_END_NORMAL);
        return;
    }
    c->state = CALL_STATE_ACTIVE;
    c->connected_at_ms = SDL_GetTicks();
    c->peer_has_video = evt->data.call_answered.want_video;
    c->snap = call_engine_snapshot(c->engine);
    state->notice[0] = '\0';  // Clears the call-setup notice.
    state->needs_redraw = true;
}

static const char *app_call_end_label(ProtoCallEndReason reason) {
    switch (reason) {
    case PROTO_CALL_END_NORMAL:   return "Call ended.";
    case PROTO_CALL_END_DECLINED: return "Call declined.";
    case PROTO_CALL_END_BUSY:     return "User is busy on another call.";
    case PROTO_CALL_END_TIMEOUT:  return "No answer.";
    case PROTO_CALL_END_DROPPED:  return "Call dropped (peer disconnected).";
    }
    return "Call ended.";
}

void app_call_on_net_event(AppState *state, const NetEvent *evt) {
    AppCall *c = &state->call;
    switch (evt->type) {
    case NET_EVT_CALL_RING:
        app_call_on_ring(state, evt);
        break;
    case NET_EVT_CALL_ANSWERED:
        app_call_on_answered(state, evt);
        break;
    case NET_EVT_CALL_ENDED:
        if (c->call_id == evt->data.call_ended.call_id && c->state != CALL_STATE_IDLE) {
            app_call_reset_state(state);
            app_notice(state, "%s", app_call_end_label(evt->data.call_ended.reason));
        }
        break;
    case NET_EVT_CALL_STATE:
        if (c->state == CALL_STATE_ACTIVE && c->call_id == evt->data.call_state.call_id) {
            c->peer_is_muted = evt->data.call_state.is_muted;
            c->peer_has_video = evt->data.call_state.has_video;
            c->peer_is_speaking = evt->data.call_state.is_speaking;
        }
        break;
    default:
        break;
    }
}

bool app_call_on_server_error(AppState *state, ErrCode code) {
    if (code != ERR_CALL_BUSY && code != ERR_NO_SUCH_CALL && code != ERR_PEER_OFFLINE) {
        return false;
    }
    if (state->call.state == CALL_STATE_OUTGOING || state->call.state == CALL_STATE_INCOMING) {
        app_call_reset_state(state);
    }
    app_notice(state, "Call failed: %s.", err_str(code));
    return true;
}

void app_call_on_connection_change(AppState *state, bool is_online) {
    if (!is_online && state->call.state != CALL_STATE_IDLE) {
        app_call_reset_state(state);
        app_notice(state, "Call ended (disconnected from server).");
    }
}

// ===========================================================================
// Per-frame drain, video texture upload & hot-plug events
// ===========================================================================

static void app_call_upload_video(AppState *state, bool is_local) {
    AppCall *c = &state->call;
    if (c->engine == NULL || c->frame_copy_buf == NULL || state->renderer == NULL) {
        return;
    }
    SDL_Texture **tex = is_local ? &c->local_tex : &c->remote_tex;
    uint32_t *tex_w = is_local ? &c->local_tex_w : &c->remote_tex_w;
    uint32_t *tex_h = is_local ? &c->local_tex_h : &c->remote_tex_h;
    uint32_t *tex_gen = is_local ? &c->local_tex_gen : &c->remote_tex_gen;

    uint32_t w = 0, h = 0, gen = 0;
    if (!call_engine_copy_video_frame(c->engine, is_local, *tex_gen, c->frame_copy_buf,
                                      CALL_I420_MAX_BYTES, &w, &h, &gen)) {
        return;
    }
    if (*tex == NULL || *tex_w != w || *tex_h != h) {
        if (*tex != NULL) {
            SDL_DestroyTexture(*tex);
        }
        *tex = SDL_CreateTexture(state->renderer, SDL_PIXELFORMAT_IYUV,
                                 SDL_TEXTUREACCESS_STREAMING, (int)w, (int)h);
        *tex_w = (*tex != NULL) ? w : 0u;
        *tex_h = (*tex != NULL) ? h : 0u;
    }
    if (*tex != NULL) {
        size_t y_bytes = (size_t)w * (size_t)h;
        size_t uv_bytes = (size_t)(w / 2u) * (size_t)(h / 2u);
        SDL_UpdateYUVTexture(*tex, NULL, c->frame_copy_buf, (int)w,
                             c->frame_copy_buf + y_bytes, (int)(w / 2u),
                             c->frame_copy_buf + y_bytes + uv_bytes, (int)(w / 2u));
        *tex_gen = gen;
        state->needs_redraw = true;
    }
}

void app_call_drain(AppState *state) {
    AppCall *c = &state->call;
    if (c->engine == NULL) {
        return;
    }
    char notice[CALL_NOTICE_BYTES];
    if (call_engine_pop_notice(c->engine, notice)) {
        app_notice(state, "%s", notice);
    }
    if (c->state != CALL_STATE_ACTIVE) {
        return;
    }
    CallSnapshot next = call_engine_snapshot(c->engine);
    bool visual_changed = next.is_local_speaking != c->snap.is_local_speaking ||
                          next.is_remote_speaking != c->snap.is_remote_speaking ||
                          next.is_muted != c->snap.is_muted ||
                          next.cam_enabled != c->snap.cam_enabled ||
                          next.is_mic_hw_open != c->snap.is_mic_hw_open ||
                          next.is_cam_hw_open != c->snap.is_cam_hw_open ||
                          next.using_relay != c->snap.using_relay ||
                          next.quality != c->snap.quality ||
                          next.rtt_ms != c->snap.rtt_ms;
    c->snap = next;
    if (visual_changed) {
        state->needs_redraw = true;
    }
    app_call_upload_video(state, true);
    app_call_upload_video(state, false);

    // Sync mute / camera / speaking badge to peer over signaling when changed.
    if (c->call_id != 0 &&
        (next.is_muted != c->sent_muted || next.cam_enabled != c->sent_video ||
         next.is_local_speaking != c->sent_speaking)) {
        c->sent_muted = next.is_muted;
        c->sent_video = next.cam_enabled;
        c->sent_speaking = next.is_local_speaking;
        NetCommand cmd = {0};
        cmd.type = NET_CMD_CALL_MEDIA_STATE;
        cmd.data.call_media_state.call_id = c->call_id;
        cmd.data.call_media_state.is_muted = c->sent_muted;
        cmd.data.call_media_state.has_video = c->sent_video;
        cmd.data.call_media_state.is_speaking = c->sent_speaking;
        app_send_command(state, &cmd);
    }
}

void app_call_on_sdl_event(AppState *state, const SDL_Event *event) {
    AppCall *c = &state->call;
    if (c->engine == NULL) {
        return;
    }
    switch (event->type) {
    case SDL_EVENT_AUDIO_DEVICE_REMOVED:
        call_engine_on_audio_device_removed(c->engine, (uint32_t)event->adevice.which);
        if (state->modal == MODAL_CALL_DEVICES) {
            app_call_refresh_devices(state);
        }
        break;
    case SDL_EVENT_AUDIO_DEVICE_ADDED:
        if (state->modal == MODAL_CALL_DEVICES) {
            app_call_refresh_devices(state);
        }
        break;
    case SDL_EVENT_CAMERA_DEVICE_REMOVED:
        call_engine_on_camera_device_removed(c->engine, (uint32_t)event->cdevice.which);
        if (state->modal == MODAL_CALL_DEVICES) {
            app_call_refresh_devices(state);
        }
        break;
    case SDL_EVENT_CAMERA_DEVICE_ADDED:
        if (state->modal == MODAL_CALL_DEVICES) {
            app_call_refresh_devices(state);
        }
        break;
    case SDL_EVENT_CAMERA_DEVICE_APPROVED:
        call_engine_on_camera_permission(c->engine, true);
        break;
    case SDL_EVENT_CAMERA_DEVICE_DENIED:
        call_engine_on_camera_permission(c->engine, false);
        break;
    default:
        break;
    }
}

bool app_call_is_animating(const AppState *state) {
    return state->call.state == CALL_STATE_ACTIVE;
}
