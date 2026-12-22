#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub/hub_ctx.h"
#include "features/media/media_api.h"
#include "features/messaging/db_messages.h"
#include "features/messaging/messaging_api.h"

typedef struct {
    Hub *hub;
    HubConn *conn;
    size_t budget_bytes;
    size_t used_bytes;
    uint32_t max_messages;
    uint32_t sent;
    uint64_t last_id;
    bool has_more;
} SyncPage;

static bool hub_sync_seg_visit(const SegRecordView *rec, void *userdata) {
    SyncPage *page = userdata;
    if (rec->opcode == (uint8_t)PACKET_E2EE_MESSAGE || rec->opcode == (uint8_t)PACKET_MESSAGE) {
        bool redacted = false;
        if (sdb_record_is_redacted(page->hub->db, rec->message_id, &redacted) == ERR_OK &&
            redacted) {
            page->last_id = rec->message_id;
            return true;
        }
    }
    size_t wire = PROTO_FRAME_HEADER_BYTES + rec->payload.len + CRYPTO_STREAM_ABYTES;
    uint32_t cap = (page->max_messages > 0) ? page->max_messages : HUB_SYNC_PAGE_MESSAGES;
    if (page->sent >= cap || page->used_bytes + wire > page->budget_bytes) {
        page->has_more = true;
        return false;
    }
    ProtoFrameHeader hdr = {
        .opcode = rec->opcode,
        .flags = rec->frame_flags,
        .channel_id = rec->channel_id,
        .message_id = rec->message_id,
    };
    hub_send_raw(page->conn, &hdr, rec->payload);
    page->used_bytes += wire;
    page->sent++;
    page->last_id = rec->message_id;
    return true;
}

static size_t hub_sync_budget(const HubConn *conn) {
    size_t free_bytes = link_tx_free(conn->link);
    if (free_bytes <= HUB_LIVE_RESERVE_BYTES) {
        return 0;
    }
    size_t budget = free_bytes - HUB_LIVE_RESERVE_BYTES;
    return (budget < HUB_SYNC_PAGE_BYTES) ? budget : HUB_SYNC_PAGE_BYTES;
}

ErrCode hub_handle_backfill_all(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t cursor_ch = p->data.backfill_all.cursor_channel_id;
    uint64_t cursor_after = p->data.backfill_all.cursor_after_id;
    uint32_t limit = p->data.backfill_all.max_messages;
    if (limit == 0 || limit > PROTO_BACKFILL_MAX_MESSAGES) {
        limit = PROTO_BACKFILL_MAX_MESSAGES;
    }

    uint32_t total_channels = 0;
    uint32_t channels_done = 0;
    uint64_t next_ch = 0;
    uint64_t next_after = 0;
    bool has_more = false;
    size_t budget = hub_sync_budget(conn);
    size_t used = 0;
    uint32_t sent_total = 0;

    for (uint32_t i = 0; i < hub->channel_count; i++) {
        if (!hub_is_member(hub, conn->user_index, (int32_t)i)) {
            continue;
        }
        total_channels++;
        uint64_t ch_id = hub->channels[i].id;
        if (cursor_ch != 0 && ch_id < cursor_ch) {
            channels_done++;
            continue;
        }
        if (has_more) {
            continue;
        }
        uint64_t after_id = (ch_id == cursor_ch) ? cursor_after : 0u;
        uint32_t rem = (limit > sent_total) ? (limit - sent_total) : 0u;
        if (rem == 0 || used >= budget) {
            has_more = true;
            next_ch = ch_id;
            next_after = after_id;
            continue;
        }
        SyncPage page = {
            .hub = hub,
            .conn = conn,
            .budget_bytes = budget - used,
            .max_messages = rem,
            .last_id = after_id,
        };
        ErrCode err = seglog_visit_after(hub->seglog, ch_id, after_id, rem + 1u,
                                         hub_sync_seg_visit, &page);
        if (err != ERR_OK) {
            return err;
        }
        used += page.used_bytes;
        sent_total += page.sent;
        if (page.has_more) {
            has_more = true;
            next_ch = ch_id;
            next_after = page.last_id;
        } else {
            channels_done++;
        }
    }

    Packet done = {0};
    done.type = PACKET_BACKFILL_DONE;
    done.data.backfill_done.next_channel_id = has_more ? next_ch : 0u;
    done.data.backfill_done.next_after_id = has_more ? next_after : 0u;
    done.data.backfill_done.has_more = has_more;
    done.data.backfill_done.channels_done = channels_done;
    done.data.backfill_done.total_channels = total_channels;
    hub_send(conn, &done);
    return ERR_OK;
}

ErrCode hub_handle_sync(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.sync.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    hub_bit_set(conn->synced_bits, (uint32_t)ch, false);
    SyncPage page = {.hub = hub, .conn = conn, .budget_bytes = hub_sync_budget(conn),
                     .last_id = p->data.sync.after_id};
    ErrCode err = seglog_visit_after(hub->seglog, channel_id, p->data.sync.after_id,
                                     HUB_SYNC_PAGE_MESSAGES + 1u, hub_sync_seg_visit, &page);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t reaction_seq = p->data.sync.after_reaction_seq;
    if (!page.has_more) {
        size_t left = (page.budget_bytes > page.used_bytes) ? page.budget_bytes - page.used_bytes : 0u;
        err = hub_sync_reactions(hub, conn, channel_id, reaction_seq, left, &reaction_seq, &page.has_more);
        if (err != ERR_OK) {
            return err;
        }
    }
    Packet done = {0};
    done.type = PACKET_SYNC_DONE;
    done.data.sync_done.channel_id = channel_id;
    done.data.sync_done.up_to_id = page.last_id;
    done.data.sync_done.up_to_reaction_seq = reaction_seq;
    done.data.sync_done.has_more = page.has_more;
    hub_send(conn, &done);
    if (!page.has_more) {
        hub_bit_set(conn->synced_bits, (uint32_t)ch, true);
    }
    return ERR_OK;
}
