#include "hub/hub.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "hub/hub_load.h"
#include "features/docs/docs_api.h"
#include "features/media/media_api.h"
#include "features/auth/auth_api.h"
#include "features/account/account_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/admin_api.h"
#include "features/apps/apps_api.h"
#include "platform/plat_net.h"
#include "features/account/db_users.h"
#include "features/auth/db_sessions.h"
#include "features/channels/db_channels.h"
#include "features/messaging/db_messages.h"
#include "storage/db_blobs.h"

typedef struct {
    Hub *hub;
    uint64_t last_id;
    ErrCode err;
} LegacyMigrateCtx;

static void hub_load_user_row(const SdbUser *row, void *userdata) {
    Hub *hub = userdata;
    int32_t index = -1;
    if (row->remote_global_id != 0) {
        if (hub_append_remote_user(hub, row->id, row->name, row->remote_global_id, &index) != ERR_OK) {
            LOG_WARN("skipping invalid stored remote user (id %llu)", (unsigned long long)row->id);
            return;
        }
        if (row->has_e2ee_key && e2ee_bundle_verify(&row->e2ee_key)) {
            hub->users[index].has_e2ee_key = true;
            hub->users[index].e2ee_key = row->e2ee_key;
        }
        return;
    }
    if (hub_append_user(hub, row->id, row->name, row->token_hash, &index) != ERR_OK) {
        LOG_WARN("skipping invalid stored user (id %llu)", (unsigned long long)row->id);
        return;
    }
    hub_user_load_profile(&hub->users[index], row);
    ProtoGuestKind kind = PROTO_GUEST_SINGLE;
    if (row->guest_kind == (uint8_t)PROTO_GUEST_NONE) {
        kind = PROTO_GUEST_NONE;
    } else if (row->guest_kind == (uint8_t)PROTO_GUEST_MULTI) {
        kind = PROTO_GUEST_MULTI;
    }
    hub->users[index].guest_kind = kind;
    if (row->has_e2ee_key) {
        hub->users[index].has_e2ee_key = true;
        hub->users[index].e2ee_key = row->e2ee_key;
    }
}

static void hub_load_channel_extras(HubChannel *channel, const SdbChannel *row) {
    channel->visibility = (row->visibility == 0u) ? PROTO_VISIBILITY_PUBLIC : PROTO_VISIBILITY_PRIVATE;
    channel->is_archived = row->is_archived;
    if (proto_topic_is_valid(row->topic)) {
        memcpy(channel->topic, row->topic.ptr, row->topic.len);
        channel->topic_len = row->topic.len;
    }
    if (proto_description_is_valid(row->description)) {
        memcpy(channel->description, row->description.ptr, row->description.len);
        channel->description_len = row->description.len;
    }
}

static ErrCode hub_load_channel_kind(Hub *hub, const SdbChannel *row, int32_t *out_index) {
    bool is_dm = row->kind == 1u || row->dm_user_ids[0] != 0 || row->dm_user_ids[1] != 0;
    if (row->is_deleted) {
        ErrCode err = hub_append_group_dm_channel(hub, row->id, out_index);
        if (err == ERR_OK) {
            hub->channels[*out_index].is_deleted = true;
        }
        return err;
    }
    if (is_dm) {
        return hub_append_dm_channel(hub, row->id, row->dm_user_ids[0], row->dm_user_ids[1], out_index);
    }
    if (row->kind == 2u) {
        return hub_append_group_dm_channel(hub, row->id, out_index);
    }
    ErrCode err = hub_append_channel(hub, row->id, row->name, out_index);
    if (err == ERR_OK) {
        hub->channels[*out_index].creator_id = row->creator_id;
        hub_load_channel_extras(&hub->channels[*out_index], row);
    }
    return err;
}

static void hub_load_channel_row(const SdbChannel *row, void *userdata) {
    Hub *hub = userdata;
    int32_t index = -1;
    ErrCode err = hub_load_channel_kind(hub, row, &index);
    if (err != ERR_OK) {
        LOG_WARN("skipping invalid stored channel (id %llu)", (unsigned long long)row->id);
        return;
    }
    hub->channels[index].member_epoch = row->member_epoch;
    hub->channels[index].created_at_ms = row->created_at_ms;
}

static void hub_load_member_row(uint64_t channel_id, uint64_t user_id, void *userdata) {
    Hub *hub = userdata;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    int32_t user = hub_find_user_by_id(hub, user_id);
    if (ch < 0 || hub->channels[ch].is_deleted) {
        return;
    }
    bool is_allowed = !hub->channels[ch].is_dm || hub->channels[ch].dm_user_ids[0] == user_id ||
                      hub->channels[ch].dm_user_ids[1] == user_id;
    if (is_allowed && user >= 0) {
        hub_set_membership(hub, ch, user, true);
    }
}

static ErrCode hub_ensure_default_channel(Hub *hub) {
    StrSlice name = str_from_cstr(HUB_DEFAULT_CHANNEL);
    if (hub_find_channel_by_name(hub, name) >= 0) {
        return ERR_OK;
    }
    uint64_t id = 0;
    int32_t index = -1;
    ErrCode err = sdb_insert_channel(hub->db, name, 0, (uint8_t)PROTO_VISIBILITY_PUBLIC, hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_channel(hub, id, name, &index);
    }
    if (err == ERR_OK) {
        hub->channels[index].visibility = PROTO_VISIBILITY_PUBLIC;
        hub->channels[index].created_at_ms = hub_wall_clock_ms();
    }
    return err;
}

static void hub_assign_global_ids(Hub *hub) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (!hub->users[i].is_remote) {
            hub->users[i].global_id = hub_global_user_id(hub->identity.public_key, hub->users[i].id);
        }
    }
}

ErrCode hub_load_state(Hub *hub) {
    ErrCode err = sdb_load_users(hub->db, hub_load_user_row, hub);
    if (err == ERR_OK) {
        err = sdb_load_channels(hub->db, hub_load_channel_row, hub);
    }
    if (err == ERR_OK) {
        err = sdb_load_members(hub->db, hub_load_member_row, hub);
    }
    if (err == ERR_OK) {
        err = hub_ensure_default_channel(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_emotes(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_user_groups(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_keys(hub);
    }
    if (err == ERR_OK) {
        hub_assign_global_ids(hub);
        err = hub_load_docs(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_apps(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_admin_state(hub);
    }
    if (err == ERR_OK) {
        err = hub_sso_init(hub);
    }
    if (err == ERR_OK) {
        err = sdb_prune_sessions(hub->db, 0, hub_wall_clock_ms(), 0);
    }
    if (err == ERR_OK) {
        LOG_INFO("hub state: %u users, %u channels, %u emotes", (unsigned)hub->user_count,
                 (unsigned)hub->channel_count, (unsigned)hub->emoji.emote_count);
    }
    return err;
}

static void hub_add_user_stored_bytes(Hub *hub, uint64_t user_id, uint64_t bytes) {
    int32_t idx = hub_find_user_by_id(hub, user_id);
    if (idx < 0) {
        return;
    }
    HubUser *user = &hub->users[idx];
    if (bytes > UINT64_MAX - user->stored_bytes) {
        user->stored_bytes = UINT64_MAX;
    } else {
        user->stored_bytes += bytes;
    }
}

static void hub_on_seg_boot_record(uint64_t author_id, uint64_t record_bytes, void *userdata) {
    hub_add_user_stored_bytes(userdata, author_id, record_bytes);
}

static void hub_on_blob_boot_bytes(uint64_t user_id, uint64_t total_bytes, void *userdata) {
    hub_add_user_stored_bytes(userdata, user_id, total_bytes);
}

static bool hub_migrate_legacy_row(const SdbMessage *row, void *userdata) {
    LegacyMigrateCtx *ctx = userdata;
    ctx->last_id = row->id;
    bool is_valid = row->has_attachment ? proto_caption_is_valid(row->body)
                                        : proto_text_is_valid(row->body);
    if (!is_valid || row->author_id == 0) {
        return true;
    }
    Packet p = {0};
    p.type = PACKET_MESSAGE;
    p.data.message.message_id = row->id;
    p.data.message.channel_id = row->channel_id;
    p.data.message.author_id = row->author_id;
    p.data.message.sent_at_ms = row->sent_at_ms;
    p.data.message.text = row->body;
    p.data.message.has_attachment = row->has_attachment;
    if (row->has_attachment) {
        p.data.message.attachment = row->attachment;
    }
    size_t encoded_len = 0;
    ctx->err = proto_packet_encode(&p, ctx->hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (ctx->err == ERR_OK) {
        ctx->err = seglog_append(ctx->hub->seglog, row->channel_id, row->id, row->author_id,
                                 row->sent_at_ms, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_NONE,
                                 bytes_make(ctx->hub->fanout_buf, encoded_len));
    }
    if (ctx->err == ERR_OK) {
        hub_add_user_stored_bytes(ctx->hub, row->author_id, seglog_record_size(encoded_len));
    }
    return ctx->err == ERR_OK;
}

static ErrCode hub_migrate_legacy_messages(Hub *hub) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        uint64_t ch_id = hub->channels[i].id;
        LegacyMigrateCtx ctx = {.hub = hub, .last_id = 0u, .err = ERR_OK};
        for (;;) {
            uint64_t prev = ctx.last_id;
            ErrCode err = sdb_visit_messages_after(hub->db, ch_id, prev, 1024u,
                                                   hub_migrate_legacy_row, &ctx);
            if (err != ERR_OK) {
                return err;
            }
            if (ctx.err != ERR_OK) {
                return ctx.err;
            }
            if (ctx.last_id == prev) {
                break;
            }
        }
    }
    return ERR_OK;
}

ErrCode hub_open_segments(Hub *hub) {
    char derived_dir[1024];
    const char *seg_dir = hub->config.seg_dir;
    if (seg_dir == NULL || seg_dir[0] == '\0') {
        int n = (hub->config.db_path[0] != ':')
                    ? snprintf(derived_dir, sizeof(derived_dir), "%s-segments", hub->config.db_path)
                    : snprintf(derived_dir, sizeof(derived_dir), "%s/segments", hub->config.blob_dir);
        if (n <= 0 || (size_t)n >= sizeof(derived_dir)) {
            return ERR_BUFFER_TOO_SMALL;
        }
        seg_dir = derived_dir;
    }
    snprintf(hub->seg_dir, sizeof(hub->seg_dir), "%s", seg_dir);
    SegLogConfig scfg = {
        .dir = seg_dir,
        .max_segment_bytes = hub->config.max_segment_bytes,
        .sync_on_append = false,
    };
    ErrCode err = seglog_open(&scfg, hub_on_seg_boot_record, hub, &hub->seglog);
    if (err == ERR_OK) {
        err = sdb_load_user_blob_bytes(hub->db, hub_on_blob_boot_bytes, hub);
    }
    uint64_t legacy_max_id = 0;
    if (err == ERR_OK) {
        err = sdb_max_message_id(hub->db, &legacy_max_id);
    }
    if (err == ERR_OK && seglog_total_records(hub->seglog) == 0u && legacy_max_id > 0u) {
        err = hub_migrate_legacy_messages(hub);
    }
    if (err == ERR_OK) {
        hub->boot_segment_records = seglog_total_records(hub->seglog);
        uint64_t seg_max = seglog_max_message_id(hub->seglog);
        hub->next_message_id = (seg_max > legacy_max_id) ? seg_max : legacy_max_id;
        LOG_INFO("segment log: %llu records (%llu bytes, max_id %llu, recovered %u tails)",
                 (unsigned long long)seglog_total_records(hub->seglog),
                 (unsigned long long)seglog_total_bytes(hub->seglog),
                 (unsigned long long)hub->next_message_id,
                 (unsigned)seglog_recovered_truncations(hub->seglog));
    }
    return err;
}
