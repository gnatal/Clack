#ifndef CLACK_UI_APP_CALL_STATE_H
#define CLACK_UI_APP_CALL_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/calendar.h"
#include "core/err.h"
#include "media/call_engine.h"
#include "media/call_recorder.h"
#include "media/caption_engine.h"
#include "media/captions.h"
#include "media/screen_annotate.h"
#include "media/huddle_media.h"
#include "net/protocol.h"
#include "net/transport.h"

typedef struct AppState AppState;
typedef void (*AppWakeFn)(void *userdata);

typedef struct {
  CallEngine *engine;
  CallState state;
  uint64_t call_id;
  uint64_t channel_id;
  uint64_t peer_user_id;
  bool is_caller;
  bool want_video;
  bool relay_only_pref;
  uint8_t incoming_pubkey[PROTO_KEY_BYTES];
  uint8_t incoming_relay_token[PROTO_RELAY_TOKEN_BYTES];
  bool incoming_relay_only;
  bool peer_is_muted;
  bool peer_is_speaking;
  bool sent_muted;
  bool sent_video;
  bool sent_speaking;
  uint64_t connected_at_ms;
  CallSnapshot snap;
  SDL_Texture *local_tex;
  uint32_t local_tex_w;
  uint32_t local_tex_h;
  uint32_t local_tex_gen;
  SDL_Texture *remote_tex;
  uint32_t remote_tex_w;
  uint32_t remote_tex_h;
  uint32_t remote_tex_gen;
  uint8_t *frame_copy_buf;
  CallDeviceList devices;
  AnnotateCanvas annotations;
  AnnotateDrag annotate_drag;
  bool is_draw_tool_on;
} AppCall;

#define APP_MAX_HUDDLE_ROOMS 32u

typedef struct {
  bool is_active;
  uint64_t huddle_id;
  uint64_t channel_id;
  uint64_t thread_id;
  uint8_t count;
  ProtoHuddleMember members[PROTO_HUDDLE_MAX_PARTICIPANTS];
} AppHuddleRoom;

typedef struct {
  uint64_t user_id;
  SDL_Texture *texture;
  uint32_t width;
  uint32_t height;
  uint32_t generation;
  bool has_video;
  bool is_screen;
} AppHuddleVideo;

typedef enum {
  APP_CAPTIONS_IDLE = 0,
  APP_CAPTIONS_LISTENING,
  APP_CAPTIONS_NO_PROGRAM,
  APP_CAPTIONS_NO_MODEL,
  APP_CAPTIONS_FAILED,
} AppCaptionStatus;

typedef struct {
  AppHuddleRoom rooms[APP_MAX_HUDDLE_ROOMS];
  bool is_joined;
  uint64_t huddle_id;
  uint64_t channel_id;
  uint64_t thread_id;
  uint16_t relay_udp_port;
  uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
  uint8_t self_flags;
  uint64_t active_speaker_id;
  uint64_t sharing_user_id;
  bool any_recording;
  HuddleMedia *media;
  CallEngine *engine;
  bool is_media_running;
  bool has_media_failed;
  CallSnapshot snap;
  AppHuddleVideo videos[PROTO_HUDDLE_MAX_PARTICIPANTS];
  uint8_t *frame_buf;
  CaptionBuffer captions;
  CaptionEngine *caption_engine;
  AppCaptionStatus caption_status;
  CalendarSchedule calendar;
  bool calendar_loaded;
} AppHuddle;

ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);
void app_call_shutdown(AppState *state);
void app_call_drain(AppState *state);
void app_call_on_net_event(AppState *state, const NetEvent *evt);
bool app_call_on_server_error(AppState *state, ErrCode code);
void app_call_on_connection_change(AppState *state, bool is_online);
void app_call_on_sdl_event(AppState *state, const SDL_Event *event);
bool app_call_is_animating(const AppState *state);
void app_call_start(AppState *state, bool want_video);
void app_call_accept(AppState *state, bool want_video);
void app_call_hangup(AppState *state, ProtoCallEndReason reason);
void app_call_toggle_mute(AppState *state);
void app_call_toggle_camera(AppState *state);
void app_call_toggle_screen_share(AppState *state);
void app_call_toggle_blur(AppState *state);
void app_call_toggle_relay_only(AppState *state);
void app_call_refresh_devices(AppState *state);
void app_call_select_mic(AppState *state, uint32_t index);
void app_call_select_speaker(AppState *state, uint32_t index);
void app_call_select_camera(AppState *state, uint32_t index);
void app_call_apply_blur(AppState *state);
bool app_call_store_frame(SDL_Renderer *renderer, SDL_Texture **texture, const uint8_t *i420, uint32_t width,
                          uint32_t height, uint32_t *texture_w, uint32_t *texture_h);

bool app_call_can_draw(const AppState *state);
void app_call_toggle_draw(AppState *state);
void app_call_clear_drawings(AppState *state);
bool app_call_has_drawings(const AppState *state);
void app_call_draw_begin(AppState *state, float x, float y);
void app_call_draw_update(AppState *state, float x, float y);
void app_call_draw_end(AppState *state);
bool app_call_draw_is_active(const AppState *state);
void app_call_receive_drawing(AppState *state, const AnnotateStroke *stroke);
void app_call_drawings_tick(AppState *state);
void app_call_drawings_reset(AppState *state);

void app_huddle_init(AppState *state);
void app_huddle_shutdown(AppState *state);
void app_huddle_on_net_event(AppState *state, const NetEvent *evt);
bool app_huddle_on_server_error(AppState *state, ErrCode code);
void app_huddle_on_connection_change(AppState *state, bool is_online);
const AppHuddleRoom *app_huddle_find_channel(const AppState *state,
                                             uint64_t channel_id);
void app_huddle_sync_flags(AppState *state, uint8_t flags);
ErrCode app_huddle_media_open(AppState *state, uint64_t huddle_id);
void app_huddle_media_start(AppState *state);
void app_huddle_media_stop(AppState *state);
void app_huddle_media_close(AppState *state);
void app_huddle_media_use_devices(AppState *state);
void app_huddle_drain(AppState *state);
const AppHuddleVideo *app_huddle_video(const AppState *state, uint64_t user_id);
void app_huddle_toggle_current(AppState *state);
void app_huddle_leave(AppState *state);
void app_huddle_toggle_mute(AppState *state);
void app_huddle_toggle_video(AppState *state);
void app_huddle_toggle_screen_share(AppState *state);
void app_huddle_toggle_recording(AppState *state);
void app_huddle_toggle_blur(AppState *state);
void app_huddle_toggle_captions(AppState *state);
void app_captions_start(AppState *state);
void app_captions_stop(AppState *state);
void app_captions_drain(AppState *state);
void app_captions_set_model(AppState *state, const char *path);
void app_huddle_open_thread(AppState *state);
void app_huddle_load_calendar(AppState *state, const char *ics_path);

#endif
