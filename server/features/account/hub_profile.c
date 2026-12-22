#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "hub/hub_ctx.h"
#include "features/auth/auth_api.h"
#include "features/account/account_api.h"
#include "platform/plat_fs.h"
#include "features/account/db_users.h"
#include "storage/db_blobs.h"
#include <time.h>
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub/hub_routes.h"
#include "enterprise/fed_api.h"

Packet hub_profile_packet(const HubUser *user) {
    const HubProfile *p = &user->profile;
    Packet packet = {0};
    packet.type = PACKET_PROFILE;
    packet.data.profile.user_id = user->id;
    packet.data.profile.revision = p->revision;
    packet.data.profile.display_name = str_make(p->display_name, p->display_name_len);
    packet.data.profile.status = str_make(p->status, p->status_len);
    packet.data.profile.bio = str_make(p->bio, p->bio_len);
    packet.data.profile.avatar = p->avatar;
    if (p->extras_len > 0) {
        proto_profile_extras_decode(bytes_make(p->extras_wire, p->extras_len), &packet.data.profile.extras);
    }
    return packet;
}

void hub_boot_profiles(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && !conn->should_close &&
           link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES) {
        const HubUser *user = &hub->users[conn->boot_i];
        if (user->profile.revision > 1 && hub_user_can_see(hub, conn->user_index, (int32_t)conn->boot_i)) {
            Packet p = hub_profile_packet(user);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_count) {
        conn->boot_phase = BOOT_IDENTITIES;
        conn->boot_i = 0;
    }
}

static void hub_copy_text(char *out, size_t *out_len, StrSlice text) {
    if (text.len > 0) {
        memcpy(out, text.ptr, text.len);
    }
    out[text.len] = '\0';
    *out_len = text.len;
}

static ProfileExtras hub_profile_filter_fields(const Hub *hub, const ProfileExtras *in) {
    ProfileExtras out = *in;
    out.field_count = 0;
    for (uint8_t i = 0; i < in->field_count; i++) {
        if (in->fields[i].index < hub->config.live.profile_field_count) {
            out.fields[out.field_count++] = in->fields[i];
        }
    }
    return out;
}

static ErrCode hub_profile_store(Hub *hub, const HubUser *user, const Packet *p, const ProfileExtras *extras,
                                 uint64_t revision, uint8_t *wire, size_t *wire_len) {
    *wire_len = 0;
    bool is_default = extras->status_emoji.len == 0 && extras->status_expires_at_ms == 0 &&
                      extras->pronouns.len == 0 && extras->title.len == 0 && extras->timezone.len == 0 &&
                      extras->utc_offset_min == 0 && extras->field_count == 0;
    ErrCode err = is_default ? ERR_OK
                             : proto_profile_extras_encode(extras, wire, PROTO_MAX_PROFILE_EXTRAS_BYTES, wire_len);
    if (err == ERR_OK) {
        err = sdb_begin(hub->db);
    }
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_set_profile(hub->db, user->id, p->data.set_profile.display_name, p->data.set_profile.status,
                          p->data.set_profile.bio, revision);
    if (err == ERR_OK) {
        err = sdb_set_profile_extras(hub->db, user->id, bytes_make(wire, *wire_len), revision);
    }
    if (err == ERR_OK) {
        err = sdb_commit(hub->db);
    }
    if (err != ERR_OK) {
        sdb_rollback(hub->db);
    }
    return err;
}

static ErrCode hub_profile_keep_extras(HubProfile *profile, const uint8_t *wire, size_t wire_len,
                                       int64_t expires_at_ms) {
    uint8_t *copy = NULL;
    if (wire_len > 0) {
        copy = malloc(wire_len);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, wire, wire_len);
    }
    free(profile->extras_wire);
    profile->extras_wire = copy;
    profile->extras_len = wire_len;
    profile->status_expires_at_ms = expires_at_ms;
    return ERR_OK;
}

ErrCode hub_handle_set_profile(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    return hub_profile_apply(hub, &hub->users[conn->user_index], p);
}

ErrCode hub_profile_apply(Hub *hub, HubUser *user, const Packet *p) {
    uint64_t revision = user->profile.revision + 1u;
    ProfileExtras extras = hub_profile_filter_fields(hub, &p->data.set_profile.extras);
    uint8_t wire[PROTO_MAX_PROFILE_EXTRAS_BYTES];
    size_t wire_len = 0;
    ErrCode err = hub_profile_store(hub, user, p, &extras, revision, wire, &wire_len);
    if (err == ERR_OK) {
        err = hub_profile_keep_extras(&user->profile, wire, wire_len, extras.status_expires_at_ms);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub_note_status_expiry(hub, extras.status_expires_at_ms);
    HubProfile *profile = &user->profile;
    hub_copy_text(profile->display_name, &profile->display_name_len, p->data.set_profile.display_name);
    hub_copy_text(profile->status, &profile->status_len, p->data.set_profile.status);
    hub_copy_text(profile->bio, &profile->bio_len, p->data.set_profile.bio);
    profile->revision = revision;
    Packet packet = hub_profile_packet(user);
    hub_broadcast_about(hub, hub_find_user_by_id(hub, user->id), &packet);
    return ERR_OK;
}

static void hub_forget_blob_if_unused(Hub *hub, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    bool is_referenced = true;
    if (sdb_blob_is_referenced(hub->db, sha256, &is_referenced) != ERR_OK || is_referenced) {
        return;
    }
    if (sdb_delete_blob(hub->db, sha256) == ERR_OK) {
        blob_store_remove(hub->blobs, sha256);
    }
}

static void hub_forget_old_avatar(Hub *hub, const AvatarPair *old) {
    if (old->has_avatar) {
        hub_forget_blob_if_unused(hub, old->small.sha256);
        hub_forget_blob_if_unused(hub, old->large.sha256);
    }
}

static ErrCode hub_apply_avatar(Hub *hub, int32_t index, const AvatarPair *avatar) {
    HubUser *user = &hub->users[index];
    uint64_t revision = user->profile.revision + 1u;
    ErrCode err = sdb_set_avatar(hub->db, user->id, avatar, revision);
    if (err != ERR_OK) {
        return err;
    }
    AvatarPair old = user->profile.avatar;
    user->profile.avatar = *avatar;
    user->profile.revision = revision;
    Packet packet = hub_profile_packet(user);
    hub_broadcast_about(hub, index, &packet);
    if (!avatar_pair_equal(&old, avatar)) {
        hub_forget_old_avatar(hub, &old);
    }
    return ERR_OK;
}

static ErrCode hub_read_blob(Hub *hub, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                             uint8_t **out_bytes) {
    int fd = -1;
    uint64_t stored = 0;
    ErrCode err = blob_store_open_read(hub->blobs, sha256, &fd, &stored);
    if (err != ERR_OK) {
        return ERR_NO_SUCH_BLOB;
    }
    uint8_t *bytes = (stored == size) ? bigbuf_alloc((size_t)size) : NULL;
    err = (bytes != NULL) ? ERR_OK : ((stored == size) ? ERR_OUT_OF_MEMORY : ERR_INTEGRITY);
    uint64_t offset = 0;
    while (err == ERR_OK && offset < size) {
        size_t got = 0;
        err = blob_store_read_at(fd, offset, bytes + offset, (size_t)(size - offset), &got);
        err = (err == ERR_OK && got == 0) ? ERR_INTEGRITY : err;
        offset += got;
    }
    plat_close(fd);
    if (err != ERR_OK) {
        bigbuf_free(bytes);
        return err;
    }
    *out_bytes = bytes;
    return ERR_OK;
}

static ErrCode hub_start_avatar(Hub *hub, HubConn *conn, const Packet *p) {
    HubUser *user = &hub->users[conn->user_index];
    bool is_owned = false;
    uint64_t size = 0;
    ErrCode err = sdb_blob_owned(hub->db, p->data.set_avatar.sha256, user->id, &is_owned, &size);
    if (err != ERR_OK) {
        return err;
    }
    if (!is_owned || size != p->data.set_avatar.size) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, 0);
        return ERR_OK;
    }
    if (user->is_avatar_pending) {
        hub_send_error(conn, PROTO_ERR_BUSY, 0);
        return ERR_OK;
    }
    HubJob job = {0};
    job.type = HUB_JOB_NORMALIZE_AVATAR;
    job.conn_serial = conn->serial;
    job.user_id = user->id;
    memcpy(job.source_sha, p->data.set_avatar.sha256, ATTACH_SHA256_BYTES);
    job.len = (size_t)size;
    err = hub_read_blob(hub, job.source_sha, size, &job.bytes);
    if (err == ERR_OK) {
        err = hub_worker_submit(hub->worker, &job);
    }
    if (err != ERR_OK) {
        hub_job_release(&job);
        hub_send_error(conn, proto_error_from_err(err), 0);
        return ERR_OK;
    }
    user->is_avatar_pending = true;
    return ERR_OK;
}

ErrCode hub_handle_set_avatar(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    if (p->data.set_avatar.has_avatar) {
        return hub_start_avatar(hub, conn, p);
    }
    if (!hub->users[conn->user_index].profile.avatar.has_avatar) {
        return ERR_OK;
    }
    AvatarPair none = {0};
    return hub_apply_avatar(hub, conn->user_index, &none);
}

static ErrCode hub_store_rendition(Hub *hub, uint64_t user_id, const uint8_t *bytes, size_t len, AvatarRef *out) {
    ErrCode err = blob_store_put(hub->blobs, bytes_make(bytes, len), out->sha256);
    out->size = len;
    if (err == ERR_OK) {
        err = sdb_record_blob(hub->db, out->sha256, out->size, user_id, hub_wall_clock_ms());
    }
    return err;
}

static ErrCode hub_finish_avatar(Hub *hub, int32_t index, const HubJob *job) {
    if (job->err != ERR_OK) {
        return job->err;
    }
    AvatarPair pair = {.has_avatar = true};
    uint64_t user_id = hub->users[index].id;
    ErrCode err = hub_store_rendition(hub, user_id, job->renditions.small, job->renditions.small_len, &pair.small);
    if (err == ERR_OK) {
        err = hub_store_rendition(hub, user_id, job->renditions.large, job->renditions.large_len, &pair.large);
    }
    if (err == ERR_OK) {
        err = hub_apply_avatar(hub, index, &pair);
    }
    return err;
}

void hub_profile_on_result(Hub *hub, HubJob *job) {
    int32_t index = hub_find_user_by_id(hub, job->user_id);
    if (index < 0) {
        return;
    }
    hub->users[index].is_avatar_pending = false;
    ErrCode err = hub_finish_avatar(hub, index, job);
    hub_forget_blob_if_unused(hub, job->source_sha);
    if (err == ERR_OK) {
        return;
    }
    LOG_INFO("avatar refused: %s", err_str(err));
    HubConn *conn = hub_find_conn_by_serial(hub, job->conn_serial);
    if (conn == NULL) {
        return;
    }
    ProtoError code = PROTO_ERR_LIMIT_REACHED;
    if (err == ERR_TOO_LARGE) {
        code = PROTO_ERR_TOO_LARGE;
    } else if (err == ERR_UNSUPPORTED_FORMAT || err == ERR_INVALID_ARG) {
        code = PROTO_ERR_BAD_IMAGE;
    }
    hub_send_error(conn, code, 0);
}

ErrCode hub_handle_publish_identity(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, p->data.publish_identity.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, p->data.publish_identity.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, p->data.publish_identity.signature, E2EE_SIG_BYTES);
    if (!e2ee_bundle_verify(&bundle)) {
        return ERR_MALFORMED_PACKET;
    }
    HubUser *user = &hub->users[conn->user_index];
    if (user->has_e2ee_key &&
        memcmp(&user->e2ee_key, &bundle, sizeof(bundle)) == 0) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_e2ee_key(hub->db, user->id, &bundle);
    if (err != ERR_OK) {
        return err;
    }
    user->has_e2ee_key = true;
    user->e2ee_key = bundle;
    Packet announced = hub_identity_packet(user);
    hub_broadcast_about(hub, conn->user_index, &announced);
    hub_fed_on_key_rotate(hub, conn->user_index);
    return ERR_OK;
}
