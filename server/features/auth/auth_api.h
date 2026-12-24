#ifndef CLACK_SERVER_FEATURES_AUTH_AUTH_API_H
#define CLACK_SERVER_FEATURES_AUTH_AUTH_API_H

#include "hub/hub_ctx.h"

ErrCode hub_load_keys(Hub *hub);
ErrCode hub_handle_auth(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sign_out(Hub *hub, HubConn *conn);
void hub_auth_on_result(Hub *hub, HubJob *job);
void hub_user_load_profile(HubUser *user, const SdbUser *row);
void hub_accept_with_password(Hub *hub, HubConn *conn, int32_t index);
void hub_close_user_conns(Hub *hub, int32_t index, const HubConn *keep);
ErrCode hub_issue_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES], uint64_t *out_session_id);
ErrCode hub_issue_bot_session(Hub *hub, int32_t index, uint8_t out_token[AUTH_TOKEN_BYTES]);
void hub_note_failed_login(Hub *hub, uint64_t user_id);
void hub_refuse(Hub *hub, HubConn *conn, ErrCode err);
ErrCode hub_handle_change_password(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_delete_account(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_totp(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_key_backup(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_totp_verify(Hub *hub, HubConn *conn, const Packet *packet);
bool hub_totp_challenge_if_enabled(Hub *hub, HubConn *conn, int32_t index);
uint8_t hub_account_flags(Hub *hub, int32_t index);
void hub_account_on_result(Hub *hub, HubJob *job);
bool hub_user_can_see(const Hub *hub, int32_t viewer_index, int32_t subject_index);
bool hub_user_is_guest(const Hub *hub, int32_t user_index);
void hub_broadcast_about(Hub *hub, int32_t subject_index, const Packet *p);
void hub_broadcast_to_members_only(Hub *hub, const Packet *p);
void hub_guest_reveal_channel(Hub *hub, int32_t channel_index, int32_t user_index);
void hub_reveal_user(Hub *hub, int32_t viewer_index, int32_t subject_index);
ErrCode hub_handle_guest_invite_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_guest_apply_invite(Hub *hub, const uint8_t invite_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                               int64_t now_ms, HubGuestGrant *out_grant);

void hub_guest_join_granted(Hub *hub, int32_t user_index, const HubGuestGrant *grant);
uint64_t hub_global_user_id(const uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES], uint64_t user_id);
void hub_send_workspace_info(Hub *hub, HubConn *conn);
ErrCode hub_handle_invite_link_create(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_revoke(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_invite_link_list(Hub *hub, HubConn *conn);
ErrCode hub_check_registration(Hub *hub, StrSlice name, bool has_invite, const char *invite_code);

#endif
