// Custom emotes and message reactions on the hub (Part 4).
//
// Security model:
//   * Reactions are a closed vocabulary: the name must be a standard emoji
//     shortcode (core/emoji_data) or a registered emote. Arbitrary Unicode
//     never becomes a reaction key, so reactions cannot carry spoofing text,
//     and each message holds at most HUB_MAX_REACTIONS_PER_MESSAGE names.
//   * Reacting needs channel membership, and the message must belong to that
//     channel; anything else gets FORBIDDEN, like other channel operations.
//   * Emotes are registered only from blobs the user uploaded (proof of
//     possession, as for attachments), at most EMOTE_MAX_BYTES each and
//     EMOTE_MAX_COUNT in total. The hub cannot decode images; clients treat
//     emote bytes as hostile and enforce EMOTE_MAX_SIDE / EMOTE_MAX_FRAMES
//     when decoding.
//   * Every change takes a token from the user's rate-limit bucket.
//   * Part 21: the workspace emoji policy may restrict adding to admins;
//     admins delete and rename emotes (announced as EMOTE with is_deleted, or
//     the same id under its new name). Deleting frees the name; the image
//     blob is reclaimed by the next retention run once nothing uses it.

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

// REACTION packets per sync query (one extra row detects "more").
#define HUB_SYNC_REACTION_ROWS 1024u

// ===========================================================================
// Emote registry
// ===========================================================================

static int32_t hub_find_emote(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->emote_count; i++) {
        if (str_equals(str_make(hub->emotes[i].name, hub->emotes[i].name_len), name)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static ErrCode hub_append_emote(Hub *hub, uint64_t id, StrSlice name, const uint8_t *sha256, uint64_t size,
                                uint64_t creator_id) {
    if (hub->emote_count >= EMOTE_MAX_COUNT || id == 0 || creator_id == 0 || !emote_name_is_valid(name) ||
        size == 0 || size > EMOTE_MAX_BYTES || hub_find_emote(hub, name) >= 0) {
        return ERR_INVALID_ARG;
    }
    HubEmote *e = &hub->emotes[hub->emote_count];
    memset(e, 0, sizeof(*e));
    e->id = id;
    e->creator_id = creator_id;
    memcpy(e->name, name.ptr, name.len);
    e->name_len = name.len;
    memcpy(e->sha256, sha256, ATTACH_SHA256_BYTES);
    e->size = size;
    hub->emote_count++;
    return ERR_OK;
}

// Rows from disk are validated like network input.
static void hub_load_emote_row(const SdbEmote *row, void *userdata) {
    if (hub_append_emote(userdata, row->id, row->name, row->sha256, row->size, row->creator_id) != ERR_OK) {
        LOG_WARN("skipping invalid stored emote (id %llu)", (unsigned long long)row->id);
    }
}

ErrCode hub_load_emotes(Hub *hub) {
    ErrCode err = sdb_load_emotes(hub->db, hub_load_emote_row, hub);
    if (err == ERR_OK) {
        err = sdb_max_reaction_seq(hub->db, &hub->last_reaction_seq);
    }
    return err;
}

static Packet hub_emote_packet(const HubEmote *e) {
    Packet p = {0};
    p.type = PACKET_EMOTE;
    p.data.emote.emote_id = e->id;
    p.data.emote.creator_id = e->creator_id;
    p.data.emote.name = str_make(e->name, e->name_len);
    memcpy(p.data.emote.sha256, e->sha256, ATTACH_SHA256_BYTES);
    p.data.emote.size = e->size;
    return p;
}

void hub_boot_emotes(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->emote_count && !conn->should_close &&
           link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES) {
        Packet p = hub_emote_packet(&hub->emotes[conn->boot_i]);
        hub_send(conn, &p);
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->emote_count) {
        conn->boot_phase = BOOT_USER_GROUPS;
        conn->boot_i = 0;
    }
}

// Emotes are hub-wide: every chat connection hears about a new one. A
// connection still in bootstrap may get it twice; clients dedupe by id.
static void hub_broadcast_emote(Hub *hub, const HubEmote *e) {
    Packet p = hub_emote_packet(e);
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index >= 0 && !conn->should_close && !conn->is_data) {
            hub_send(conn, &p);
        }
    }
}

// Checks done before the database insert; sends the refusal itself.
static bool hub_emote_add_allowed(Hub *hub, HubConn *conn, const Packet *p) {
    StrSlice name = p->data.emote_add.name;
    if (hub_find_emote(hub, name) >= 0) {
        hub_send_error(conn, PROTO_ERR_EMOTE_EXISTS, 0);
        return false;
    }
    if (hub->emote_count >= EMOTE_MAX_COUNT) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return false;
    }
    return true;
}

ErrCode hub_handle_emote_add(Hub *hub, HubConn *conn, const Packet *p) {
    if (hub->emoji_policy == PROTO_EMOJI_POLICY_ADMINS && !hub_user_is_admin(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0) || !hub_emote_add_allowed(hub, conn, p)) {
        return ERR_OK;
    }
    const HubUser *user = &hub->users[conn->user_index];
    bool is_owned = false;
    uint64_t stored_size = 0;
    ErrCode err = sdb_blob_owned(hub->db, p->data.emote_add.sha256, user->id, &is_owned, &stored_size);
    if (err != ERR_OK) {
        return err;
    }
    if (!is_owned || stored_size != p->data.emote_add.size) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, 0);  // Same answer as for posts.
        return ERR_OK;
    }
    uint64_t id = 0;
    err = sdb_insert_emote(hub->db, p->data.emote_add.name, p->data.emote_add.sha256, stored_size, user->id,
                           hub_wall_clock_ms(), &id);
    if (err == ERR_ALREADY_EXISTS) {
        hub_send_error(conn, PROTO_ERR_EMOTE_EXISTS, 0);
        return ERR_OK;
    }
    if (err == ERR_OK) {
        err = hub_append_emote(hub, id, p->data.emote_add.name, p->data.emote_add.sha256, stored_size, user->id);
    }
    if (err != ERR_OK) {
        return err;
    }
    LOG_INFO("emote %llu registered by user %llu", (unsigned long long)id, (unsigned long long)user->id);
    hub_broadcast_emote(hub, &hub->emotes[hub->emote_count - 1u]);
    return ERR_OK;
}

// ===========================================================================
// Administration (Part 21)
// ===========================================================================

int32_t hub_find_emote_by_id(const Hub *hub, uint64_t emote_id) {
    for (uint32_t i = 0; i < hub->emote_count; i++) {
        if (hub->emotes[i].id == emote_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

ErrCode hub_emote_delete(Hub *hub, int32_t emote_index) {
    HubEmote gone = hub->emotes[emote_index];
    ErrCode err = sdb_delete_emote(hub->db, gone.id);
    if (err != ERR_OK) {
        return err;
    }
    uint32_t tail = hub->emote_count - (uint32_t)emote_index - 1u;
    if (tail > 0) {
        memmove(&hub->emotes[emote_index], &hub->emotes[emote_index + 1], tail * sizeof(HubEmote));
    }
    hub->emote_count--;
    Packet p = hub_emote_packet(&gone);
    p.data.emote.is_deleted = true;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index >= 0 && !conn->should_close && !conn->is_data) {
            hub_send(conn, &p);
        }
    }
    return ERR_OK;
}

ErrCode hub_emote_rename(Hub *hub, int32_t emote_index, StrSlice name) {
    if (!emote_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    int32_t existing = hub_find_emote(hub, name);
    if (existing == emote_index) {
        return ERR_OK;
    }
    if (existing >= 0) {
        return ERR_ALREADY_EXISTS;
    }
    HubEmote *e = &hub->emotes[emote_index];
    ErrCode err = sdb_rename_emote(hub->db, e->id, name);
    if (err != ERR_OK) {
        return err;
    }
    memcpy(e->name, name.ptr, name.len);
    e->name[name.len] = '\0';
    e->name_len = name.len;
    hub_broadcast_emote(hub, e);  // Same id, new name: clients replace it.
    return ERR_OK;
}

// ===========================================================================
// Reactions
// ===========================================================================

static bool hub_reaction_name_known(const Hub *hub, StrSlice name) {
    return emoji_find(name) >= 0 || hub_find_emote(hub, name) >= 0;
}

// Membership, message ownership, vocabulary. Sends the refusal itself.
static ErrCode hub_react_check(Hub *hub, HubConn *conn, const Packet *p, int32_t *out_channel, bool *out_ok) {
    *out_ok = false;
    uint64_t channel_id = p->data.react.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    if (!seglog_has_message(hub->seglog, channel_id, p->data.react.message_id)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_reaction_name_known(hub, p->data.react.name)) {
        hub_send_error(conn, PROTO_ERR_UNKNOWN_EMOJI, channel_id);
        return ERR_OK;
    }
    *out_channel = ch;
    *out_ok = true;
    return ERR_OK;
}

// Adding a NEW name to a message that already has the maximum is refused.
static ErrCode hub_react_within_cap(Hub *hub, HubConn *conn, const Packet *p, bool *out_ok) {
    uint32_t distinct = 0;
    bool has_name = false;
    ErrCode err = sdb_reaction_names(hub->db, p->data.react.message_id, p->data.react.name, &distinct, &has_name);
    *out_ok = (err == ERR_OK) && (has_name || distinct < HUB_MAX_REACTIONS_PER_MESSAGE);
    if (err == ERR_OK && !*out_ok) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, p->data.react.channel_id);
    }
    return err;
}

ErrCode hub_handle_react(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t ch = -1;
    bool is_ok = false;
    ErrCode err = hub_react_check(hub, conn, p, &ch, &is_ok);
    if (err != ERR_OK || !is_ok || hub_refuse_if_archived(hub, conn, ch)) {
        return err;
    }
    uint64_t user_id = hub->users[conn->user_index].id;
    bool is_active = false;
    err = sdb_reaction_is_active(hub->db, p->data.react.message_id, user_id, p->data.react.name, &is_active);
    if (err != ERR_OK || is_active == p->data.react.is_add) {
        return err;  // Already in that state: nothing to store or announce.
    }
    if (p->data.react.is_add) {
        err = hub_react_within_cap(hub, conn, p, &is_ok);
        if (err != ERR_OK || !is_ok) {
            return err;
        }
    }
    uint64_t seq = hub->last_reaction_seq + 1u;
    err = sdb_set_reaction(hub->db, p->data.react.message_id, user_id, p->data.react.name,
                           p->data.react.channel_id, p->data.react.is_add, seq);
    if (err != ERR_OK) {
        return err;
    }
    hub->last_reaction_seq = seq;
    Packet out = {0};
    out.type = PACKET_REACTION;
    out.data.reaction.channel_id = p->data.react.channel_id;
    out.data.reaction.message_id = p->data.react.message_id;
    out.data.reaction.user_id = user_id;
    out.data.reaction.seq = seq;
    out.data.reaction.name = p->data.react.name;
    out.data.reaction.is_active = p->data.react.is_add;
    // Same delivery rule as messages: only to connections that finished
    // syncing the channel; the rest pick it up from their next SYNC.
    hub_fan_out_message(hub, ch, &out);
    if (hub->channels[ch].is_shared) {
        hub_fed_on_reaction(hub, ch, conn->user_index, p->data.react.message_id, p->data.react.is_add,
                            p->data.react.name);
    }
    return ERR_OK;
}

// ===========================================================================
// Sync
// ===========================================================================

typedef struct {
    HubConn *conn;
    uint64_t channel_id;
    size_t budget_bytes;
    size_t used_bytes;
    uint32_t sent;
    uint64_t last_seq;
    bool has_more;
} ReactionPage;

static bool hub_sync_reaction_visit(const SdbReaction *row, void *userdata) {
    ReactionPage *page = userdata;
    // Rows that fail validation (a tampered database) are skipped, never sent.
    if (row->message_id == 0 || row->user_id == 0 || row->seq == 0 || !emoji_name_is_valid(row->name)) {
        page->last_seq = (row->seq > page->last_seq) ? row->seq : page->last_seq;
        return true;
    }
    size_t wire = PROTO_FRAME_HEADER_BYTES + 1u + 8u * 4u + 1u + row->name.len + 1u + CRYPTO_STREAM_ABYTES;
    if (page->sent >= HUB_SYNC_REACTION_ROWS || page->used_bytes + wire > page->budget_bytes) {
        page->has_more = true;
        return false;
    }
    Packet p = {0};
    p.type = PACKET_REACTION;
    p.data.reaction.channel_id = page->channel_id;
    p.data.reaction.message_id = row->message_id;
    p.data.reaction.user_id = row->user_id;
    p.data.reaction.seq = row->seq;
    p.data.reaction.name = row->name;
    p.data.reaction.is_active = row->is_active;
    hub_send(page->conn, &p);
    page->used_bytes += wire;
    page->sent++;
    page->last_seq = row->seq;
    return true;
}

ErrCode hub_sync_reactions(Hub *hub, HubConn *conn, uint64_t channel_id, uint64_t after_seq, size_t budget,
                           uint64_t *out_last_seq, bool *out_has_more) {
    ReactionPage page = {.conn = conn, .channel_id = channel_id, .budget_bytes = budget, .last_seq = after_seq};
    ErrCode err = sdb_visit_reactions_after(hub->db, channel_id, after_seq, HUB_SYNC_REACTION_ROWS + 1u,
                                            hub_sync_reaction_visit, &page);
    *out_last_seq = page.last_seq;
    *out_has_more = page.has_more;
    return err;
}
