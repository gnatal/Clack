#ifndef CLACK_UI_APP_E2EE_STATE_H
#define CLACK_UI_APP_E2EE_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"
#include "crypto/replay_set.h"
#include "crypto/sender_keys.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/model/tables/directory.h"

typedef struct AppState AppState;

typedef struct {
  bool has_identity;
  E2eeIdentity identity;
  char self_fingerprint[E2EE_FINGERPRINT_CHARS];
  bool has_sealed_backup;
  uint8_t sealed_identity[E2EE_SEALED_IDENTITY_BYTES];
} AppE2ee;

#define APP_GROUP_MAX_RECEIVERS                                                \
  4096u
#define APP_GROUP_KEEP_EPOCHS 32u

typedef struct {
  uint64_t channel_id;
  SkChain chain;
  uint64_t *recipients;
  uint32_t recipient_count;
  uint32_t recipient_cap;
} AppOwnSenderKey;

typedef struct {
  SkReceiver rx;
  uint64_t installed_seq;
} AppGroupReceiver;

typedef struct {
  AppOwnSenderKey own[DIR_MAX_CHANNELS];
  AppGroupReceiver *receivers;
  uint32_t receiver_count;
  uint32_t receiver_cap;
  uint64_t next_install_seq;
} AppGroup;

void app_e2ee_shutdown(AppState *state);
void app_e2ee_publish_identity(AppState *state);
void app_e2ee_adopt_identity(AppState *state, const E2eeIdentity *id);
void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt);
void app_e2ee_on_message(AppState *state, const NetEvent *evt);
void app_e2ee_trust_active_dm_peer(AppState *state);
const char *app_e2ee_key_change_warning(void);
const char *app_e2ee_send_block_reason(const AppState *state,
                                       const DirChannel *channel);
ErrCode app_e2ee_send_dm_text(AppState *state, const DirChannel *channel,
                              uint64_t client_nonce, StrSlice text);
ErrCode app_e2ee_send_dm_action(AppState *state, const DirChannel *channel,
                                uint64_t client_nonce, ProtoMsgKind kind,
                                uint64_t parent_id, uint64_t target_message_id,
                                bool broadcast, StrSlice text);
ErrCode app_e2ee_seal_dm_text(AppState *state, const DirChannel *channel,
                              StrSlice text, uint8_t *out_env, size_t out_cap,
                              size_t *out_len);
ErrCode app_e2ee_seal_attachment(AppState *state, const DirChannel *channel,
                                 uint64_t parent_id, bool broadcast,
                                 StrSlice text, const Attachment *att,
                                 uint8_t *out_env, size_t out_cap,
                                 size_t *out_len);

void app_group_shutdown(AppState *state);
void app_group_on_sender_key(AppState *state, const NetEvent *evt);
void app_group_on_member_left(AppState *state, const NetEvent *evt);
void app_group_on_connection_change(AppState *state, bool is_online);
ErrCode app_group_send_text(AppState *state, const DirChannel *channel,
                            uint64_t client_nonce, StrSlice text);
ErrCode app_group_send_action(AppState *state, const DirChannel *channel,
                              uint64_t client_nonce, ProtoMsgKind kind,
                              uint64_t parent_id, uint64_t target_message_id,
                              bool broadcast, StrSlice text);
ErrCode app_group_seal_text(AppState *state, const DirChannel *channel,
                            StrSlice text, uint8_t *out_env, size_t out_cap,
                            size_t *out_len);
ErrCode app_group_seal_attachment(AppState *state, const DirChannel *channel,
                                  uint64_t parent_id, bool broadcast,
                                  StrSlice text, const Attachment *att,
                                  uint8_t *out_env, size_t out_cap,
                                  size_t *out_len);
ErrCode app_group_open_ex(AppState *state, const DirChannel *channel,
                          uint64_t author_id, ProtoMsgKind msg_kind,
                          uint64_t target_message_id, ByteSlice envelope,
                          uint8_t *plain, size_t plain_cap, size_t *out_len,
                          const char **out_fallback);
void app_group_leave_active(AppState *state);
void app_group_kick(AppState *state, uint64_t user_id);

#endif
