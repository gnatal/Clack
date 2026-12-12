// The data link: a second encrypted connection to the hub that carries only
// blob uploads and downloads (Part 3), so large transfers never delay chat
// traffic on the main link. Runs on the transport's thread.
//
// One upload and one download are active at a time (the hub enforces the
// same). Others wait in fixed-size tables, so memory is bounded by
// NET_MAX_UPLOADS + NET_MAX_DOWNLOADS blobs of at most ATTACH_MAX_BYTES.
//
// Downloaded bytes are NOT trusted here: the media worker checks them
// against the digest before anything is cached or decoded.

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "net/transport_internal.h"

#define DATA_RECONNECT_MS      2000
#define DATA_IDLE_CLOSE_MS     15000
#define DATA_PROGRESS_EVERY_MS 100
#define DATA_MAX_ATTEMPTS      3u

// ===========================================================================
// Events
// ===========================================================================

static void transfer_emit_result(Transport *t, NetEventType type, const uint8_t *sha256,
                                 ErrCode reason) {
    NetEvent evt = {0};
    evt.type = type;
    memcpy(evt.data.transfer.sha256, sha256, ATTACH_SHA256_BYTES);
    evt.data.transfer.reason = reason;
    net_emit(t, &evt);
}

static void transfer_emit_progress(Transport *t, bool is_upload, const uint8_t *sha256,
                                   uint64_t done, uint64_t total, int64_t *last_ms) {
    int64_t now = link_now_ms();
    if (done < total && now - *last_ms < DATA_PROGRESS_EVERY_MS) {
        return;
    }
    *last_ms = now;
    NetEvent evt = {0};
    evt.type = NET_EVT_TRANSFER_PROGRESS;
    evt.data.progress.is_upload = is_upload;
    memcpy(evt.data.progress.sha256, sha256, ATTACH_SHA256_BYTES);
    evt.data.progress.done = done;
    evt.data.progress.total = total;
    net_emit(t, &evt);
}

// ===========================================================================
// Job tables
// ===========================================================================

static void upload_release(UploadJob *job) {
    bigbuf_free(job->bytes);
    free(job->e2ee_envelope);
    memset(job, 0, sizeof(*job));
}

static void download_release(DownloadJob *job) {
    bigbuf_free(job->buffer);
    memset(job, 0, sizeof(*job));
}

static void upload_fail(Transport *t, UploadJob *job, ErrCode reason) {
    LOG_WARN("upload failed: %s", err_str(reason));
    uint8_t sha[ATTACH_SHA256_BYTES];
    memcpy(sha, job->attachment.sha256, sizeof(sha));
    upload_release(job);
    transfer_emit_result(t, NET_EVT_UPLOAD_FAILED, sha, reason);
}

static void download_fail(Transport *t, DownloadJob *job, ErrCode reason) {
    uint8_t sha[ATTACH_SHA256_BYTES];
    memcpy(sha, job->sha256, sizeof(sha));
    download_release(job);
    transfer_emit_result(t, NET_EVT_BLOB_FAILED, sha, reason);
}

// The upload currently talking to the hub (anything past QUEUED and before
// POSTING), or NULL.
static UploadJob *upload_active(Transport *t) {
    for (size_t i = 0; i < NET_MAX_UPLOADS; i++) {
        UploadJob *job = &t->data.uploads[i];
        if (job->is_used && job->stage != UPLOAD_QUEUED && job->stage != UPLOAD_POSTING) {
            return job;
        }
    }
    return NULL;
}

static DownloadJob *download_active(Transport *t) {
    for (size_t i = 0; i < NET_MAX_DOWNLOADS; i++) {
        if (t->data.downloads[i].is_used && t->data.downloads[i].is_active) {
            return &t->data.downloads[i];
        }
    }
    return NULL;
}

static bool transfer_has_work(const Transport *t) {
    for (size_t i = 0; i < NET_MAX_UPLOADS; i++) {
        if (t->data.uploads[i].is_used && t->data.uploads[i].stage != UPLOAD_POSTING) {
            return true;
        }
    }
    for (size_t i = 0; i < NET_MAX_DOWNLOADS; i++) {
        if (t->data.downloads[i].is_used) {
            return true;
        }
    }
    return false;
}

void transfer_queue_upload(Transport *t, NetCommand *cmd) {
    UploadJob *slot = NULL;
    for (size_t i = 0; i < NET_MAX_UPLOADS && slot == NULL; i++) {
        if (!t->data.uploads[i].is_used) {
            slot = &t->data.uploads[i];
        }
    }
    if (slot == NULL) {
        transfer_emit_result(t, NET_EVT_UPLOAD_FAILED, cmd->data.upload.attachment.sha256, ERR_BUSY);
        return;  // The caller releases the command (and its bytes).
    }
    memset(slot, 0, sizeof(*slot));
    slot->is_used = true;
    slot->stage = UPLOAD_QUEUED;
    slot->seq = t->data.next_seq++;
    slot->channel_id = cmd->data.upload.channel_id;
    memcpy(slot->emote_name, cmd->data.upload.emote_name, sizeof(slot->emote_name));
    slot->emote_name[PROTO_MAX_NAME_BYTES] = '\0';
    slot->is_avatar = cmd->data.upload.is_avatar;
    slot->is_e2ee = cmd->data.upload.is_e2ee;
    slot->parent_id = cmd->data.upload.parent_id;
    slot->broadcast_to_channel = cmd->data.upload.broadcast_to_channel;
    slot->e2ee_envelope = cmd->data.upload.e2ee_envelope;
    slot->e2ee_envelope_len = cmd->data.upload.e2ee_envelope_len;
    cmd->data.upload.e2ee_envelope = NULL;
    cmd->data.upload.e2ee_envelope_len = 0;
    slot->attachment = cmd->data.upload.attachment;
    slot->bytes = cmd->data.upload.bytes;
    cmd->data.upload.bytes = NULL;  // Ownership moved into the job.
}

void transfer_queue_fetch(Transport *t, const NetCommand *cmd) {
    const uint8_t *sha = cmd->data.fetch_blob.sha256;
    uint64_t size = cmd->data.fetch_blob.size;
    if (size == 0 || size > ATTACH_MAX_BYTES) {
        transfer_emit_result(t, NET_EVT_BLOB_FAILED, sha, ERR_TOO_LARGE);
        return;
    }
    DownloadJob *slot = NULL;
    for (size_t i = 0; i < NET_MAX_DOWNLOADS; i++) {
        DownloadJob *job = &t->data.downloads[i];
        if (job->is_used && attachment_sha_equal(job->sha256, sha)) {
            return;  // Already queued: one download per blob.
        }
        if (!job->is_used && slot == NULL) {
            slot = job;
        }
    }
    if (slot == NULL) {
        transfer_emit_result(t, NET_EVT_BLOB_FAILED, sha, ERR_BUSY);
        return;
    }
    memset(slot, 0, sizeof(*slot));
    slot->is_used = true;
    slot->seq = t->data.next_seq++;
    memcpy(slot->sha256, sha, ATTACH_SHA256_BYTES);
    slot->size = size;
}

// ===========================================================================
// Link lifecycle
// ===========================================================================

// After a dropped link, active jobs start over (a few times at most).
static void transfer_requeue_active(Transport *t) {
    UploadJob *up = upload_active(t);
    if (up != NULL) {
        up->attempts++;
        up->stage = UPLOAD_QUEUED;
        up->sent = 0;
        if (up->attempts >= DATA_MAX_ATTEMPTS) {
            upload_fail(t, up, ERR_NET);
        }
    }
    DownloadJob *down = download_active(t);
    if (down != NULL) {
        down->attempts++;
        down->is_active = false;
        bigbuf_free(down->buffer);
        down->buffer = NULL;
        down->received = 0;
        if (down->attempts >= DATA_MAX_ATTEMPTS) {
            download_fail(t, down, ERR_NET);
        }
    }
}

static void data_close(Transport *t, ErrCode reason) {
    DataLink *d = &t->data;
    plat_socket_close(d->connect_fd);
    d->connect_fd = -1;
    if (d->link != NULL) {
        link_destroy(&d->link);
        if (reason != ERR_OK) {
            LOG_INFO("data link closed: %s", err_str(reason));
        }
    }
    d->is_authenticated = false;
    d->next_connect_ms = link_now_ms() + DATA_RECONNECT_MS;
    transfer_requeue_active(t);
}

static void data_finish_connect(Transport *t) {
    DataLink *d = &t->data;
    int so_error = 0;
    if (!plat_getsockopt_int(d->connect_fd, SOL_SOCKET, SO_ERROR, &so_error) || so_error != 0) {
        data_close(t, ERR_NET);
        return;
    }
    int fd = d->connect_fd;
    d->connect_fd = -1;  // net_link_open owns (or closes) it from here.
    ErrCode err = net_link_open(t, fd, &d->link);
    if (err != ERR_OK) {
        data_close(t, err);
        return;
    }
}

// Dial only while there is work, the chat link has signed in (so the account
// and its token exist) and no attempt is pending.
static void data_maybe_connect(Transport *t, int64_t now) {
    DataLink *d = &t->data;
    if (d->link != NULL || d->connect_fd >= 0 || now < d->next_connect_ms) {
        return;
    }
    if (!t->is_authenticated || t->creds.method != NET_AUTH_TOKEN || !transfer_has_work(t)) {
        return;
    }
    d->next_connect_ms = now + DATA_RECONNECT_MS;
    d->connect_fd = net_dial(t);
    d->idle_since_ms = now;
}

// ===========================================================================
// Inbound packets (data link)
// ===========================================================================

// The data link meets the same hub: it must present the pinned identity
// too, or the token is never sent.
static ErrCode data_on_secured(void *ctx, const LinkPeer *peer) {
    Transport *t = ctx;
    bool is_new = false;
    ErrCode err = net_check_identity(t, peer, &is_new);
    if (err == ERR_OK && is_new) {
        err = ERR_IDENTITY_CHANGED;  // The chat link always pins first.
    }
    if (err != ERR_OK) {
        return err;
    }
    return net_send_auth(t, t->data.link, PROTO_AUTH_DATA);
}

static ErrCode data_on_put_ready(Transport *t, const Packet *p) {
    UploadJob *job = upload_active(t);
    if (job == NULL || job->stage != UPLOAD_AWAIT_READY ||
        !attachment_sha_equal(job->attachment.sha256, p->data.blob_put_ready.sha256)) {
        return ERR_MALFORMED_PACKET;  // The hub answered something we did not ask.
    }
    if (p->data.blob_put_ready.resume_offset >= job->attachment.size) {
        return ERR_MALFORMED_PACKET;
    }
    NetEvent quota = {0};
    quota.type = NET_EVT_BLOB_QUOTA;
    quota.data.blob_quota.used_bytes = p->data.blob_put_ready.quota_used_bytes;
    quota.data.blob_quota.limit_bytes = p->data.blob_put_ready.quota_limit_bytes;
    net_emit(t, &quota);
    // The hub may already hold this blob for us (e.g. a retry): skip the bytes,
    // or resume from the last verified partial offset (Part 18).
    job->stage = p->data.blob_put_ready.need_data ? UPLOAD_SENDING : UPLOAD_POSTING;
    job->sent = p->data.blob_put_ready.need_data ? p->data.blob_put_ready.resume_offset : 0u;
    return ERR_OK;
}

static ErrCode data_on_put_done(Transport *t, const Packet *p) {
    UploadJob *job = upload_active(t);
    if (job == NULL || job->stage != UPLOAD_AWAIT_DONE ||
        !attachment_sha_equal(job->attachment.sha256, p->data.blob_put_done.sha256)) {
        return ERR_MALFORMED_PACKET;
    }
    job->stage = UPLOAD_POSTING;
    return ERR_OK;
}

// Copies one chunk of the active download. Chunks must arrive in order and
// the total must match what the message announced.
static ErrCode data_on_blob_data(Transport *t, const Packet *p) {
    DownloadJob *job = download_active(t);
    if (job == NULL || !attachment_sha_equal(job->sha256, p->data.blob_data.sha256) ||
        p->data.blob_data.offset != job->received) {
        return ERR_MALFORMED_PACKET;
    }
    if (p->data.blob_data.total != job->size) {
        download_fail(t, job, ERR_INTEGRITY);
        return ERR_OK;
    }
    if (job->buffer == NULL) {
        job->buffer = bigbuf_alloc((size_t)job->size);  // size <= ATTACH_MAX_BYTES (checked on queue).
        if (job->buffer == NULL) {
            download_fail(t, job, ERR_OUT_OF_MEMORY);
            return ERR_OK;
        }
    }
    // Decoder guarantees offset + len <= total, and total == job->size.
    memcpy(&job->buffer[job->received], p->data.blob_data.data.ptr, p->data.blob_data.data.len);
    job->received += p->data.blob_data.data.len;
    transfer_emit_progress(t, false, job->sha256, job->received, job->size, &job->last_progress_ms);
    if (job->received == job->size) {
        NetEvent evt = {0};
        evt.type = NET_EVT_BLOB_FETCHED;
        memcpy(evt.data.blob.sha256, job->sha256, ATTACH_SHA256_BYTES);
        evt.data.blob.bytes = job->buffer;
        evt.data.blob.size = job->size;
        job->buffer = NULL;  // Ownership moves to the event.
        download_release(job);
        net_emit(t, &evt);
    }
    return ERR_OK;
}

static ErrCode data_on_blob_error(Transport *t, const Packet *p) {
    ErrCode reason = proto_error_to_err(p->data.blob_error.code);
    UploadJob *up = upload_active(t);
    if (up != NULL && attachment_sha_equal(up->attachment.sha256, p->data.blob_error.sha256)) {
        upload_fail(t, up, reason);
        return ERR_OK;
    }
    DownloadJob *down = download_active(t);
    if (down != NULL && attachment_sha_equal(down->sha256, p->data.blob_error.sha256)) {
        download_fail(t, down, reason);
        return ERR_OK;
    }
    return ERR_MALFORMED_PACKET;
}

static ErrCode data_on_packet(void *ctx, const Packet *p) {
    Transport *t = ctx;
    DataLink *d = &t->data;
    if (!d->is_authenticated && p->type != PACKET_WELCOME && p->type != PACKET_ERROR) {
        return ERR_MALFORMED_PACKET;
    }
    switch (p->type) {
    case PACKET_WELCOME:
        if (d->is_authenticated) {
            return ERR_MALFORMED_PACKET;
        }
        d->is_authenticated = true;
        return ERR_OK;
    case PACKET_ERROR:
        // Refused (e.g. the token is no longer valid): retry later.
        return proto_error_to_err(p->data.error.code);
    case PACKET_BLOB_PUT_READY: return data_on_put_ready(t, p);
    case PACKET_BLOB_PUT_DONE:  return data_on_put_done(t, p);
    case PACKET_BLOB_DATA:      return data_on_blob_data(t, p);
    case PACKET_BLOB_ERROR:     return data_on_blob_error(t, p);
    default:
        return ERR_MALFORMED_PACKET;  // Chat traffic never comes on this link.
    }
}

// ===========================================================================
// Outbound work
// ===========================================================================

static UploadJob *upload_next_queued(Transport *t) {
    UploadJob *best = NULL;
    for (size_t i = 0; i < NET_MAX_UPLOADS; i++) {
        UploadJob *job = &t->data.uploads[i];
        if (job->is_used && job->stage == UPLOAD_QUEUED && (best == NULL || job->seq < best->seq)) {
            best = job;
        }
    }
    return best;
}

static DownloadJob *download_next_queued(Transport *t) {
    DownloadJob *best = NULL;
    for (size_t i = 0; i < NET_MAX_DOWNLOADS; i++) {
        DownloadJob *job = &t->data.downloads[i];
        if (job->is_used && !job->is_active && (best == NULL || job->seq < best->seq)) {
            best = job;
        }
    }
    return best;
}

static bool data_has_room(const Transport *t) {
    return link_tx_free(t->data.link) >= LINK_MAX_WIRE_PACKET_BYTES;
}

static void data_start_jobs(Transport *t) {
    if (upload_active(t) == NULL && data_has_room(t)) {
        UploadJob *job = upload_next_queued(t);
        if (job != NULL) {
            Packet p = {0};
            p.type = PACKET_BLOB_PUT;
            memcpy(p.data.blob_put.sha256, job->attachment.sha256, ATTACH_SHA256_BYTES);
            p.data.blob_put.size = job->attachment.size;
            p.data.blob_put.resume_offset =
                (job->sent < job->attachment.size) ? job->sent : 0u;
            if (link_send_packet(t->data.link, &p) == ERR_OK) {
                job->stage = UPLOAD_AWAIT_READY;
            }
        }
    }
    if (download_active(t) == NULL && data_has_room(t)) {
        DownloadJob *job = download_next_queued(t);
        if (job != NULL) {
            Packet p = {0};
            p.type = PACKET_BLOB_GET;
            memcpy(p.data.blob_get.sha256, job->sha256, ATTACH_SHA256_BYTES);
            if (link_send_packet(t->data.link, &p) == ERR_OK) {
                job->is_active = true;
                job->received = 0;
            }
        }
    }
}

// Streams chunks while the TX buffer has room; the rest waits for POLLOUT.
static void data_pump_upload(Transport *t) {
    UploadJob *job = upload_active(t);
    if (job == NULL || job->stage != UPLOAD_SENDING) {
        return;
    }
    uint64_t total = job->attachment.size;
    while (job->sent < total && data_has_room(t)) {
        uint64_t left = total - job->sent;
        size_t len = (left < PROTO_BLOB_CHUNK_BYTES) ? (size_t)left : PROTO_BLOB_CHUNK_BYTES;
        Packet p = {0};
        p.type = PACKET_BLOB_CHUNK;
        memcpy(p.data.blob_chunk.sha256, job->attachment.sha256, ATTACH_SHA256_BYTES);
        p.data.blob_chunk.offset = job->sent;
        p.data.blob_chunk.data = bytes_make(&job->bytes[job->sent], len);
        if (link_send_packet(t->data.link, &p) != ERR_OK) {
            break;
        }
        job->sent += len;
    }
    transfer_emit_progress(t, true, job->attachment.sha256, job->sent, total, &job->last_progress_ms);
    if (job->sent == total) {
        job->stage = UPLOAD_AWAIT_DONE;
    }
}

// A message posting the file, or the registration of a custom emote.
static Packet upload_post_packet(const UploadJob *job) {
    Packet p = {0};
    if (job->is_avatar) {
        p.type = PACKET_SET_AVATAR;
        p.data.set_avatar.has_avatar = true;
        memcpy(p.data.set_avatar.sha256, job->attachment.sha256, ATTACH_SHA256_BYTES);
        p.data.set_avatar.size = job->attachment.size;
        return p;
    }
    if (job->emote_name[0] != '\0') {
        p.type = PACKET_EMOTE_ADD;
        p.data.emote_add.name = str_from_cstr(job->emote_name);
        memcpy(p.data.emote_add.sha256, job->attachment.sha256, ATTACH_SHA256_BYTES);
        p.data.emote_add.size = job->attachment.size;
        return p;
    }
    if (job->is_e2ee) {
        p.type = PACKET_SEND_E2EE;
        p.data.send_e2ee.channel_id = job->channel_id;
        p.data.send_e2ee.client_nonce = 0u;
        p.data.send_e2ee.msg_kind = PROTO_MSG_POST;
        p.data.send_e2ee.parent_id = job->parent_id;
        p.data.send_e2ee.target_message_id = 0u;
        p.data.send_e2ee.broadcast_to_channel = job->broadcast_to_channel;
        p.data.send_e2ee.has_blob = true;
        memcpy(p.data.send_e2ee.blob_sha256, job->attachment.sha256, ATTACH_SHA256_BYTES);
        p.data.send_e2ee.blob_size = job->attachment.size;
        p.data.send_e2ee.ciphertext = bytes_make(job->e2ee_envelope, job->e2ee_envelope_len);
        return p;
    }
    p.type = PACKET_SEND_ATTACHMENT;
    p.data.send_attachment.channel_id = job->channel_id;
    p.data.send_attachment.text = str_make("", 0);
    p.data.send_attachment.attachment = job->attachment;
    return p;
}

// Verified uploads are posted on the CHAT link in strict FIFO `seq` order,
// which keeps channel membership checks and message ordering in one place on the hub.
static UploadJob *upload_next_posting(Transport *t) {
    UploadJob *best = NULL;
    for (size_t i = 0; i < NET_MAX_UPLOADS; i++) {
        UploadJob *job = &t->data.uploads[i];
        if (job->is_used && job->stage == UPLOAD_POSTING && (best == NULL || job->seq < best->seq)) {
            best = job;
        }
    }
    return best;
}

static void data_post_uploads(Transport *t) {
    if (t->link == NULL || !t->is_authenticated) {
        return;  // Posted once the chat link is back.
    }
    for (;;) {
        UploadJob *job = upload_next_posting(t);
        if (job == NULL) {
            return;
        }
        Packet p = upload_post_packet(job);
        ErrCode err = link_send_packet(t->link, &p);
        if (err == ERR_BUFFER_TOO_SMALL) {
            return;  // Chat TX buffer full: try again next iteration.
        }
        uint8_t sha[ATTACH_SHA256_BYTES];
        memcpy(sha, job->attachment.sha256, sizeof(sha));
        upload_release(job);
        transfer_emit_result(t, (err == ERR_OK) ? NET_EVT_UPLOAD_DONE : NET_EVT_UPLOAD_FAILED, sha, err);
    }
}

// ===========================================================================
// Hooks called by the transport loop
// ===========================================================================

void transfer_init(Transport *t) {
    memset(&t->data, 0, sizeof(t->data));
    t->data.connect_fd = -1;
}

void transfer_free(Transport *t) {
    DataLink *d = &t->data;
    plat_socket_close(d->connect_fd);
    d->connect_fd = -1;
    link_destroy(&d->link);
    for (size_t i = 0; i < NET_MAX_UPLOADS; i++) {
        upload_release(&d->uploads[i]);
    }
    for (size_t i = 0; i < NET_MAX_DOWNLOADS; i++) {
        download_release(&d->downloads[i]);
    }
}

size_t transfer_poll_fds(const Transport *t, PlatPollFd *out) {
    const DataLink *d = &t->data;
    if (d->connect_fd >= 0) {
        *out = plat_pollfd(d->connect_fd, POLLOUT);
        return 1;
    }
    if (d->link != NULL) {
        bool wants_out = link_has_pending_tx(d->link) || link_wants_write(d->link);
        short events = wants_out ? (POLLIN | POLLOUT) : POLLIN;
        *out = plat_pollfd(link_fd(d->link), events);
        return 1;
    }
    return 0;
}

void transfer_on_poll(Transport *t, const PlatPollFd *pfd) {
    DataLink *d = &t->data;
    short revents = pfd->revents;
    if (d->link != NULL && link_has_buffered_rx(d->link)) {
        revents |= POLLIN;  // TLS holds decrypted bytes poll() cannot see.
    }
    if (revents == 0) {
        return;
    }
    if (plat_pollfd_is(pfd, d->connect_fd)) {
        data_finish_connect(t);
        return;
    }
    if (d->link == NULL || !plat_pollfd_is(pfd, link_fd(d->link))) {
        return;
    }
    LinkHandlers handlers = {.on_secured = data_on_secured, .on_packet = data_on_packet, .ctx = t};
    ErrCode err = ERR_OK;
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        err = link_read(d->link, &handlers);
    }
    if (err != ERR_OK) {
        data_close(t, err);
    }
}

static void data_check_timers(Transport *t, int64_t now) {
    DataLink *d = &t->data;
    if (d->link == NULL) {
        return;
    }
    if (link_handshake_expired(d->link, now)) {
        data_close(t, ERR_TIMEOUT);
        return;
    }
    if (transfer_has_work(t)) {
        d->idle_since_ms = now;
    } else if (now - d->idle_since_ms >= DATA_IDLE_CLOSE_MS) {
        data_close(t, ERR_OK);  // Idle: free the hub's connection slot.
    }
}

void transfer_tick(Transport *t) {
    int64_t now = link_now_ms();
    data_maybe_connect(t, now);
    DataLink *d = &t->data;
    if (d->link != NULL && d->is_authenticated) {
        data_start_jobs(t);
        data_pump_upload(t);
    }
    data_post_uploads(t);
    if (d->link != NULL && link_has_pending_tx(d->link)) {
        ErrCode err = link_flush(d->link);
        if (err != ERR_OK) {
            data_close(t, err);
        }
    }
    data_check_timers(t, link_now_ms());
}

int64_t transfer_wait_ms(const Transport *t, int64_t now) {
    const DataLink *d = &t->data;
    if (d->link == NULL && d->connect_fd < 0 && t->is_authenticated && transfer_has_work(t)) {
        return d->next_connect_ms - now;
    }
    if (d->link != NULL && link_has_buffered_rx(d->link)) {
        return 0;
    }
    if (d->link != NULL && !link_is_secure(d->link)) {
        return link_handshake_deadline(d->link) - now;
    }
    return INT64_MAX;
}
