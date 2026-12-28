#ifndef CLACK_UI_APP_NOTIFY_STATE_H
#define CLACK_UI_APP_NOTIFY_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/app/account/app_auth_state.h"
#include "ui/model/tables/directory.h"
#include "ui/model/text/mentions.h"
#include "ui/model/personal/notify_rules.h"

typedef struct AppState AppState;

#define APP_MAX_USER_GROUPS 256u
#define APP_ACTIVITY_MAX 200u
#define APP_ACTIVITY_PREVIEW_MAX 200u
#define APP_MENTION_MAX_SUGGESTIONS 8u

typedef struct {
  uint64_t id;
  uint64_t creator_id;
  char name[PROTO_MAX_NAME_BYTES + 1];
  uint64_t *member_ids;
  size_t member_count;
} AppUserGroup;

typedef enum {
  APP_ACTIVITY_MENTION = 0,
  APP_ACTIVITY_KEYWORD = 1,
  APP_ACTIVITY_DM = 2,
  APP_ACTIVITY_REPLY = 3,
  APP_ACTIVITY_REACTION = 4,
} AppActivityKind;

typedef struct {
  uint64_t message_id;
  uint64_t channel_id;
  uint64_t author_id;
  AppActivityKind kind;
  int64_t at_ms;
  bool is_read;
  char preview[APP_ACTIVITY_PREVIEW_MAX + 1];
} AppActivityItem;

typedef struct OsNotify OsNotify;

typedef struct {
  ProtoPresence chosen;
  ProtoPresence sent;
  int64_t last_input_ms;
  bool is_idle;
  AppUserGroup *groups;
  size_t group_count;
  AppActivityItem *activity;
  size_t activity_count;
  bool is_activity_open;
  KeywordList keywords;
  OsNotify *os;
  uint32_t last_badge;
  uint64_t card_user_id;
  bool is_profile_open;
  bool is_profile_menu_open;
  bool is_user_menu_open;
  uint64_t notify_channel_id;
  StatusClearChoice status_clear;
  uint32_t mention_index;
  size_t mention_dismissed_at;
} AppNotify;

typedef struct {
  DirChannel *channel;
  uint64_t message_id;
  uint64_t author_id;
  StrSlice body;
  int64_t sent_at_ms;
  bool has_attachment;
  uint64_t parent_id;
} AppIncoming;

typedef enum {
  APP_NOTIFY_TOGGLE_DESKTOP,
  APP_NOTIFY_TOGGLE_SOUNDS,
  APP_NOTIFY_TOGGLE_BADGE,
  APP_NOTIFY_TOGGLE_PREVIEWS,
  APP_NOTIFY_TOGGLE_QUIET,
} AppNotifyToggle;

typedef struct {
  uint32_t count;
  char sigil;
  size_t start;
  char labels[APP_MENTION_MAX_SUGGESTIONS]
             [PROTO_MAX_NAME_BYTES + 2];
  char details[APP_MENTION_MAX_SUGGESTIONS]
              [PROFILE_MAX_DISPLAY_NAME_BYTES + 16];
} AppMentionSuggestions;

ErrCode app_account_init(AppState *state);
void app_account_shutdown(AppState *state);
void app_account_on_welcome(AppState *state, const NetEvent *evt);
void app_account_on_disconnected(AppState *state);
void app_account_on_net_event(AppState *state, NetEvent *evt);
int64_t app_account_next_deadline_ms(const AppState *state);
void app_account_tick(AppState *state, int64_t now_ms);
ProtoPresence app_presence_effective(const AppState *state);
void app_presence_set(AppState *state, ProtoPresence presence);
void app_presence_note_input(AppState *state);
const AppUserGroup *app_group_by_name(const AppState *state, StrSlice name);
bool app_group_has_member(const AppUserGroup *group, uint64_t user_id);
bool app_group_save(AppState *state, uint64_t group_id, StrSlice name,
                    StrSlice members_csv, char *error, size_t error_cap);
void app_group_delete(AppState *state, uint64_t group_id);

void app_notify_reload_keywords(AppState *state);
uint32_t app_settings_field_count(const AppState *state);
void app_settings_notify_submit(AppState *state);
void app_status_open(AppState *state);
void app_status_submit(AppState *state);
void app_status_clear(AppState *state);
void app_user_card_open(AppState *state, uint64_t user_id);
void app_profile_close(AppState *state);
void app_profile_action(AppState *state, AccountAction action, uint32_t param);

void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which);
bool app_prefs_set_quiet_hours(AppState *state, StrSlice start, StrSlice end);
bool app_prefs_set_keywords(AppState *state, StrSlice csv);
void app_prefs_cycle_idle_minutes(AppState *state);
void app_prefs_set_dnd_until(AppState *state, uint32_t until_s);
void app_notify_on_message(AppState *state, const AppIncoming *msg);
void app_notify_on_reaction(AppState *state, uint64_t channel_id,
                            uint64_t message_id, uint64_t actor_id,
                            StrSlice emoji);
void app_notify_on_moderation_warning(AppState *state, uint64_t channel_id,
                                      uint64_t message_id, StrSlice note);
void app_notify_on_channel_open(AppState *state, DirChannel *channel);
bool app_notify_is_dnd(const AppState *state);
void app_notify_snooze(AppState *state, uint32_t minutes);
void app_notify_set_channel(AppState *state, uint64_t channel_id,
                            NotifyLevel level, bool is_muted);
uint32_t app_notify_badge_count(const AppState *state);
uint32_t app_notify_unread_activity(const AppState *state);
void app_notify_open_activity(AppState *state, bool is_open);
void app_notify_open_activity_item(AppState *state, size_t index);
void app_notify_mark_all_read(AppState *state);

bool app_mention_suggestions(const AppState *state, AppMentionSuggestions *out);
void app_mention_accept(AppState *state, uint32_t index);
bool app_mention_handle_key(AppState *state, SDL_Keycode key);
void app_settings_notify_fill(AppState *state);

#endif
