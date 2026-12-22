#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/media/media_api.h"
#include "enterprise/moderation_api.h"
#include "platform/plat_fs.h"

static void hub_send_blob_error(HubConn *conn, const uint8_t sha256[ATTACH_SHA256_BYTES],
                                ProtoError code) {
    Packet p = {0};
    p.type = PACKET_BLOB_ERROR;
    memcpy(p.data.blob_error.sha256, sha256, ATTACH_SHA256_BYTES);
    p.data.blob_error.code = code;
    hub_send(conn, &p);
}

static uint64_t hub_conn_user_id(const Hub *hub, const HubConn *conn) {
    return hub->users[conn->user_index].id;
}

static bool hub_blob_take_token(Hub *hub, HubConn *conn, const uint8_t *sha256) {
    HubUser *user = &hub->users[conn->user_index];
    if (rate_bucket_take(&user->bucket, &hub->config.live.user_rate, link_now_ms())) {
        return true;
    }
    hub_send_blob_error(conn, sha256, PROTO_ERR_RATE_LIMITED);
    return false;
}

static void hub_release_upload_quota(Hub *hub, HubConn *conn) {
    if (conn->upload_reserved_bytes == 0u) {
        return;
    }
    if (hub != NULL && conn->user_index >= 0 && (uint32_t)conn->user_index < hub->user_count) {
        HubUser *user = &hub->users[conn->user_index];
        if (user->pending_upload_bytes >= conn->upload_reserved_bytes) {
            user->pending_upload_bytes -= conn->upload_reserved_bytes;
        } else {
            user->pending_upload_bytes = 0u;
        }
    }
    conn->upload_reserved_bytes = 0u;
}

void hub_conn_release_transfers(Hub *hub, HubConn *conn) {
    if (conn->upload != NULL && blob_writer_written(conn->upload) > 0 &&
        blob_writer_written(conn->upload) < blob_writer_size(conn->upload)) {
        blob_writer_suspend(&conn->upload);
    } else {
        blob_writer_abort(&conn->upload);
    }
    hub_release_upload_quota(hub, conn);
    if (conn->download_fd >= 0) {
        plat_close(conn->download_fd);
        conn->download_fd = -1;
    }
}

bool hub_conn_has_download_work(const HubConn *conn) {
    return conn->is_data && !conn->should_close && conn->download_fd >= 0;
}

static ErrCode hub_handle_blob_put(Hub *hub, HubConn *conn, const Packet *p) {
    const uint8_t *sha = p->data.blob_put.sha256;
    uint64_t size = p->data.blob_put.size;
    if (conn->upload != NULL) {
        hub_send_blob_error(conn, sha, PROTO_ERR_BUSY);
        return ERR_OK;
    }
    if (!hub_blob_take_token(hub, conn, sha)) {
        return ERR_OK;
    }
    bool is_owned = false;
    uint64_t owned_size = 0;
    uint64_t stored_size = 0;
    ErrCode err = sdb_blob_owned(hub->db, sha, hub_conn_user_id(hub, conn), &is_owned, &owned_size);
    if (err != ERR_OK) {
        return err;
    }
    Packet ready = {0};
    ready.type = PACKET_BLOB_PUT_READY;
    memcpy(ready.data.blob_put_ready.sha256, sha, ATTACH_SHA256_BYTES);
    ready.data.blob_put_ready.quota_used_bytes = hub->users[conn->user_index].stored_bytes;
    ready.data.blob_put_ready.quota_limit_bytes = hub->config.user_byte_quota;
    if (is_owned && owned_size == size && blob_store_stat(hub->blobs, sha, &stored_size) == ERR_OK &&
        stored_size == size) {
        ready.data.blob_put_ready.need_data = false;
        ready.data.blob_put_ready.resume_offset = 0;
        hub_send(conn, &ready);
        return ERR_OK;
    }
    if (!hub_quota_allows(hub, conn->user_index, size)) {
        hub_send_blob_error(conn, sha, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    uint64_t resume_offset = 0;
    err = blob_writer_begin_resumable(hub->blobs, hub_conn_user_id(hub, conn), sha, size,
                                      &resume_offset, &conn->upload);
    if (err != ERR_OK) {
        LOG_ERROR("could not start a blob upload: %s", err_str(err));
        hub_send_blob_error(conn, sha, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    hub->users[conn->user_index].pending_upload_bytes += size;
    conn->upload_reserved_bytes = size;
    ready.data.blob_put_ready.need_data = true;
    ready.data.blob_put_ready.resume_offset = resume_offset;
    hub_send(conn, &ready);
    return ERR_OK;
}

static ErrCode hub_finish_upload(Hub *hub, HubConn *conn, const uint8_t sha[ATTACH_SHA256_BYTES]) {
    uint64_t size = blob_writer_size(conn->upload);
    ErrCode err = blob_writer_finish(&conn->upload);
    hub_release_upload_quota(hub, conn);
    if (err == ERR_INTEGRITY) {
        LOG_WARN("rejected an upload whose content did not match its digest");
        hub_send_blob_error(conn, sha, PROTO_ERR_BLOB_INVALID);
        return ERR_OK;
    }
    if (err == ERR_OK) {
        err = sdb_record_blob(hub->db, sha, size, hub_conn_user_id(hub, conn), hub_wall_clock_ms());
    }
    if (err != ERR_OK) {
        hub_send_blob_error(conn, sha, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    hub->users[conn->user_index].stored_bytes += size;
    Packet done = {0};
    done.type = PACKET_BLOB_PUT_DONE;
    memcpy(done.data.blob_put_done.sha256, sha, ATTACH_SHA256_BYTES);
    hub_send(conn, &done);
    return ERR_OK;
}

static ErrCode hub_handle_blob_chunk(Hub *hub, HubConn *conn, const Packet *p) {
    const uint8_t *sha = p->data.blob_chunk.sha256;
    if (conn->upload == NULL) {
        return ERR_OK;
    }
    ErrCode err = blob_writer_append(conn->upload, p->data.blob_chunk.offset, p->data.blob_chunk.data);
    if (err != ERR_OK) {
        blob_writer_abort(&conn->upload);
        hub_release_upload_quota(hub, conn);
        hub_send_blob_error(conn, sha, (err == ERR_INTEGRITY) ? PROTO_ERR_BLOB_INVALID
                                                              : PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    if (blob_writer_written(conn->upload) == blob_writer_size(conn->upload)) {
        return hub_finish_upload(hub, conn, sha);
    }
    return ERR_OK;
}

static ErrCode hub_handle_blob_get(Hub *hub, HubConn *conn, const Packet *p) {
    const uint8_t *sha = p->data.blob_get.sha256;
    if (conn->download_fd >= 0) {
        hub_send_blob_error(conn, sha, PROTO_ERR_BUSY);
        return ERR_OK;
    }
    bool is_visible = false;
    ErrCode err = sdb_blob_visible(hub->db, sha, hub_conn_user_id(hub, conn), &is_visible);
    if (err != ERR_OK) {
        return err;
    }
    int fd = -1;
    uint64_t size = 0;
    if (!is_visible || blob_store_open_read(hub->blobs, sha, &fd, &size) != ERR_OK) {
        hub_send_blob_error(conn, sha, PROTO_ERR_NO_SUCH_BLOB);
        return ERR_OK;
    }
    conn->download_fd = fd;
    memcpy(conn->download_sha, sha, ATTACH_SHA256_BYTES);
    conn->download_size = size;
    conn->download_offset = 0;
    hub_pump_download(hub, conn);
    return ERR_OK;
}

static void hub_end_download(HubConn *conn) {
    plat_close(conn->download_fd);
    conn->download_fd = -1;
}

void hub_pump_download(Hub *hub, HubConn *conn) {
    (void)hub;
    static uint8_t chunk[PROTO_BLOB_CHUNK_BYTES];
    while (hub_conn_has_download_work(conn) &&
           link_tx_free(conn->link) >= LINK_MAX_WIRE_PACKET_BYTES) {
        uint64_t left = conn->download_size - conn->download_offset;
        size_t want = (left < sizeof(chunk)) ? (size_t)left : sizeof(chunk);
        size_t got = 0;
        ErrCode err = blob_store_read_at(conn->download_fd, conn->download_offset, chunk, want, &got);
        if (err != ERR_OK || got == 0) {
            hub_end_download(conn);
            hub_send_blob_error(conn, conn->download_sha, PROTO_ERR_NO_SUCH_BLOB);
            return;
        }
        Packet p = {0};
        p.type = PACKET_BLOB_DATA;
        memcpy(p.data.blob_data.sha256, conn->download_sha, ATTACH_SHA256_BYTES);
        p.data.blob_data.total = conn->download_size;
        p.data.blob_data.offset = conn->download_offset;
        p.data.blob_data.data = bytes_make(chunk, got);
        hub_send(conn, &p);
        conn->download_offset += got;
        if (conn->download_offset >= conn->download_size) {
            hub_end_download(conn);
        }
    }
}

ErrCode hub_handle_blob_packet(Hub *hub, HubConn *conn, const Packet *packet) {
    switch (packet->type) {
    case PACKET_BLOB_PUT:   return hub_handle_blob_put(hub, conn, packet);
    case PACKET_BLOB_CHUNK: return hub_handle_blob_chunk(hub, conn, packet);
    case PACKET_BLOB_GET:   return hub_handle_blob_get(hub, conn, packet);
    default:
        return ERR_MALFORMED_PACKET;
    }
}

ErrCode hub_handle_send_attachment(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_attachment.channel_id;
    const Attachment *att = &p->data.send_attachment.attachment;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || hub_refuse_if_cannot_post(hub, conn, ch, false) ||
        !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    bool is_owned = false;
    uint64_t size = 0;
    ErrCode err = sdb_blob_owned(hub->db, att->sha256, hub_conn_user_id(hub, conn), &is_owned, &size);
    if (err != ERR_OK) {
        return err;
    }
    if (!is_owned || size != att->size) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, channel_id);
        return ERR_OK;
    }
    Packet msg = {0};
    msg.type = PACKET_MESSAGE;
    msg.data.message.channel_id = channel_id;
    msg.data.message.author_id = hub_conn_user_id(hub, conn);
    msg.data.message.sent_at_ms = hub_wall_clock_ms();
    msg.data.message.text = p->data.send_attachment.text;
    msg.data.message.has_attachment = true;
    msg.data.message.attachment = *att;
    uint64_t prev_id = hub->next_message_id;
    err = hub_persist_and_fan_out_message(hub, conn, ch, &msg, link_last_rx_flags(conn->link), 0u);
    if (err != ERR_OK) {
        return err;
    }
    if (hub->next_message_id != prev_id) {
        err = sdb_record_channel_blob(hub->db, channel_id, att->sha256);
    }
    return err;
}
