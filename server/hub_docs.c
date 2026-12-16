// Part 16 (protocol v15): the per-channel document log (canvases, lists,
// the bookmarks bar and their key shares) and the personal sidebar layout.
//
// Security model:
//   * Document ops are opaque E2EE ciphertext. The hub sees only who wrote
//     to which document of which channel, and orders the ops: each channel
//     has one log whose seq goes 1, 2, 3, ... without gaps, so a client that
//     sees a gap knows to DOC_SYNC.
//   * Only members write or read a channel's log. A key share (KEYS, doc 0)
//     must name a current member; every member sees which shares exist so
//     any of them can fill a gap, but only the recipient can open one.
//   * An archived channel takes key shares only (people who still read it
//     need keys); nothing new is written to its documents.
//   * Caps: HUB_MAX_DOCS_PER_CHANNEL documents, HUB_MAX_OPS_PER_DOC ops per
//     document, and every op counts against the author's storage quota.
//   * The sidebar layout is an opaque blob sealed by the client for itself
//     (like Part 14B bookmarks): last writer wins by version.

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

// Bookkeeping bytes counted per stored op on top of its ciphertext.
#define HUB_DOC_OP_OVERHEAD_BYTES 64u

_Static_assert(PROTO_MAX_BOOKMARK_BLOB_BYTES >= SDB_MAX_SIDEBAR_BLOB_BYTES, "sidebar blobs use the bookmark scratch buffer");

// ===========================================================================
// Startup
// ===========================================================================

static void hub_load_docs_row(uint64_t channel_id, uint32_t doc_count, uint64_t max_seq, void *userdata) {
    Hub *hub = userdata;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch >= 0 && !hub->channels[ch].is_deleted) {
        hub->channels[ch].doc_count = doc_count;
        hub->channels[ch].docs_rev = max_seq;
    }
}

ErrCode hub_load_docs(Hub *hub) {
    return sdb_load_channel_docs(hub->db, hub_load_docs_row, hub);
}

// ===========================================================================
// DOC_OP
// ===========================================================================

// Whether the op may be stored; on false the reason was sent (or, for a key
// share to someone no longer a member, quietly dropped).
static bool hub_doc_op_target_ok(Hub *hub, HubConn *conn, int32_t ch, const Packet *p) {
    uint64_t channel_id = p->data.doc_op.channel_id;
    if (p->data.doc_op.doc_kind == PROTO_DOC_KEYS) {
        // The sender's member list may lag by one event (as Sender Keys).
        int32_t recipient = hub_find_user_by_id(hub, p->data.doc_op.recipient_id);
        return recipient >= 0 && hub_is_member(hub, recipient, ch);
    }
    if (hub_refuse_if_archived(hub, conn, ch)) {
        return false;
    }
    // One bookmarks bar per channel: always document 1.
    if (p->data.doc_op.doc_kind == PROTO_DOC_BOOKMARKS && p->data.doc_op.doc_id != 1u) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return false;
    }
    return true;
}

// Checks the document's kind and caps. *out_is_new: the first op creates it.
static ErrCode hub_doc_op_fits(Hub *hub, HubConn *conn, int32_t ch, const Packet *p, bool *out_ok,
                               bool *out_is_new) {
    uint64_t channel_id = p->data.doc_op.channel_id;
    bool found = false;
    uint8_t kind = 0;
    uint32_t op_count = 0;
    *out_ok = false;
    ErrCode err = sdb_doc_info(hub->db, channel_id, p->data.doc_op.doc_id, &found, &kind, &op_count);
    if (err != ERR_OK) {
        return err;
    }
    if (found && kind != (uint8_t)p->data.doc_op.doc_kind) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);  // A canvas never becomes a list.
        return ERR_OK;
    }
    bool is_full = found ? op_count >= HUB_MAX_OPS_PER_DOC
                         : hub->channels[ch].doc_count >= HUB_MAX_DOCS_PER_CHANNEL;
    uint64_t bytes = (uint64_t)p->data.doc_op.ciphertext.len + HUB_DOC_OP_OVERHEAD_BYTES;
    if (is_full || !hub_quota_allows(hub, conn->user_index, bytes)) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    *out_ok = true;
    *out_is_new = !found;
    return ERR_OK;
}

static Packet hub_doc_op_packet(const SdbDocOp *op) {
    Packet p = {0};
    p.type = PACKET_DOC_OP;
    p.data.doc_op.is_from_server = true;
    p.data.doc_op.channel_id = op->channel_id;
    p.data.doc_op.doc_id = op->doc_id;
    p.data.doc_op.doc_kind = (ProtoDocKind)op->doc_kind;
    p.data.doc_op.client_nonce = op->client_nonce;
    p.data.doc_op.recipient_id = op->recipient_id;
    p.data.doc_op.key_id = op->key_id;
    p.data.doc_op.ciphertext = op->ciphertext;
    p.data.doc_op.seq = op->seq;
    p.data.doc_op.author_id = op->author_id;
    p.data.doc_op.sent_at_ms = op->sent_at_ms;
    p.data.doc_op.member_epoch = op->member_epoch;
    return p;
}

static ErrCode hub_store_doc_op(Hub *hub, HubConn *conn, int32_t ch, const Packet *p, bool is_new) {
    HubChannel *channel = &hub->channels[ch];
    SdbDocOp op = {
        .channel_id = channel->id,
        .seq = channel->docs_rev + 1u,
        .doc_id = p->data.doc_op.doc_id,
        .doc_kind = (uint8_t)p->data.doc_op.doc_kind,
        .author_id = hub->users[conn->user_index].id,
        .recipient_id = p->data.doc_op.recipient_id,
        .key_id = p->data.doc_op.key_id,
        .client_nonce = p->data.doc_op.client_nonce,
        .sent_at_ms = hub_wall_clock_ms(),
        .member_epoch = channel->member_epoch,
        .ciphertext = p->data.doc_op.ciphertext,
    };
    ErrCode err = sdb_append_doc_op(hub->db, &op, is_new);
    if (err != ERR_OK) {
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    channel->docs_rev = op.seq;
    if (is_new) {
        channel->doc_count++;
    }
    hub->users[conn->user_index].stored_bytes += (uint64_t)op.ciphertext.len + HUB_DOC_OP_OVERHEAD_BYTES;
    // Every member (the author included: the echo carries its nonce and the
    // assigned seq). Others see the author's nonce too; it is not secret.
    Packet relay = hub_doc_op_packet(&op);
    hub_send_to_members(hub, ch, &relay);
    if (hub->channels[ch].is_shared) {
        hub_fed_on_doc_op(hub, ch, conn->user_index, op.doc_id, op.doc_kind, op.seq, op.ciphertext);
    }
    return ERR_OK;
}

ErrCode hub_handle_doc_op(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.doc_op.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_doc_op_target_ok(hub, conn, ch, p) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    bool is_ok = false;
    bool is_new = false;
    ErrCode err = hub_doc_op_fits(hub, conn, ch, p, &is_ok, &is_new);
    if (err != ERR_OK || !is_ok) {
        return err;
    }
    return hub_store_doc_op(hub, conn, ch, p, is_new);
}

// ===========================================================================
// DOC_SYNC
// ===========================================================================

typedef struct {
    HubConn *conn;
    size_t budget_bytes;
    size_t used_bytes;
    uint32_t sent;
    uint64_t last_seq;
    bool has_more;
} DocSyncPage;

static bool hub_doc_sync_visit(const SdbDocOp *op, void *userdata) {
    DocSyncPage *page = userdata;
    size_t wire = PROTO_FRAME_HEADER_BYTES + op->ciphertext.len + HUB_DOC_OP_OVERHEAD_BYTES + CRYPTO_STREAM_ABYTES;
    if (page->sent >= HUB_DOC_SYNC_PAGE_OPS || page->used_bytes + wire > page->budget_bytes) {
        page->has_more = true;
        return false;
    }
    Packet p = hub_doc_op_packet(op);
    p.data.doc_op.client_nonce = 0;  // Only a live echo carries it.
    hub_send(page->conn, &p);
    page->used_bytes += wire;
    page->sent++;
    page->last_seq = op->seq;
    return true;
}

static size_t hub_doc_sync_budget(const HubConn *conn) {
    size_t free_bytes = link_tx_free(conn->link);
    if (free_bytes <= HUB_LIVE_RESERVE_BYTES) {
        return 0;
    }
    size_t budget = free_bytes - HUB_LIVE_RESERVE_BYTES;
    return (budget < HUB_DOC_SYNC_PAGE_BYTES) ? budget : HUB_DOC_SYNC_PAGE_BYTES;
}

ErrCode hub_handle_doc_sync(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.doc_sync.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    DocSyncPage page = {.conn = conn, .budget_bytes = hub_doc_sync_budget(conn),
                        .last_seq = p->data.doc_sync.after_seq};
    // One extra row tells us whether more remain after a full page.
    ErrCode err = sdb_visit_doc_ops_after(hub->db, channel_id, p->data.doc_sync.after_seq,
                                          HUB_DOC_SYNC_PAGE_OPS + 1u, hub_doc_sync_visit, &page);
    if (err != ERR_OK) {
        return err;
    }
    Packet done = {0};
    done.type = PACKET_DOC_SYNC_DONE;
    done.data.doc_sync_done.channel_id = channel_id;
    done.data.doc_sync_done.up_to_seq = page.last_seq;
    done.data.doc_sync_done.has_more = page.has_more;
    hub_send(conn, &done);
    return ERR_OK;
}

// ===========================================================================
// SIDEBAR_SYNC
// ===========================================================================

static Packet hub_sidebar_packet(uint64_t version, int64_t updated_at_ms, ByteSlice blob) {
    Packet p = {0};
    p.type = PACKET_SIDEBAR_SYNC;
    p.data.sidebar_sync.is_from_server = true;
    p.data.sidebar_sync.version = version;
    p.data.sidebar_sync.updated_at_ms = updated_at_ms;
    p.data.sidebar_sync.blob = blob;
    return p;
}

// Small (at most 16 kB), so it rides in the bookmarks bootstrap step.
void hub_boot_sidebar(Hub *hub, HubConn *conn) {
    uint64_t user_id = hub->users[conn->user_index].id;
    uint64_t version = 0;
    int64_t updated_at_ms = 0;
    size_t len = 0;
    bool found = false;
    ErrCode err = sdb_get_user_sidebar(hub->db, user_id, &version, &updated_at_ms, hub->scratch_blob_buf,
                                       PROTO_MAX_BOOKMARK_BLOB_BYTES, &len, &found);
    if (err != ERR_OK) {
        LOG_WARN("sidebar bootstrap failed for user %llu: %s", (unsigned long long)user_id, err_str(err));
        return;
    }
    if (found) {
        Packet p = hub_sidebar_packet(version, updated_at_ms, bytes_make(hub->scratch_blob_buf, len));
        hub_send(conn, &p);
    }
}

ErrCode hub_handle_sidebar_sync(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    uint64_t stored_version = 0;
    int64_t stored_at = 0;
    size_t stored_len = 0;
    bool found = false;
    ErrCode err = sdb_get_user_sidebar(hub->db, user_id, &stored_version, &stored_at, hub->scratch_blob_buf,
                                       PROTO_MAX_BOOKMARK_BLOB_BYTES, &stored_len, &found);
    if (err != ERR_OK) {
        return err;
    }
    if (found && p->data.sidebar_sync.version <= stored_version) {
        // Stale: the newer layout goes back to the writer only.
        Packet reply = hub_sidebar_packet(stored_version, stored_at, bytes_make(hub->scratch_blob_buf, stored_len));
        hub_send(conn, &reply);
        return ERR_OK;
    }
    int64_t now_ms = hub_wall_clock_ms();
    err = sdb_set_user_sidebar(hub->db, user_id, p->data.sidebar_sync.version, now_ms, p->data.sidebar_sync.blob);
    if (err != ERR_OK) {
        return err;
    }
    Packet relay = hub_sidebar_packet(p->data.sidebar_sync.version, now_ms, p->data.sidebar_sync.blob);
    hub_send_to_user(hub, conn->user_index, &relay);  // Every device of this account.
    return ERR_OK;
}
