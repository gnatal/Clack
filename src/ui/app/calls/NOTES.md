# `src/ui/app/calls/` Notes

Calls and huddles.

## `app_call.c`
- **File overview:** Voice & video call controller (Part 6). Bridges hub signaling, the real-time CallEngine, hardware hot-plug events, and UI video textures.
- `static bool app_call_ensure(AppState *state) {` — Allocates `frame_copy_buf` (`bigbuf_alloc`) and creates `CallEngine` lazily on the first call start, accept, or device selection instead of during account open, keeping text-only sessions free of call buffers and engine allocations.
- `return ERR_OK;` — Part 22: devices are listed when a device picker opens (every one calls app_call_refresh_devices), not here: listing initializes SDL's audio and camera subsystems, which took 100-500 ms of every cold start. Calls open the system default devices until one is picked.
- `void app_call_start(AppState *state, bool want_video) {` — User actions
- `app_huddle_leave(state);` — A call and a huddle would both hold the microphone.
- `bool app_call_store_frame(SDL_Renderer *renderer,` — Shared with huddles.
- `c->peer_user_id = ch->dm_peer_id;` — 0 for named channel until someone accepts.
- `static void app_call_on_ring(AppState *state, const NetEvent *evt) {` — Network signaling events
- `if (c->state == CALL_STATE_OUTGOING) {` — Hub confirmation of our outgoing call with its call_id.
- `NetCommand cmd = {0};` — Already busy on another call; decline politely.
- `static void app_call_upload_video(AppState *state, bool is_local) {` — Per-frame drain, video texture upload & hot-plug events
- `if (c->snap.screen_enabled && !next.screen_enabled && !next.cam_enabled) {` — The system can end a share (its own stop button, a closed window), so the preview is dropped here too, not only on our button.
- `if (c->call_id != 0 &&` — Sync mute / camera / speaking badge to peer over signaling when changed.

## `app_call_draw.c`
- **File overview:** Drawing on a shared screen in a 1:1 call. Only the viewer draws, so the author says which picture a stroke belongs to: ours go on the peer's screen, the peer's go on ours.
- `call_draw_start_stroke(state, norm_x, norm_y);` — In `app_call_draw_update`: a stroke is full at `ANNOTATE_MAX_POINTS`, so the drag goes on in a new one from the same point. Otherwise its last segment would just stretch into a straight line.
- `owned.sender_id = c->peer_user_id;` — The author comes from the call, never from the wire.
- `if (c->state != CALL_STATE_ACTIVE || !c->snap.screen_enabled) {` — A peer cannot put strokes on us when we are not sharing.
- `void app_call_drawings_tick(AppState *state) {` — Runs every frame of an active call: takes received strokes, drops those whose share ended, and fades the rest.

## `app_call_state.h`
- **File overview:** Voice/video 1:1 calls (Part 6, app_call.c) and Group Huddles, screen sharing, recording, captions & calendar state (Part 19, app_huddle.c), owned by AppState on the main thread.
- `typedef struct {` — Voice & video call state (Part 6, app_call.c).
- `bool relay_only_pref;` — Privacy mode: hide IP; relay encrypted UDP via hub.
- `#define APP_MAX_HUDDLE_ROOMS 32u` — Part 19: Group Huddles, Screen Sharing, Recording, Captions & Calendar.
- `ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);` — Calls (app_call.c, Part 6): voice/video state, signaling, devices, hot-plug.
- `void app_huddle_init(AppState *state);` — Group Huddles, Screen Sharing & Call Polish (app_huddle.c, Part 19).

## `app_captions.c`
- **File overview:** Live captions in a huddle: starts and stops the `CaptionEngine` with the huddle's media, names the speakers and expires old lines.
- `void app_captions_start(AppState *state) {` — Safe to call any time; it restarts. Runs when media starts, captions are toggled or a model is chosen, so installing `whisper-cli` and toggling is enough.
- `huddle_media_set_captions(h->media, NULL);` — Detach before destroying: the call thread may be pushing sound.

## `app_huddle.c`
- `if (ics_path != state->prefs.calendar_ics_path) {` — `app_huddle_init` reloads the saved path by passing the pref itself; copying it onto itself with `snprintf` is undefined.
- **File overview:** Group Huddles, Screen Sharing, Local Recording, On-Device Captions & Calendar Integration controller (Part 19).
- `ErrCode err = is_id_new ? huddle_media_bind(h->media, h->huddle_id) : huddle_media_rotate(h->media);` — The id is new only for whoever started the huddle. Binding keeps the keypair: its public key went out with the START packet, and a new one would make every key sealed to us unreadable.
- `for (uint8_t i = 0; i < before->count; i++) {` — Wipes the keys of members who left, or who came back with another public key, before our own key rotates.
- `static bool huddle_is_taken_over(const AppState *state, const AppHuddleRoom *room) {` — The hub keeps one slot per user. When the same user joins from another device, the slot holds that device's key, so this one leaves without a LEAVE packet, which would remove the other. Checked only after our own relay token arrived: before that, our join may still be on its way.
- `bool app_huddle_on_server_error(AppState *state, ErrCode code) {` — A refused start or join must not leave the panel open. Always returns false so the usual error handling still runs.
- `if (room->members[i].user_id == state->self_user_id) {` — Our own flags are known here; the hub's echo of them is late.

## `app_huddle_media.c`
- **File overview:** Connects a huddle to its `CallEngine`: starts it when the relay token arrives, and every frame copies new pictures into textures and turns the engine's real camera and screen state into the flags sent to the others.
- `if (params.is_muted) {` — Mute can be pressed before the hub answered; the others are told now.
- `void app_huddle_media_close(AppState *state) {` — The engine borrows `HuddleMedia`, so it is stopped and destroyed first.
- `view.has_video = view.has_video && (member->state_flags` — The flag hides a camera that was turned off at once, without waiting for its last frame to go stale.
