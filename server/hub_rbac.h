#ifndef CLACK_SERVER_HUB_RBAC_H
#define CLACK_SERVER_HUB_RBAC_H

// Shared by hub_rbac.c (authorization, users, roles) and hub_admin_ops.c
// (channels, emotes, retention, audit, reports, storage, barriers, export).
// Not part of the hub API.

#include "hub_internal.h"
#include "rbac.h"

// The identity of the admin request being served. actor_role was read from
// server_db for this request, never taken from the client.
typedef struct {
    Hub *hub;
    HubConn *conn;
    const Packet *packet;
    int32_t actor_index;
    uint64_t actor_id;
    ProtoRole actor_role;
} AdminRequest;

// ADMIN_RESULT for the request's op: error HUB_ADMIN_OK (done) or a ProtoError.
#define HUB_ADMIN_OK 0u
void hub_admin_reply(const AdminRequest *req, uint8_t error, uint64_t target_id, uint64_t value, StrSlice text);
void hub_admin_done(const AdminRequest *req);  // Success, no payload.
void hub_admin_list_done(const AdminRequest *req, uint32_t count, bool has_more, uint64_t next_cursor);
void hub_admin_audit(const AdminRequest *req, AuditAction action, AuditTarget kind, uint64_t target_id,
                     StrSlice detail);
void hub_broadcast_workspace_info(Hub *hub);

// hub_admin_ops.c: every op that is not about users or roles. Returns
// ERR_OK after replying; another value drops the connection (storage error).
ErrCode hub_admin_run_op(const AdminRequest *req);

#endif
