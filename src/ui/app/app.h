#ifndef CLACK_UI_APP_H
#define CLACK_UI_APP_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/compat.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/profile.h"
#include "crypto/page_cipher.h"
#include "media/worker.h"
#include "net/transport.h"
#include "ui/model/settings/account_file.h"
#include "ui/app/admin/app_admin.h"
#include "ui/app/apps/app_apps.h"
#include "ui/app/account/app_auth_state.h"
#include "ui/app/calls/app_call_state.h"
#include "ui/app/channels/app_channels.h"
#include "ui/app/account/app_e2ee_state.h"
#include "ui/app/messaging/app_media_state.h"
#include "ui/app/messaging/app_messaging_state.h"
#include "ui/app/personal/app_notify_state.h"
#include "ui/app/app_polish.h"
#include "ui/app/personal/app_productivity_state.h"
#include "ui/model/tables/avatar_table.h"
#include "ui/model/tables/directory.h"
#include "ui/model/text/emoji_search.h"
#include "ui/model/tables/emote_table.h"
#include "ui/render/hit.h"
#include "ui/model/text/input_edit.h"
#include "ui/model/tables/media_table.h"
#include "ui/model/tables/message_window.h"
#include "ui/model/navigation/permalink.h"
#include "ui/model/navigation/popout.h"
#include "ui/model/settings/prefs.h"
#include "ui/model/navigation/quick_switcher.h"
#include "ui/model/text/selection.h"
#include "ui/theme/theme.h"

#define APP_MAX_EVENTS_PER_DRAIN 2048u

typedef struct Store Store;

typedef struct {
  char user_name[PROTO_MAX_NAME_BYTES + 1];
  char server_host[NET_MAX_HOST_BYTES + 1];
  uint16_t server_port;
  bool has_explicit_server;
  char initial_channel[PROTO_MAX_NAME_BYTES +
                       1];
  char db_path[APP_MAX_PATH_BYTES];
  bool has_explicit_db;
  char data_dir[APP_MAX_PATH_BYTES];
  char account_file_path[APP_MAX_PATH_BYTES];
  const char *font_path;
  const char *screenshot_path;
  uint32_t
      bench_frames;
  uint32_t cache_max_mb;
  bool bench_startup;
  uint32_t bench_memory_s;
  uint32_t bench_idle_s;
  bool has_password_stdin_flag;
  char stdin_password[PASSWORD_MAX_BYTES + 1];
  size_t stdin_password_len;
  bool use_keychain;
  bool
      should_forget_hub_key;
  bool use_tls;
  char tls_ca_file[NET_MAX_TLS_CA_PATH_BYTES];
  char open_link[PERMALINK_MAX_URI_BYTES + 1];
} AppConfig;

typedef enum {
  STATUS_DOT_ONLINE,
  STATUS_DOT_CONNECTING,
  STATUS_DOT_OFFLINE,
  STATUS_DOT_ERROR,
} ConnStatusDot;

typedef enum {
  CONN_STATUS_CONNECTING,
  CONN_STATUS_AUTHENTICATING,
  CONN_STATUS_ONLINE,
  CONN_STATUS_REFUSED,
  CONN_STATUS_SIGNED_OUT,
} ConnStatus;

#define APP_MAX_WORKSPACES 9u

typedef struct {
  bool has_info;
  char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
  char server_version[PROTO_MAX_SERVER_VERSION_BYTES + 1];
  ProtoRegistration registration;
  uint32_t features;
  uint8_t profile_field_count;
  char profile_fields[PROFILE_MAX_CUSTOM_FIELDS]
                     [PROFILE_MAX_FIELD_LABEL_BYTES + 1];
  uint8_t compliance_flags;
  bool is_policy_verified;
  ProtoEmojiPolicy emoji_policy;
  bool has_sso;
  char sso_authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];
  char sso_token_url[PROTO_MAX_SSO_URL_BYTES + 1];
  char sso_client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];
} AppWorkspaceInfo;

typedef struct {
  char initials[8];
  char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
  ConnStatusDot status;
  uint32_t unread;
} ActivityTile;

typedef struct {
  ActivityTile tiles[APP_MAX_WORKSPACES];
  uint32_t count;
  uint32_t active;
  bool can_add;
} ActivityRail;

typedef enum {
  MODAL_NONE,
  MODAL_CREATE_CHANNEL,
  MODAL_INVITE,
  MODAL_NEW_DM,
  MODAL_ADD_EMOTE,
  MODAL_SIGN_IN,
  MODAL_PROFILE,
  MODAL_CALL_DEVICES,
  MODAL_SEARCH,
  MODAL_MEMBERS,
  MODAL_REMIND,
  MODAL_SCHEDULE_CUSTOM,
  MODAL_FORWARD,
  MODAL_CREATE_SNIPPET,
  MODAL_TRANSLATE_NOTICE,
  MODAL_STATUS,
  MODAL_DEVICE_LINK,
  MODAL_CHANNEL_NOTIFY,
  MODAL_CHANNELS,
  MODAL_QUICK_SWITCHER,
  MODAL_SHORTCUTS,
  MODAL_FILES_BROWSER,
  MODAL_ADMIN,
  MODAL_REPORT,
} ModalKind;

typedef enum {
  SETTINGS_TAB_APPEARANCE = 0,
  SETTINGS_TAB_DISPLAY = 1,
  SETTINGS_TAB_PROFILE = 2,
  SETTINGS_TAB_DEVICES = 3,
  SETTINGS_TAB_ACCOUNT = 4,
  SETTINGS_TAB_NOTIFICATIONS = 5,
  SETTINGS_TAB_SECURITY = 6,
  SETTINGS_TAB_ABOUT = 7,
  SETTINGS_TAB_COUNT = 8,
} SettingsTab;

typedef struct AppState {
  AppConfig config;

  ConnStatus conn_status;
  char safety_code[CRYPTO_SAFETY_CODE_CHARS];
  uint64_t self_user_id;

  Directory dir;
  uint64_t active_channel_id;
  MessageWindow window;
  uint64_t next_client_nonce;
  uint32_t page_request_id;
  bool is_page_pending;
  bool should_scroll_to_bottom;
  FeedAnchor feed_anchor;

  InputEdit input;
  ModalKind modal;
  InputEdit modal_inputs[APP_MODAL_MAX_FIELDS];
  uint32_t modal_focus;
  char modal_error[APP_MAX_NOTICE_BYTES];
  AddEmoteStage add_emote_stage;
  char add_emote_name[EMOJI_MAX_NAME_BYTES + 1];
  uint8_t add_emote_sha256[ATTACH_SHA256_BYTES];
  char pending_channel[PROTO_MAX_NAME_BYTES +
                       1];
  uint64_t pending_dm_user_id;
  bool pending_group_dm;

  bool needs_redraw;
  bool
      has_backlog;
  bool should_quit;

  SDL_Renderer
      *renderer;
  MediaCache *media_cache;
  MediaWorker *media_worker;
  MediaTable media;
  AppUpload uploads[APP_MAX_UPLOADS];
  uint32_t preparing_uploads;
  AppPlayback playback;
  AppViewer viewer;
  uint32_t media_event_type;
  float window_w;
  float window_h;

  EmoteTable emotes;
  bool is_picker_open;
  bool picker_in_thread;
  uint32_t picker_category;
  uint64_t picker_message_id;
  uint32_t autocomplete_index;
  size_t autocomplete_dismissed_at;
  uint32_t reaction_request_id;
  bool needs_reaction_refresh;
  uint32_t thread_reaction_request_id;
  bool needs_thread_reaction_refresh;

  AppAccount account;
  bool has_account;
  AuthMode auth_mode;
  AppAvatarEdit avatar_edit;
  AvatarTable avatars;

  AppCall call;
  AppHuddle huddle;

  AppE2ee e2ee;
  ReplaySet dm_replay;
  AppGroup group;
  AppSearch search;

  FeedSelection selection;
  bool is_input_dragging;

  UiPrefs prefs;
  SettingsTab settings_tab;
  UiTheme custom_themes[UI_THEME_MAX_CUSTOM];
  size_t custom_theme_count;
  char prefs_path[APP_MAX_PATH_BYTES];
  char themes_dir[APP_MAX_PATH_BYTES];
  char theme_import_error[APP_MAX_NOTICE_BYTES];

  bool show_format_toolbar;
  uint64_t editing_message_id;
  AppAttachmentTray attachments;
  uint32_t next_stage_token;
  AppThread thread;
  AppThreadsView threads_view;
  AppDraft *drafts;
  size_t draft_count;
  size_t draft_cap;
  AppOutboxItem *outbox;
  size_t outbox_count;
  size_t outbox_cap;
  UnfurlWorker *unfurl_worker;
  AppUnfurlEntry *unfurl_cache;
  size_t unfurl_cache_next;

  AppWorkspaceInfo workspace;
  AppProductivity prod;
  AppNotify notify;
  AppSecurity sec;
  AppChannels *chan;
  AppAdmin *admin;
  AppModWarnings mod_warnings;
  AppApps *apps;
  AppPolish *polish;
  QsResults quick_switcher;
  NavHistory nav_history;
  PopoutRegistry popouts;
  uint32_t files_request_id;
  bool
      gif_picker_enabled;
  ActivityRail rail;
  uint32_t requested_workspace;
  bool wants_add_workspace;
  bool wants_close_workspace;
  bool is_added_workspace;
  FeedAnchor saved_feed_anchor;
  bool (*is_account_open_elsewhere)(const struct AppState *self,
                                    const AppConfig *next, void *ctx);
  void *workspace_ctx;

  Transport *transport;
  Store *store;
  PageCipherKey db_key;
  bool has_db_guard;
  bool is_cache_replaced_notice_shown;
  void (*wake_fn)(void *userdata);
  void *wake_userdata;
  void (*on_send_command)(const NetCommand *cmd, void *userdata);
  void *on_send_command_userdata;
  void (*on_open_url)(StrSlice url, void *userdata);
  void *on_open_url_userdata;
} AppState;

typedef void (*AppWakeFn)(void *userdata);

void app_server_label(const AppConfig *config, char *out, size_t cap);
StrSlice app_account_namespace(const AppConfig *config, char *buf, size_t cap);
uint32_t app_unread_total(const AppState *state);
bool app_workspace_can_invite(const AppState *state);
void app_workspace_create_invite(AppState *state);
void app_workspace_on_net_event(AppState *state, NetEvent *evt);

ErrCode app_init(AppState *state, const AppConfig *config,
                 SDL_Renderer *renderer, AppWakeFn wake_fn,
                 void *wake_userdata);
void app_shutdown(AppState *state);
void app_switch_account(AppState *state, const AppConfig *config,
                        NetCredentials *creds);
bool app_discard_unused_account(AppState *state);

void app_drain_events(AppState *state);
void app_feed_after_layout(AppState *state, const FeedLayoutInfo *info);

void app_handle_sdl_event(AppState *state, const SDL_Event *event);
void app_handle_click(AppState *state, const UiHit *hit);
bool app_click_dispatch(AppState *state, const UiHit *hit);
UiHit app_handle_pointer_press(AppState *state, float x, float y,
                               uint32_t clicks, bool is_shift, Arena *frame);
bool app_handle_pointer_wheel(AppState *state, float x, float y, float notches);
void app_handle_pointer_drag(AppState *state, float x, float y, Arena *frame);
void app_handle_pointer_release(AppState *state, float x, float y,
                                Arena *frame);
void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset,
                      uint32_t clicks);
void app_select_drag(AppState *state, uint64_t message_id, uint32_t offset);
void app_select_release(AppState *state);
void app_input_press(AppState *state, size_t offset, uint32_t clicks,
                     bool is_shift);
void app_input_drag(AppState *state, size_t offset);

InputEdit *app_focused_input(AppState *state);
const InputEdit *app_focused_input_const(const AppState *state);
uint32_t app_focus_field(const AppState *state);
bool app_modal_field_is_secret(const AppState *state, uint32_t field);
uint32_t app_modal_field_count(const AppState *state);

void app_switch_channel(AppState *state, uint64_t channel_id);
bool app_alt_view_is_open(const AppState *state);
void app_alt_view_clear(AppState *state);
void app_alt_view_set(AppState *state, bool *flag, bool is_open);
void app_count_incoming(AppState *state, DirChannel *channel,
                        uint64_t author_id);
void app_jump_to_message(AppState *state, uint64_t channel_id,
                         uint64_t message_id);
void app_open_dm(AppState *state, uint64_t user_id);
const DirChannel *app_active_channel(const AppState *state);
const char *app_status_label(const AppState *state);
void app_send_command(AppState *state, NetCommand *cmd);

#endif
