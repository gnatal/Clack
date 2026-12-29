#ifndef CLACK_UI_APP_MEDIA_STATE_H
#define CLACK_UI_APP_MEDIA_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"
#include "media/player.h"
#include "media/worker.h"
#include "net/transport.h"
#include "ui/model/tables/directory.h"
#include "ui/model/text/emoji_search.h"

typedef struct AppState AppState;
typedef struct FeedLayoutInfo FeedLayoutInfo;
typedef void (*AppWakeFn)(void *userdata);

#define APP_MEDIA_BOX_MAX_POINTS 400u
#define APP_MAX_UPLOADS 16u
#define APP_MAX_STAGED_ATTACHMENTS ATTACH_MAX_PER_MESSAGE
#define APP_STAGE_ERROR_BYTES 256u
#define APP_THREAD_ROOT_MEDIA_INDEX 0xFFFFFFFEu
#define APP_EMOJI_MAX_SUGGESTIONS 8u

typedef enum {
  ADD_EMOTE_NAMING,
  ADD_EMOTE_CHOOSING,
  ADD_EMOTE_CHECKING,
  ADD_EMOTE_UPLOADING,
} AddEmoteStage;

typedef struct {
  bool is_active;
  uint64_t channel_id;
  uint64_t parent_id;
  uint8_t sha256[ATTACH_SHA256_BYTES];
  char name[ATTACH_MAX_NAME_BYTES + 1];
  uint64_t done;
  uint64_t total;
} AppUpload;

typedef struct {
  bool is_used;
  bool is_ready;
  uint32_t token;
  uint64_t channel_id;
  uint64_t parent_id;
  Attachment attachment;
  uint8_t *bytes;
  SDL_Texture *preview;
  uint32_t preview_w;
  uint32_t preview_h;
  char display_name[ATTACH_MAX_NAME_BYTES + 1];
} AppStagedAttachment;

typedef struct {
  AppStagedAttachment items[APP_MAX_STAGED_ATTACHMENTS];
  size_t count;
  char error[APP_STAGE_ERROR_BYTES];
  uint32_t error_count;
} AppAttachmentTray;

typedef struct {
  bool is_active;
  bool is_loading;
  uint8_t sha256[ATTACH_SHA256_BYTES];
  MediaPlayer *player;
  SDL_Texture *texture;
  MediaPlayerStatus status;
  uint32_t max_side;
} AppPlayback;

typedef struct {
  bool is_open;
  Attachment attachment;
  SDL_Texture *texture;
  uint32_t tex_width;
  uint32_t tex_height;
  bool is_loading;
  bool did_set_fullscreen;
} AppViewer;

ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);
void app_media_shutdown(AppState *state);
void app_media_drain(AppState *state);
void app_media_on_net_event(AppState *state, NetEvent *evt);
void app_media_on_connection_change(AppState *state, bool is_online);
void app_media_after_layout(AppState *state, const FeedLayoutInfo *info);
void app_media_pick_file_in(AppState *state, bool in_thread);
void app_media_attach_path(AppState *state, const char *path);
void app_media_remove_staged(AppState *state, bool in_thread, uint32_t index);
void app_media_clear_staged(AppState *state, bool in_thread);
void app_media_dismiss_stage_error(AppState *state, bool in_thread);
bool app_media_send_staged(AppState *state, const DirChannel *channel,
                           uint64_t parent_id, bool broadcast, StrSlice text,
                           bool in_thread);
void app_media_on_user_event(AppState *state, const SDL_Event *event);
bool app_media_event_is_for(const AppState *state, const SDL_Event *event);
void app_media_drop_user_event(const SDL_Event *event);
uint32_t app_media_user_event_type(void);
void app_media_toggle_play(AppState *state, uint32_t row);
void app_media_scrub(AppState *state, uint32_t row, float fraction);
void app_media_save(AppState *state, uint32_t row);
void app_media_open_viewer(AppState *state, uint32_t row);
void app_media_thread_toggle_play(AppState *state, uint32_t index);
void app_media_thread_scrub(AppState *state, uint32_t index, float fraction);
void app_media_thread_save(AppState *state, uint32_t index);
void app_media_thread_open_viewer(AppState *state, uint32_t index);
void app_media_close_viewer(AppState *state);
void app_media_on_channel_switch(AppState *state);
void app_media_viewer_toggle_play(AppState *state);
void app_media_viewer_scrub(AppState *state, float fraction);
void app_media_viewer_seek_by(AppState *state, int32_t delta_ms);
void app_media_viewer_toggle_fullscreen(AppState *state);
void app_media_viewer_save(AppState *state);
bool app_media_is_animating(const AppState *state);
void app_media_pick_emote_file(AppState *state, StrSlice name);
void app_media_pick_avatar_file(AppState *state);
void app_media_pick_theme_file(AppState *state);
void app_media_pick_captions_model(AppState *state);
AppUpload *app_media_track_upload(AppState *state, const Attachment *att);
bool app_media_submit_job(AppState *state, MediaJob *job);

ErrCode app_emoji_init(AppState *state);
void app_emoji_shutdown(AppState *state);
void app_emoji_on_net_event(AppState *state, NetEvent *evt);
void app_emoji_on_media_result(AppState *state, MediaResult *result);
bool app_emoji_on_blob(AppState *state, NetEvent *evt);
void app_emoji_on_connection_change(AppState *state, bool is_online);
void app_emoji_after_layout(AppState *state, const FeedLayoutInfo *info);
uint32_t app_emoji_next_frame_ms(const AppState *state);
size_t app_emoji_suggestions(const AppState *state, EmojiMatch *out, size_t cap,
                             size_t *out_start);
void app_emoji_set_picker_category(AppState *state, uint32_t category);
void app_emoji_toggle_reaction(AppState *state, uint32_t row, uint32_t slot);
void app_emoji_toggle_thread_reaction(AppState *state, uint32_t row,
                                      uint32_t slot);
void app_emoji_pick_item(AppState *state, uint32_t item);
void app_emoji_open_picker(AppState *state, uint64_t react_message_id);
void app_emoji_open_picker_in(AppState *state, uint64_t react_message_id,
                              bool in_thread);
void app_emoji_close_picker(AppState *state);
bool app_emoji_handle_key(AppState *state, SDL_Keycode key);
void app_emoji_accept_suggestion(AppState *state, uint32_t index);
void app_emoji_submit_emote_name(AppState *state, StrSlice name);
void app_emoji_on_emote_file(AppState *state, bool has_path);
bool app_emoji_on_server_error(AppState *state, ErrCode code);
bool app_emoji_on_upload_failed(AppState *state, const uint8_t *sha256,
                                ErrCode reason);

#endif
