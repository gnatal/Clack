// Transport plumbing for protocol v15 (Part 16): command builders, packet to
// event conversion and the matching release functions. Kept apart from
// transport.c, which only routes the new types here.

#include <stdlib.h>
#include <string.h>

#include "net/transport_internal.h"

// ===========================================================================
// Builders (UI thread)
// ===========================================================================

static void net_v15_copy_text(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    if (len > 0) {
        memcpy(out, text.ptr, len);
    }
    out[len] = '\0';
}

static uint8_t *net_v15_dup_bytes(ByteSlice bytes) {
    uint8_t *copy = malloc(bytes.len);
    if (copy != NULL) {
        memcpy(copy, bytes.ptr, bytes.len);
    }
    return copy;
}

ErrCode net_command_make_channel_update(uint64_t channel_id, ProtoChannelUpdateOp op, StrSlice text,
                                        ProtoVisibility visibility, NetCommand *out_cmd) {
    if (out_cmd == NULL || text.len > PROTO_MAX_DESCRIPTION_BYTES) {
        return ERR_INVALID_ARG;
    }
    Packet probe = {0};
    probe.type = PACKET_CHANNEL_UPDATE;
    probe.data.channel_update.channel_id = channel_id;
    probe.data.channel_update.op = op;
    probe.data.channel_update.text = text;
    probe.data.channel_update.visibility = visibility;
    uint8_t scratch[PROTO_MAX_DESCRIPTION_BYTES + 32u];
    size_t len = 0;
    if (proto_packet_encode(&probe, scratch, sizeof(scratch), &len) != ERR_OK) {
        return ERR_INVALID_ARG;  // Exactly what the encoder (and the hub) would refuse.
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CHANNEL_UPDATE;
    cmd.data.channel_update.channel_id = channel_id;
    cmd.data.channel_update.op = op;
    net_v15_copy_text(cmd.data.channel_update.text, sizeof(cmd.data.channel_update.text), text);
    cmd.data.channel_update.text_len = text.len;
    cmd.data.channel_update.visibility = visibility;
    *out_cmd = cmd;
    return ERR_OK;
}

// Sorts a small id list in place (insertion sort: at most 16 ids) and
// rejects zeros and duplicates.
static bool net_v15_sort_ids(uint64_t *ids, size_t count) {
    for (size_t i = 1; i < count; i++) {
        uint64_t key = ids[i];
        size_t j = i;
        while (j > 0 && ids[j - 1] > key) {
            ids[j] = ids[j - 1];
            j--;
        }
        ids[j] = key;
    }
    for (size_t i = 0; i < count; i++) {
        if (ids[i] == 0 || (i > 0 && ids[i] == ids[i - 1])) {
            return false;
        }
    }
    return true;
}

ErrCode net_command_make_open_group_dm(const uint64_t *member_ids, size_t count, NetCommand *out_cmd) {
    if (out_cmd == NULL || member_ids == NULL || count < PROTO_MIN_GROUP_DM_OTHERS ||
        count > PROTO_MAX_GROUP_DM_OTHERS) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_OPEN_GROUP_DM;
    memcpy(cmd.data.open_group_dm.member_ids, member_ids, count * sizeof(uint64_t));
    if (!net_v15_sort_ids(cmd.data.open_group_dm.member_ids, count)) {
        return ERR_INVALID_ARG;
    }
    cmd.data.open_group_dm.member_count = count;
    proto_ids_write(cmd.data.open_group_dm.member_ids, count, cmd.data.open_group_dm.wire_ids);
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_guest_invite(uint64_t expires_in_ms, uint32_t max_uses, ProtoGuestKind kind,
                                      const uint64_t *channel_ids, size_t count, NetCommand *out_cmd) {
    size_t max_count = (kind == PROTO_GUEST_SINGLE) ? 1u : PROTO_MAX_GUEST_CHANNELS;
    bool is_kind_ok = kind == PROTO_GUEST_SINGLE || kind == PROTO_GUEST_MULTI;
    if (out_cmd == NULL || channel_ids == NULL || !is_kind_ok || count == 0 || count > max_count ||
        expires_in_ms > PROTO_MAX_INVITE_TTL_MS || max_uses > PROTO_MAX_INVITE_USES) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_GUEST_INVITE_CREATE;
    cmd.data.guest_invite_create.expires_in_ms = expires_in_ms;
    cmd.data.guest_invite_create.max_uses = max_uses;
    cmd.data.guest_invite_create.guest_kind = kind;
    memcpy(cmd.data.guest_invite_create.channel_ids, channel_ids, count * sizeof(uint64_t));
    if (!net_v15_sort_ids(cmd.data.guest_invite_create.channel_ids, count)) {
        return ERR_INVALID_ARG;
    }
    cmd.data.guest_invite_create.channel_count = count;
    proto_ids_write(cmd.data.guest_invite_create.channel_ids, count, cmd.data.guest_invite_create.wire_ids);
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_sidebar_sync(uint64_t version, ByteSlice blob, NetCommand *out_cmd) {
    if (out_cmd == NULL || version == 0 || blob.ptr == NULL || blob.len == 0 ||
        blob.len > PROTO_MAX_SIDEBAR_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SIDEBAR_SYNC;
    cmd.data.sidebar_sync.version = version;
    cmd.data.sidebar_sync.blob = net_v15_dup_bytes(blob);
    if (cmd.data.sidebar_sync.blob == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cmd.data.sidebar_sync.blob_len = blob.len;
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_doc_op(uint64_t channel_id, uint64_t doc_id, ProtoDocKind kind, uint64_t client_nonce,
                                uint64_t recipient_id, uint32_t key_id, ByteSlice ciphertext, NetCommand *out_cmd) {
    bool is_keys = kind == PROTO_DOC_KEYS;
    if (out_cmd == NULL || channel_id == 0 || key_id == 0 || (uint32_t)kind > (uint32_t)PROTO_DOC_BOOKMARKS ||
        is_keys != (doc_id == 0) || is_keys != (recipient_id != 0) || ciphertext.ptr == NULL ||
        ciphertext.len == 0 || ciphertext.len > PROTO_MAX_DOC_OP_BYTES) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_DOC_OP;
    cmd.data.doc_op.channel_id = channel_id;
    cmd.data.doc_op.doc_id = doc_id;
    cmd.data.doc_op.doc_kind = kind;
    cmd.data.doc_op.client_nonce = client_nonce;
    cmd.data.doc_op.recipient_id = recipient_id;
    cmd.data.doc_op.key_id = key_id;
    cmd.data.doc_op.ciphertext = net_v15_dup_bytes(ciphertext);
    if (cmd.data.doc_op.ciphertext == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cmd.data.doc_op.ciphertext_len = ciphertext.len;
    *out_cmd = cmd;
    return ERR_OK;
}

// ===========================================================================
// Commands -> packets (network thread)
// ===========================================================================

// The packet borrows the command's storage (the builders wrote the id lists
// in wire form), and the command outlives the encode.
void net_v15_command_to_packet(const NetCommand *cmd, Packet *p) {
    switch (cmd->type) {
    case NET_CMD_CHANNEL_LIST_PUBLIC:
        p->type = PACKET_CHANNEL_LIST_PUBLIC;
        break;
    case NET_CMD_CHANNEL_JOIN:
        p->type = PACKET_CHANNEL_JOIN;
        p->data.channel_join.channel_id = cmd->data.channel_join.channel_id;
        break;
    case NET_CMD_CHANNEL_UPDATE:
        p->type = PACKET_CHANNEL_UPDATE;
        p->data.channel_update.channel_id = cmd->data.channel_update.channel_id;
        p->data.channel_update.op = cmd->data.channel_update.op;
        p->data.channel_update.text = str_make(cmd->data.channel_update.text, cmd->data.channel_update.text_len);
        p->data.channel_update.visibility = cmd->data.channel_update.visibility;
        break;
    case NET_CMD_OPEN_GROUP_DM:
        p->type = PACKET_OPEN_GROUP_DM;
        p->data.open_group_dm.member_ids =
            bytes_make(cmd->data.open_group_dm.wire_ids, cmd->data.open_group_dm.member_count * 8u);
        break;
    case NET_CMD_CONVERT_GROUP_DM:
        p->type = PACKET_CONVERT_GROUP_DM;
        p->data.convert_group_dm.channel_id = cmd->data.convert_group_dm.channel_id;
        p->data.convert_group_dm.name = str_from_cstr(cmd->data.convert_group_dm.name);
        break;
    case NET_CMD_GUEST_INVITE_CREATE:
        p->type = PACKET_GUEST_INVITE_CREATE;
        p->data.guest_invite_create.expires_in_ms = cmd->data.guest_invite_create.expires_in_ms;
        p->data.guest_invite_create.max_uses = cmd->data.guest_invite_create.max_uses;
        p->data.guest_invite_create.guest_kind = cmd->data.guest_invite_create.guest_kind;
        p->data.guest_invite_create.channel_ids =
            bytes_make(cmd->data.guest_invite_create.wire_ids, cmd->data.guest_invite_create.channel_count * 8u);
        break;
    case NET_CMD_DOC_SYNC:
        p->type = PACKET_DOC_SYNC;
        p->data.doc_sync.channel_id = cmd->data.doc_sync.channel_id;
        p->data.doc_sync.after_seq = cmd->data.doc_sync.after_seq;
        break;
    case NET_CMD_SIDEBAR_SYNC:
        p->type = PACKET_SIDEBAR_SYNC;
        p->data.sidebar_sync.version = cmd->data.sidebar_sync.version;
        p->data.sidebar_sync.blob = bytes_make(cmd->data.sidebar_sync.blob, cmd->data.sidebar_sync.blob_len);
        break;
    case NET_CMD_DOC_OP:
        p->type = PACKET_DOC_OP;
        p->data.doc_op.channel_id = cmd->data.doc_op.channel_id;
        p->data.doc_op.doc_id = cmd->data.doc_op.doc_id;
        p->data.doc_op.doc_kind = cmd->data.doc_op.doc_kind;
        p->data.doc_op.client_nonce = cmd->data.doc_op.client_nonce;
        p->data.doc_op.recipient_id = cmd->data.doc_op.recipient_id;
        p->data.doc_op.key_id = cmd->data.doc_op.key_id;
        p->data.doc_op.ciphertext = bytes_make(cmd->data.doc_op.ciphertext, cmd->data.doc_op.ciphertext_len);
        break;
    default:
        break;
    }
}

void net_v15_command_release(NetCommand *cmd) {
    if (cmd->type == NET_CMD_SIDEBAR_SYNC) {
        free(cmd->data.sidebar_sync.blob);
        cmd->data.sidebar_sync.blob = NULL;
        cmd->data.sidebar_sync.blob_len = 0;
    } else if (cmd->type == NET_CMD_DOC_OP) {
        free(cmd->data.doc_op.ciphertext);
        cmd->data.doc_op.ciphertext = NULL;
        cmd->data.doc_op.ciphertext_len = 0;
    }
}

// ===========================================================================
// Packets -> events (network thread)
// ===========================================================================

// NULL for an empty text; ERR_OUT_OF_MEMORY when the copy fails.
static ErrCode net_v15_dup_text(StrSlice text, char **out) {
    *out = NULL;
    if (text.len == 0) {
        return ERR_OK;
    }
    char *copy = malloc(text.len + 1u);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, text.ptr, text.len);
    copy[text.len] = '\0';
    *out = copy;
    return ERR_OK;
}

ErrCode net_v15_on_channel(const Packet *p, NetEvent *evt) {
    evt->data.channel.kind = p->data.channel.kind;
    evt->data.channel.visibility = p->data.channel.visibility;
    evt->data.channel.flags = p->data.channel.flags;
    evt->data.channel.creator_id = p->data.channel.creator_id;
    net_v15_copy_text(evt->data.channel.topic, sizeof(evt->data.channel.topic), p->data.channel.topic);
    evt->data.channel.docs_rev = p->data.channel.docs_rev;
    evt->data.channel.member_epoch = p->data.channel.member_epoch;
    evt->data.channel.crypto_id = p->data.channel.crypto_id;
    return net_v15_dup_text(p->data.channel.description, &evt->data.channel.description);
}

static ErrCode net_v15_on_directory(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_CHANNEL_DIRECTORY;
    evt->data.channel_directory.channel_id = p->data.channel_directory.channel_id;
    net_v15_copy_text(evt->data.channel_directory.name, sizeof(evt->data.channel_directory.name),
                      p->data.channel_directory.name);
    net_v15_copy_text(evt->data.channel_directory.topic, sizeof(evt->data.channel_directory.topic),
                      p->data.channel_directory.topic);
    evt->data.channel_directory.flags = p->data.channel_directory.flags;
    evt->data.channel_directory.is_member = p->data.channel_directory.is_member;
    evt->data.channel_directory.member_count = p->data.channel_directory.member_count;
    evt->data.channel_directory.creator_id = p->data.channel_directory.creator_id;
    evt->data.channel_directory.created_at_ms = p->data.channel_directory.created_at_ms;
    return net_v15_dup_text(p->data.channel_directory.description, &evt->data.channel_directory.description);
}

static ErrCode net_v15_on_doc_op(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_DOC_OP;
    evt->data.doc_op.channel_id = p->data.doc_op.channel_id;
    evt->data.doc_op.doc_id = p->data.doc_op.doc_id;
    evt->data.doc_op.doc_kind = p->data.doc_op.doc_kind;
    evt->data.doc_op.client_nonce = p->data.doc_op.client_nonce;
    evt->data.doc_op.recipient_id = p->data.doc_op.recipient_id;
    evt->data.doc_op.key_id = p->data.doc_op.key_id;
    evt->data.doc_op.seq = p->data.doc_op.seq;
    evt->data.doc_op.author_id = p->data.doc_op.author_id;
    evt->data.doc_op.sent_at_ms = p->data.doc_op.sent_at_ms;
    evt->data.doc_op.member_epoch = p->data.doc_op.member_epoch;
    evt->data.doc_op.ciphertext = net_v15_dup_bytes(p->data.doc_op.ciphertext);
    if (evt->data.doc_op.ciphertext == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    evt->data.doc_op.ciphertext_len = p->data.doc_op.ciphertext.len;
    return ERR_OK;
}

static ErrCode net_v15_on_sidebar(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_SIDEBAR_SYNC;
    evt->data.sidebar_sync.version = p->data.sidebar_sync.version;
    evt->data.sidebar_sync.updated_at_ms = p->data.sidebar_sync.updated_at_ms;
    evt->data.sidebar_sync.blob = net_v15_dup_bytes(p->data.sidebar_sync.blob);
    if (evt->data.sidebar_sync.blob == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    evt->data.sidebar_sync.blob_len = p->data.sidebar_sync.blob.len;
    return ERR_OK;
}

ErrCode net_v15_on_packet(const Packet *p, NetEvent *evt) {
    switch (p->type) {
    case PACKET_CHANNEL_DIRECTORY: return net_v15_on_directory(p, evt);
    case PACKET_CHANNEL_LIST_DONE:
        evt->type = NET_EVT_CHANNEL_LIST_DONE;
        evt->data.channel_list_done.count = p->data.channel_list_done.count;
        return ERR_OK;
    case PACKET_CHANNEL_REMOVED:
        evt->type = NET_EVT_CHANNEL_REMOVED;
        evt->data.channel_removed.channel_id = p->data.channel_removed.channel_id;
        evt->data.channel_removed.by_user_id = p->data.channel_removed.by_user_id;
        return ERR_OK;
    case PACKET_DOC_OP:            return net_v15_on_doc_op(p, evt);
    case PACKET_DOC_SYNC_DONE:
        evt->type = NET_EVT_DOC_SYNC_DONE;
        evt->data.doc_sync_done.channel_id = p->data.doc_sync_done.channel_id;
        evt->data.doc_sync_done.up_to_seq = p->data.doc_sync_done.up_to_seq;
        evt->data.doc_sync_done.has_more = p->data.doc_sync_done.has_more;
        return ERR_OK;
    case PACKET_SIDEBAR_SYNC:      return net_v15_on_sidebar(p, evt);
    default:                       return ERR_MALFORMED_PACKET;
    }
}

void net_v15_event_release(NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_CHANNEL:
        free(evt->data.channel.description);
        evt->data.channel.description = NULL;
        break;
    case NET_EVT_CHANNEL_DIRECTORY:
        free(evt->data.channel_directory.description);
        evt->data.channel_directory.description = NULL;
        break;
    case NET_EVT_DOC_OP:
        free(evt->data.doc_op.ciphertext);
        evt->data.doc_op.ciphertext = NULL;
        evt->data.doc_op.ciphertext_len = 0;
        break;
    case NET_EVT_SIDEBAR_SYNC:
        free(evt->data.sidebar_sync.blob);
        evt->data.sidebar_sync.blob = NULL;
        evt->data.sidebar_sync.blob_len = 0;
        break;
    default:
        break;
    }
}
