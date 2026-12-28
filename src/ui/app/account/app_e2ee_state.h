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

#define APP_E2EE_MAX_PENDING_MSGS  256u
#define APP_E2EE_MAX_PENDING_BYTES (1024u * 1024u)

typedef struct {
  uint64_t message_id;
  uint64_t channel_id;
  uint64_t author_id;
  uint64_t peer_id;
  int64_t sent_at_ms;
  ProtoMsgKind msg_kind;
  uint64_t parent_id;
  uint64_t target_message_id;
  bool broadcast_to_channel;
  bool has_blob;
  uint8_t blob_sha256[PROTO_SHA256_BYTES];
  uint64_t blob_size;
  uint8_t *ciphertext;
  size_t ciphertext_len;
} AppPendingE2eeMsg;

typedef struct {
  bool has_identity;
  E2eeIdentity identity;
  char self_fingerprint[E2EE_FINGERPRINT_CHARS];
  bool has_sealed_backup;
  uint8_t sealed_identity[E2EE_SEALED_IDENTITY_BYTES];
  AppPendingE2eeMsg *pending_msgs;
  uint32_t pending_msg_count;
  uint32_t pending_msg_cap;
  size_t pending_msg_bytes;
} AppE2ee;

#define APP_GROUP_MAX_RECEIVERS    4096u
#define APP_GROUP_KEEP_EPOCHS      32u
#define APP_GROUP_MAX_PENDING_KEYS 256u

typedef struct {
  uint64_t channel_id;
  uint64_t sender_id;
  uint32_t epoch;
  uint16_t ciphertext_len;
  uint8_t ciphertext[PROTO_MAX_SENDER_KEY_BYTES];
} AppPendingSenderKey;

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
  AppPendingSenderKey *pending_keys;
  uint32_t pending_key_count;
  uint32_t pending_key_cap;
} AppGroup;

typedef enum {
  APP_GROUP_KEY_READY,
  APP_GROUP_KEY_MISSING,
  APP_GROUP_KEY_CHANGED,
} AppGroupKeyState;

void app_e2ee_shutdown(AppState *state);
void app_e2ee_publish_identity(AppState *state);
void app_e2ee_adopt_identity(AppState *state, const E2eeIdentity *id);
void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt);
void app_e2ee_on_message(AppState *state, const NetEvent *evt);
void app_e2ee_trust_peer(AppState *state, uint64_t peer_id);
void app_e2ee_trust_active_dm_peer(AppState *state);
void app_e2ee_replay_pending(AppState *state, uint64_t peer_id);
void app_e2ee_drop_pending_channel(AppState *state, uint64_t channel_id);
void app_e2ee_drop_pending_for(AppState *state, uint64_t channel_id,
                               uint64_t peer_id);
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
void app_group_on_peer_key_changed(AppState *state, uint64_t user_id);
bool app_group_retry_pending_keys(AppState *state, uint64_t sender_id);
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
                          bool is_quiet, uint8_t *plain, size_t plain_cap,
                          size_t *out_len, const char **out_fallback);
AppGroupKeyState app_group_member_key_state(const DirUser *member);
size_t app_group_list_members_by_key(const AppState *state,
                                     const DirChannel *channel,
                                     AppGroupKeyState wanted,
                                     const DirUser **out, size_t cap);
bool app_group_has_key_notice(const AppState *state, const DirChannel *channel);
void app_group_dismiss_key_notice(AppState *state, uint64_t channel_id);
void app_group_leave_active(AppState *state);
void app_group_kick(AppState *state, uint64_t user_id);

#endif
