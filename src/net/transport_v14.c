// Transport plumbing for protocol v14 (Part 15): command builders, packet to
// event conversion and the matching release functions. Kept apart from
// transport.c, which only routes the new types here.

#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "net/transport_internal.h"

// ===========================================================================
// Builders (UI thread)
// ===========================================================================

static void net_v14_copy_text(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    if (len > 0) {
        memcpy(out, text.ptr, len);
    }
    out[len] = '\0';
}

ErrCode net_command_make_set_profile_ex(StrSlice display_name, StrSlice status, StrSlice bio,
                                        const ProfileExtras *extras, NetCommand *out_cmd) {
    if (extras == NULL || !profile_extras_is_valid(extras)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_set_profile(display_name, status, bio, &cmd);
    if (err != ERR_OK) {
        return err;
    }
    profile_extras_to_text(extras, &cmd.data.set_profile.extras);
    *out_cmd = cmd;
    return ERR_OK;
}

static bool net_v14_ids_are_valid(const uint64_t *ids, size_t count) {
    if (count > PROTO_MAX_GROUP_MEMBERS || (count > 0 && ids == NULL)) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (ids[i] == 0 || (i > 0 && ids[i] <= ids[i - 1])) {
            return false;
        }
    }
    return true;
}

ErrCode net_command_make_user_group_set(uint64_t group_id, bool is_delete, StrSlice name,
                                        const uint64_t *member_ids, size_t member_count, NetCommand *out_cmd) {
    if (out_cmd == NULL) {
        return ERR_INVALID_ARG;
    }
    if (is_delete) {
        if (group_id == 0) {
            return ERR_INVALID_ARG;
        }
    } else if (!proto_group_name_is_valid(name) || member_count == 0 ||
               !net_v14_ids_are_valid(member_ids, member_count)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_USER_GROUP_SET;
    cmd.data.user_group_set.group_id = group_id;
    cmd.data.user_group_set.is_delete = is_delete;
    if (!is_delete) {
        uint8_t *wire = malloc(member_count * 8u);  // count <= 256: no overflow.
        if (wire == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        proto_ids_write(member_ids, member_count, wire);
        net_v14_copy_text(cmd.data.user_group_set.name, sizeof(cmd.data.user_group_set.name), name);
        cmd.data.user_group_set.member_ids_be = wire;
        cmd.data.user_group_set.member_count = member_count;
    }
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_change_password(StrSlice old_password, StrSlice new_password, NetCommand *out_cmd) {
    if (out_cmd == NULL || !password_is_valid(old_password) || !password_is_valid(new_password)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CHANGE_PASSWORD;
    net_v14_copy_text(cmd.data.change_password.old_password, sizeof(cmd.data.change_password.old_password),
                      old_password);
    cmd.data.change_password.old_len = old_password.len;
    net_v14_copy_text(cmd.data.change_password.new_password, sizeof(cmd.data.change_password.new_password),
                      new_password);
    cmd.data.change_password.new_len = new_password.len;
    *out_cmd = cmd;
    crypto_wipe(&cmd, sizeof(cmd));
    return ERR_OK;
}

ErrCode net_command_make_delete_account(StrSlice password, NetCommand *out_cmd) {
    if (out_cmd == NULL || !password_is_valid(password)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_DELETE_ACCOUNT;
    net_v14_copy_text(cmd.data.delete_account.password, sizeof(cmd.data.delete_account.password), password);
    cmd.data.delete_account.password_len = password.len;
    *out_cmd = cmd;
    crypto_wipe(&cmd, sizeof(cmd));
    return ERR_OK;
}

ErrCode net_command_make_totp(ProtoTotpAction action, StrSlice password, uint32_t code, NetCommand *out_cmd) {
    bool needs_password = action != PROTO_TOTP_CONFIRM;
    if (out_cmd == NULL || code > PROTO_TOTP_MAX_CODE || (needs_password && !password_is_valid(password)) ||
        action > PROTO_TOTP_DISABLE) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_TOTP;
    cmd.data.totp.action = action;
    cmd.data.totp.code = code;
    if (needs_password) {
        net_v14_copy_text(cmd.data.totp.password, sizeof(cmd.data.totp.password), password);
        cmd.data.totp.password_len = password.len;
    }
    *out_cmd = cmd;
    crypto_wipe(&cmd, sizeof(cmd));
    return ERR_OK;
}

ErrCode net_command_make_totp_verify(uint32_t code, StrSlice recovery_code, NetCommand *out_cmd) {
    if (out_cmd == NULL || code > PROTO_TOTP_MAX_CODE) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_TOTP_VERIFY;
    cmd.data.totp_verify.code = code;
    if (recovery_code.len > 0) {
        char canonical[RESET_CODE_CHARS + 1] = {0};
        if (!reset_code_normalize(recovery_code, canonical)) {
            return ERR_INVALID_ARG;
        }
        cmd.data.totp_verify.is_recovery = true;
        memcpy(cmd.data.totp_verify.recovery_code, canonical, RESET_CODE_CHARS);
        crypto_wipe(canonical, sizeof(canonical));
    }
    *out_cmd = cmd;
    crypto_wipe(&cmd, sizeof(cmd));
    return ERR_OK;
}

ErrCode net_command_make_key_backup(ProtoKeyBackupOp op, ByteSlice blob, NetCommand *out_cmd) {
    bool is_put = op == PROTO_KEY_BACKUP_PUT;
    bool is_blob_ok = is_put ? (blob.ptr != NULL && blob.len >= 1 && blob.len <= PROTO_MAX_KEY_BACKUP_BYTES)
                             : blob.len == 0;
    if (out_cmd == NULL || op > PROTO_KEY_BACKUP_DELETE || !is_blob_ok) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_KEY_BACKUP;
    cmd.data.key_backup.op = op;
    if (is_put) {
        uint8_t *copy = malloc(blob.len);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, blob.ptr, blob.len);
        cmd.data.key_backup.blob = copy;
        cmd.data.key_backup.blob_len = blob.len;
    }
    *out_cmd = cmd;
    return ERR_OK;
}

static bool net_v14_link_len_is_valid(ProtoDeviceLinkStep step, size_t len) {
    switch (step) {
    case PROTO_LINK_REQUEST:
    case PROTO_LINK_OFFER:
    case PROTO_LINK_REVEAL: return len == PROTO_DEVICE_LINK_KEY_BYTES;
    case PROTO_LINK_PAYLOAD: return len >= 1 && len <= PROTO_MAX_DEVICE_LINK_BYTES;
    case PROTO_LINK_CANCEL: return len == 0;
    }
    return false;
}

ErrCode net_command_make_device_link(uint64_t link_id, ProtoDeviceLinkStep step, ByteSlice data,
                                     NetCommand *out_cmd) {
    if (out_cmd == NULL || link_id == 0 || !net_v14_link_len_is_valid(step, data.len) ||
        (data.len > 0 && data.ptr == NULL)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_DEVICE_LINK;
    cmd.data.device_link.link_id = link_id;
    cmd.data.device_link.step = step;
    if (data.len > 0) {
        memcpy(cmd.data.device_link.data, data.ptr, data.len);
    }
    cmd.data.device_link.data_len = data.len;
    *out_cmd = cmd;
    return ERR_OK;
}

// ===========================================================================
// Release
// ===========================================================================

void net_v14_command_release(NetCommand *cmd) {
    switch (cmd->type) {
    case NET_CMD_USER_GROUP_SET:
        free(cmd->data.user_group_set.member_ids_be);
        cmd->data.user_group_set.member_ids_be = NULL;
        cmd->data.user_group_set.member_count = 0;
        break;
    case NET_CMD_CHANGE_PASSWORD:
        crypto_wipe(&cmd->data.change_password, sizeof(cmd->data.change_password));
        break;
    case NET_CMD_DELETE_ACCOUNT:
        crypto_wipe(&cmd->data.delete_account, sizeof(cmd->data.delete_account));
        break;
    case NET_CMD_TOTP:
        crypto_wipe(&cmd->data.totp, sizeof(cmd->data.totp));
        break;
    case NET_CMD_TOTP_VERIFY:
        crypto_wipe(&cmd->data.totp_verify, sizeof(cmd->data.totp_verify));
        break;
    case NET_CMD_KEY_BACKUP:
        free(cmd->data.key_backup.blob);
        cmd->data.key_backup.blob = NULL;
        cmd->data.key_backup.blob_len = 0;
        break;
    case NET_CMD_DEVICE_LINK:
        crypto_wipe(&cmd->data.device_link, sizeof(cmd->data.device_link));
        break;
    default:
        break;
    }
}

void net_v14_event_release(NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_USER_GROUP:
        free(evt->data.user_group.member_ids);
        evt->data.user_group.member_ids = NULL;
        evt->data.user_group.member_count = 0;
        break;
    case NET_EVT_PASSWORD_CHANGED:
        crypto_wipe(evt->data.password_changed.token, sizeof(evt->data.password_changed.token));
        break;
    case NET_EVT_TOTP:
        crypto_wipe(&evt->data.totp, sizeof(evt->data.totp));
        break;
    case NET_EVT_KEY_BACKUP:
        free(evt->data.key_backup.blob);
        evt->data.key_backup.blob = NULL;
        evt->data.key_backup.blob_len = 0;
        break;
    case NET_EVT_DEVICE_LINK:
        crypto_wipe(&evt->data.device_link, sizeof(evt->data.device_link));
        break;
    default:
        break;
    }
}

// ===========================================================================
// Commands -> packets (network thread)
// ===========================================================================

void net_v14_command_to_packet(const NetCommand *cmd, Packet *p) {
    switch (cmd->type) {
    case NET_CMD_SET_PRESENCE:
        p->type = PACKET_SET_PRESENCE;
        p->data.set_presence.presence = cmd->data.set_presence.presence;
        break;
    case NET_CMD_USER_GROUP_SET:
        p->type = PACKET_USER_GROUP_SET;
        p->data.user_group_set.group_id = cmd->data.user_group_set.group_id;
        p->data.user_group_set.is_delete = cmd->data.user_group_set.is_delete;
        p->data.user_group_set.name = str_from_cstr(cmd->data.user_group_set.name);
        p->data.user_group_set.member_ids =
            bytes_make(cmd->data.user_group_set.member_ids_be, cmd->data.user_group_set.member_count * 8u);
        break;
    case NET_CMD_CHANGE_PASSWORD:
        p->type = PACKET_CHANGE_PASSWORD;
        p->data.change_password.old_password =
            str_make(cmd->data.change_password.old_password, cmd->data.change_password.old_len);
        p->data.change_password.new_password =
            str_make(cmd->data.change_password.new_password, cmd->data.change_password.new_len);
        break;
    case NET_CMD_DELETE_ACCOUNT:
        p->type = PACKET_DELETE_ACCOUNT;
        p->data.delete_account.password =
            str_make(cmd->data.delete_account.password, cmd->data.delete_account.password_len);
        break;
    case NET_CMD_TOTP:
        p->type = PACKET_TOTP;
        p->data.totp.action = cmd->data.totp.action;
        p->data.totp.password = str_make(cmd->data.totp.password, cmd->data.totp.password_len);
        p->data.totp.code = cmd->data.totp.code;
        break;
    case NET_CMD_TOTP_VERIFY:
        p->type = PACKET_TOTP_VERIFY;
        p->data.totp_verify.is_recovery = cmd->data.totp_verify.is_recovery;
        p->data.totp_verify.code = cmd->data.totp_verify.code;
        memcpy(p->data.totp_verify.recovery_code, cmd->data.totp_verify.recovery_code, RESET_CODE_CHARS);
        break;
    case NET_CMD_KEY_BACKUP:
        p->type = PACKET_KEY_BACKUP;
        p->data.key_backup.op = cmd->data.key_backup.op;
        p->data.key_backup.blob = bytes_make(cmd->data.key_backup.blob, cmd->data.key_backup.blob_len);
        break;
    case NET_CMD_DEVICE_LINK:
        p->type = PACKET_DEVICE_LINK;
        p->data.device_link.link_id = cmd->data.device_link.link_id;
        p->data.device_link.step = cmd->data.device_link.step;
        p->data.device_link.data = bytes_make(cmd->data.device_link.data, cmd->data.device_link.data_len);
        break;
    default:
        break;
    }
}

// ===========================================================================
// Packets -> events (network thread)
// ===========================================================================

static ErrCode net_v14_on_user_group(const Packet *p, NetEvent *evt) {
    size_t count = proto_ids_count(p->data.user_group.member_ids);
    uint64_t *ids = NULL;
    if (count > 0) {
        ids = malloc(count * sizeof(uint64_t));  // count <= PROTO_MAX_GROUP_MEMBERS.
        if (ids == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0; i < count; i++) {
            ids[i] = proto_ids_at(p->data.user_group.member_ids, i);
        }
    }
    evt->type = NET_EVT_USER_GROUP;
    evt->data.user_group.group_id = p->data.user_group.group_id;
    evt->data.user_group.creator_id = p->data.user_group.creator_id;
    net_v14_copy_text(evt->data.user_group.name, sizeof(evt->data.user_group.name), p->data.user_group.name);
    evt->data.user_group.is_deleted = p->data.user_group.is_deleted;
    evt->data.user_group.member_ids = ids;
    evt->data.user_group.member_count = count;
    return ERR_OK;
}

static void net_v14_on_totp(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_TOTP;
    evt->data.totp.state = p->data.totp.state;
    memcpy(evt->data.totp.secret, p->data.totp.secret, PROTO_TOTP_SECRET_BYTES);
    evt->data.totp.recovery_count = p->data.totp.recovery_count;
    memcpy(evt->data.totp.recovery_codes, p->data.totp.recovery_codes, sizeof(evt->data.totp.recovery_codes));
}

static ErrCode net_v14_on_key_backup(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_KEY_BACKUP;
    evt->data.key_backup.has_backup = p->data.key_backup.has_backup;
    if (!p->data.key_backup.has_backup) {
        return ERR_OK;
    }
    uint8_t *copy = malloc(p->data.key_backup.blob.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, p->data.key_backup.blob.ptr, p->data.key_backup.blob.len);
    evt->data.key_backup.updated_at_ms = p->data.key_backup.updated_at_ms;
    evt->data.key_backup.blob = copy;
    evt->data.key_backup.blob_len = p->data.key_backup.blob.len;
    return ERR_OK;
}

// A new password revokes every session: keep the fresh token for
// reconnects, exactly like a token issued in WELCOME.
static void net_v14_on_password_changed(Transport *t, const Packet *p, NetEvent *evt) {
    memcpy(t->creds.token, p->data.change_password.token, sizeof(t->creds.token));
    t->creds.method = NET_AUTH_TOKEN;
    evt->type = NET_EVT_PASSWORD_CHANGED;
    memcpy(evt->data.password_changed.token, p->data.change_password.token, PROTO_TOKEN_BYTES);
}

ErrCode net_v14_on_packet(Transport *t, const Packet *p, NetEvent *evt) {
    switch (p->type) {
    case PACKET_USER_GROUP: return net_v14_on_user_group(p, evt);
    case PACKET_CHANGE_PASSWORD:
        net_v14_on_password_changed(t, p, evt);
        return ERR_OK;
    case PACKET_DELETE_ACCOUNT:
        // The account is gone: never come back with its token.
        t->should_reconnect = false;
        crypto_wipe(t->creds.token, sizeof(t->creds.token));
        evt->type = NET_EVT_ACCOUNT_DELETED;
        return ERR_OK;
    case PACKET_TOTP:
        net_v14_on_totp(p, evt);
        return ERR_OK;
    case PACKET_TOTP_VERIFY:
        evt->type = NET_EVT_TOTP_CHALLENGE;
        evt->data.totp_challenge.is_retry = p->data.totp_verify.is_retry;
        return ERR_OK;
    case PACKET_KEY_BACKUP: return net_v14_on_key_backup(p, evt);
    case PACKET_DEVICE_LINK:
        evt->type = NET_EVT_DEVICE_LINK;
        evt->data.device_link.link_id = p->data.device_link.link_id;
        evt->data.device_link.step = p->data.device_link.step;
        if (p->data.device_link.data.len > 0) {
            memcpy(evt->data.device_link.data, p->data.device_link.data.ptr, p->data.device_link.data.len);
        }
        evt->data.device_link.data_len = p->data.device_link.data.len;
        return ERR_OK;
    default:
        return ERR_MALFORMED_PACKET;  // Client-to-server types never decode here.
    }
}
