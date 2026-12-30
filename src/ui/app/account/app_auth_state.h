#ifndef CLACK_UI_APP_AUTH_STATE_H
#define CLACK_UI_APP_AUTH_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/avatar_crop.h"
#include "core/err.h"
#include "core/qr.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "crypto/device_link.h"
#include "crypto/e2ee.h"
#include "media/worker.h"
#include "net/protocol.h"
#include "net/sso_flow.h"
#include "net/transport.h"

typedef struct AppState AppState;
typedef struct FeedLayoutInfo FeedLayoutInfo;

#define APP_MAX_PATH_BYTES 1024u
#define APP_MAX_NOTICE_BYTES 512u
#define APP_MODAL_MAX_FIELDS 16u

typedef enum {
  PROFILE_FIELD_NAME = 0,
  PROFILE_FIELD_STATUS = 1,
  PROFILE_FIELD_BIO = 2,
  PROFILE_FIELD_PRONOUNS = 3,
  PROFILE_FIELD_TITLE = 4,
  PROFILE_FIELD_TIMEZONE = 5,
  PROFILE_FIELD_CUSTOM = 6,
} ProfileFieldSlot;

typedef enum {
  NOTIFY_FIELD_KEYWORDS = 0,
  NOTIFY_FIELD_QUIET_START = 1,
  NOTIFY_FIELD_QUIET_END = 2,
  NOTIFY_FIELD_GROUP_NAME = 3,
  NOTIFY_FIELD_GROUP_MEMBERS = 4,
  NOTIFY_FIELD_COUNT = 5,
} NotifyFieldSlot;

typedef enum {
  SECURITY_FIELD_PASSWORD = 0,
  SECURITY_FIELD_NEW_PASSWORD = 1,
  SECURITY_FIELD_CONFIRM = 2,
  SECURITY_FIELD_CODE = 3,
  SECURITY_FIELD_COUNT = 4,
} SecurityFieldSlot;

typedef enum {
  STATUS_CLEAR_NEVER = 0,
  STATUS_CLEAR_30_MIN,
  STATUS_CLEAR_1_HOUR,
  STATUS_CLEAR_4_HOURS,
  STATUS_CLEAR_TODAY,
  STATUS_CLEAR_WEEK,
  STATUS_CLEAR_COUNT,
} StatusClearChoice;

typedef enum {
  AUTH_MODE_SIGN_IN,
  AUTH_MODE_REGISTER,
  AUTH_MODE_RESET,
  AUTH_MODE_SSO,
  AUTH_MODE_TOTP,
} AuthMode;

typedef enum {
  AUTH_FIELD_SERVER,
  AUTH_FIELD_NAME,
  AUTH_FIELD_PASSWORD,
  AUTH_FIELD_CONFIRM,
  AUTH_FIELD_RESET_CODE,
  AUTH_FIELD_NEW_PASSWORD,
  AUTH_FIELD_INVITE,
  AUTH_FIELD_TOTP_CODE,
} AuthField;

typedef enum {
  AVATAR_EDIT_KEEP,
  AVATAR_EDIT_CHOOSING,
  AVATAR_EDIT_PREPARING,
  AVATAR_EDIT_CROPPING,
  AVATAR_EDIT_SAVING,
  AVATAR_EDIT_NEW,
  AVATAR_EDIT_REMOVE,
} AvatarEditStage;

typedef enum {
  AVATAR_DRAG_NONE,
  AVATAR_DRAG_PAN,
  AVATAR_DRAG_ZOOM,
} AvatarDragKind;

typedef struct {
  AvatarEditStage stage;
  uint32_t token;
  SDL_Texture *preview;
  uint32_t preview_w;
  uint32_t preview_h;
  uint8_t *source;
  size_t source_len;
  AvatarCrop crop;
  AvatarDragKind drag;
  float drag_x;
  float drag_y;
  Attachment attachment;
  uint8_t *bytes;
} AppAvatarEdit;

typedef struct {
  bool has_legacy_token;
  uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
  bool has_hub_identity;
  uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES];
  char hub_fingerprint[AUTH_FINGERPRINT_CHARS];
  bool is_hub_key_changed;
  bool has_memory_token;
  uint8_t memory_token[PROTO_TOKEN_BYTES];
  NetAuthMethod last_method;
  bool is_sso_probe;
  SsoFlow *sso_flow;
} AppAccount;

typedef enum {
  TOTP_SETUP_IDLE,
  TOTP_SETUP_WAITING,
  TOTP_SETUP_SCAN,
  TOTP_SETUP_CODES,
} AppTotpSetup;

typedef enum {
  LINK_STAGE_IDLE,
  LINK_STAGE_REQUESTED,
  LINK_STAGE_PROMPT,
  LINK_STAGE_OFFERED,
  LINK_STAGE_COMPARE,
  LINK_STAGE_SENT,
} AppLinkStage;

typedef enum {
  SEC_PENDING_NONE,
  SEC_PENDING_PASSWORD,
  SEC_PENDING_DELETE,
  SEC_PENDING_TOTP,
  SEC_PENDING_BACKUP_PUT,
  SEC_PENDING_BACKUP_GET,
} AppSecPending;

typedef struct {
  uint8_t account_flags;
  bool needs_link;
  bool is_identity_deferred;
  AppSecPending pending;
  char result[APP_MAX_NOTICE_BYTES];
  bool is_result_error;
  AppTotpSetup totp_setup;
  uint8_t totp_secret[PROTO_TOTP_SECRET_BYTES];
  char totp_secret_b32[40];
  QrCode *qr;
  uint8_t recovery_count;
  char recovery_codes[PROTO_TOTP_RECOVERY_CODES]
                     [RESET_CODE_CHARS + 1];
  char new_recovery_key[DLINK_RECOVERY_KEY_CHARS];
  char restore_key[DLINK_RECOVERY_CANON_CHARS +
                   1];
  AppLinkStage link_stage;
  DeviceLink link;
  char link_sas[DLINK_SAS_CHARS];
  int64_t link_deadline_ms;
} AppSecurity;

typedef enum {
  ACCT_ACT_STATUS_OPEN = 1,
  ACCT_ACT_STATUS_CLEAR_CHOICE,
  ACCT_ACT_STATUS_CLEAR,
  ACCT_ACT_PRESENCE,
  ACCT_ACT_SNOOZE,
  ACCT_ACT_CARD_MESSAGE,
  ACCT_ACT_CHANNEL_NOTIFY_OPEN,
  ACCT_ACT_CHANNEL_LEVEL,
  ACCT_ACT_CHANNEL_MUTE,
  ACCT_ACT_ACTIVITY_TOGGLE,
  ACCT_ACT_ACTIVITY_ITEM,
  ACCT_ACT_ACTIVITY_MARK_ALL,
  ACCT_ACT_NOTIFY_TOGGLE,
  ACCT_ACT_IDLE_CYCLE,
  ACCT_ACT_GROUP_SAVE,
  ACCT_ACT_GROUP_EDIT,
  ACCT_ACT_GROUP_DELETE,
  ACCT_ACT_PASSWORD_CHANGE,
  ACCT_ACT_TOTP_BEGIN,
  ACCT_ACT_TOTP_CONFIRM,
  ACCT_ACT_TOTP_DISABLE,
  ACCT_ACT_TOTP_DONE,
  ACCT_ACT_BACKUP_CREATE,
  ACCT_ACT_BACKUP_DONE,
  ACCT_ACT_BACKUP_DELETE,
  ACCT_ACT_LINK_OPEN,
  ACCT_ACT_LINK_REQUEST,
  ACCT_ACT_LINK_APPROVE,
  ACCT_ACT_LINK_CONFIRM,
  ACCT_ACT_LINK_CANCEL,
  ACCT_ACT_IDENTITY_RESET,
  ACCT_ACT_DELETE_ACCOUNT,
  ACCT_ACT_MENTION_PICK,
  ACCT_ACT_PROFILE_CLOSE,
  ACCT_ACT_PROFILE_MENU,
  ACCT_ACT_PROFILE_COPY_NAME,
  ACCT_ACT_PROFILE_COPY_ID,
  ACCT_ACT_PROFILE_COPY_FIELD,
  ACCT_ACT_PROFILE_MENU_FIELD,
  ACCT_ACT_PROFILE_CHANNEL,
  ACCT_ACT_PROFILE_EDIT,
  ACCT_ACT_PROFILE_TRUST_KEY,
} AccountAction;

static inline uint32_t account_action_index(AccountAction action,
                                            uint32_t param) {
  return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

ErrCode app_auth_start(AppState *state, NetCredentials *creds);
void app_auth_open_welcome(AppState *state, const char *message);
uint32_t app_auth_field_count(const AppState *state);
AuthField app_auth_field_kind(const AppState *state, uint32_t index);
bool app_auth_is_busy(const AppState *state);
void app_auth_shutdown(AppState *state);
void app_auth_on_secured(AppState *state, const NetEvent *evt);
void app_auth_on_welcome(AppState *state, const NetEvent *evt);
bool app_auth_on_server_error(AppState *state, ErrCode code);
void app_auth_on_disconnected(AppState *state, const NetEvent *evt);
const char *app_auth_hub_key_warning(void);
const char *app_auth_ephemeral_cache_notice(const AppState *state);
void app_auth_submit(AppState *state);
void app_auth_set_mode(AppState *state, AuthMode mode);
void app_auth_sign_out(AppState *state);
void app_auth_store_token(AppState *state,
                          const uint8_t token[PROTO_TOKEN_BYTES]);
void app_auth_persist_session(AppState *state);
void app_auth_forget_saved_token(AppState *state);
void app_auth_enter_totp(AppState *state, bool is_retry);

ErrCode app_profile_init(AppState *state);
void app_profile_shutdown(AppState *state);
void app_profile_on_net_event(AppState *state, const NetEvent *evt);
bool app_profile_on_blob(AppState *state, NetEvent *evt);
void app_profile_on_media_result(AppState *state, MediaResult *result);
void app_profile_on_connection_change(AppState *state, bool is_online);
bool app_profile_on_server_error(ErrCode code);
void app_profile_after_layout(AppState *state, const FeedLayoutInfo *info);
void app_profile_open(AppState *state);
void app_profile_submit(AppState *state);
void app_profile_pick_avatar(AppState *state);
void app_profile_on_avatar_file(AppState *state, bool has_path,
                                const char *path);
void app_profile_remove_avatar(AppState *state);
void app_profile_discard_edit(AppState *state);

bool app_avatar_crop_is_open(const AppState *state);
bool app_avatar_edit_is_busy(const AppState *state);
void app_avatar_crop_set_zoom(AppState *state, float zoom);
void app_avatar_crop_step_zoom(AppState *state, bool is_in);
void app_avatar_crop_wheel(AppState *state, float notches);
void app_avatar_drag_begin(AppState *state, AvatarDragKind kind, float x, float y);
void app_avatar_drag_update(AppState *state, float x, float y);
void app_avatar_drag_end(AppState *state);
bool app_avatar_drag_is_active(const AppState *state);

void app_sec_shutdown(AppState *state);
void app_sec_tick(AppState *state, int64_t now_ms);
void app_sec_on_net_event(AppState *state, NetEvent *evt);
bool app_sec_on_server_error(AppState *state, ErrCode code);
void app_sec_on_self_identity(AppState *state, const E2eePublicBundle *bundle);
void app_sec_link_reset(AppState *state);
void app_sec_change_password(AppState *state, StrSlice old_password,
                             StrSlice new_password, StrSlice confirm);
void app_sec_delete_account(AppState *state, StrSlice password,
                            StrSlice typed_name);
void app_sec_totp_begin(AppState *state, StrSlice password);
void app_sec_totp_confirm(AppState *state, StrSlice typed_code);
void app_sec_totp_disable(AppState *state, StrSlice password,
                          StrSlice typed_code);
void app_sec_totp_done(
    AppState *state);
void app_sec_totp_submit_challenge(AppState *state, StrSlice typed);
void app_sec_backup_create(AppState *state);
void app_sec_backup_restore(AppState *state, StrSlice typed_key);
void app_sec_backup_delete(AppState *state);
void app_sec_backup_done(AppState *state);
void app_sec_link_request(AppState *state);
void app_sec_link_approve(AppState *state);
void app_sec_link_confirm(AppState *state);
void app_sec_link_cancel(AppState *state);
void app_sec_identity_reset(AppState *state);
bool app_sec_totp_qr(const AppState *state, const QrCode **out_qr);

void app_account_on_action(AppState *state, AccountAction action,
                           uint32_t param);

#endif
