# `src/ui/app/calls/` Notes

Calls and huddles.

## `app_call.c`
- **File overview:** Voice & video call controller (Part 6). Bridges hub signaling, the real-time CallEngine, hardware hot-plug events, and UI video textures.
- `static bool app_call_ensure(AppState *state) {` — Allocates `frame_copy_buf` (`bigbuf_alloc`) and creates `CallEngine` lazily on the first call start, accept, or device selection instead of during account open, keeping text-only sessions free of call buffers and engine allocations.
- `return ERR_OK;` — Part 22: devices are listed when a device picker opens (every one calls app_call_refresh_devices), not here: listing initializes SDL's audio and camera subsystems, which took 100-500 ms of every cold start. Calls open the system default devices until one is picked.
- `void app_call_start(AppState *state, bool want_video) {` — User actions
- `c->peer_user_id = ch->dm_peer_id;` — 0 for named channel until someone accepts.
- `static void app_call_on_ring(AppState *state, const NetEvent *evt) {` — Network signaling events
- `if (c->state == CALL_STATE_OUTGOING) {` — Hub confirmation of our outgoing call with its call_id.
- `NetCommand cmd = {0};` — Already busy on another call; decline politely.
- `static void app_call_upload_video(AppState *state, bool is_local) {` — Per-frame drain, video texture upload & hot-plug events
- `if (c->call_id != 0 &&` — Sync mute / camera / speaking badge to peer over signaling when changed.

## `app_call_state.h`
- **File overview:** Voice/video 1:1 calls (Part 6, app_call.c) and Group Huddles, screen sharing, annotations, recording, captions & calendar state (Part 19, app_huddle.c), owned by AppState on the main thread.
- `typedef struct {` — Voice & video call state (Part 6, app_call.c).
- `bool relay_only_pref;` — Privacy mode: hide IP; relay encrypted UDP via hub.
- `#define APP_MAX_HUDDLE_ROOMS 32u` — Part 19: Group Huddles, Screen Sharing, Annotations, Recording, Captions & Calendar.
- `ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);` — Calls (app_call.c, Part 6): voice/video state, signaling, devices, hot-plug.
- `void app_huddle_init(AppState *state);` — Group Huddles, Screen Sharing & Call Polish (app_huddle.c, Part 19).

## `app_huddle.c`
- `if (ics_path != state->prefs.calendar_ics_path) {` — `app_huddle_init` reloads the saved path by passing the pref itself; copying it onto itself with `snprintf` is undefined.
- **File overview:** Group Huddles, Screen Sharing, Live Annotations, Local Recording, On-Device Captions & Calendar Integration controller (Part 19).
- `if (huddle_id_assigned && h->crypto != NULL) {` — Recreate crypto bound to authoritative huddle_id if we started it with temp id.
- `for (uint8_t i = 0; i < prev_count; i++) {` — Remove departed peers and rotate Group Media Key on membership change.
