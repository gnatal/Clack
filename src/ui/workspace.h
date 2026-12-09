#ifndef CLACK_UI_WORKSPACE_H
#define CLACK_UI_WORKSPACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "ui/account_file.h"

// Part 13: the workspaces a client window keeps open (pure logic: no SDL
// window, no network). Persisted as "workspaces" in the user data directory:
//
//     clack-workspaces v1
//     alice chat.example.org:7200 1 42 0123abcd...(32 hex) Acme Corp
//     alice [::1]:7300 0 0 -
//
// i.e. user, endpoint, TLS flag, user id (0 = not signed in yet), the hub's
// identity fingerprint (32 hex, '-' = not seen yet) and the workspace name.
// No password, token, key or invite code is ever written here: secrets stay
// in the OS keychain under each account's own namespace.
//
// Partitioning: one workspace is one (hub identity, user id). Two entries
// may never name the same pair, so no two sessions can share a database,
// keychain item, media cache or search index.

#define WORKSPACE_MAX              9u
#define WORKSPACE_FILE_NAME        "workspaces"
#define WORKSPACE_FILE_MAGIC       "clack-workspaces v1"
#define WORKSPACE_FILE_MAX_BYTES   8192u
#define WORKSPACE_IDENTITY_HEX     32u
#define WORKSPACE_INVITE_PREFIX    "clack://invite/"
#define WORKSPACE_INVITE_LINK_MAX_BYTES 320u

typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
    bool use_tls;
    uint64_t user_id;                              // 0 until the first WELCOME.
    char identity_hex[WORKSPACE_IDENTITY_HEX + 1]; // "" until the hub is pinned.
    char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1]; // From WORKSPACE_INFO; may be "".
} WorkspaceEntry;

typedef struct {
    WorkspaceEntry entries[WORKSPACE_MAX];
    uint32_t count;
} WorkspaceList;

// A clack://invite/<host:port | [v6]:port>/<CODE>[?tls=1] link. The code is
// SECRET until used: callers wipe this struct when done.
typedef struct {
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
    bool use_tls;
    char code[RESET_CODE_CHARS + 1];  // Canonical (normalized) form.
} WorkspaceInvite;

// --- File -------------------------------------------------------------------
// Strict: the magic line, then 0..WORKSPACE_MAX valid entries (each checked
// like command-line input), no duplicates.
bool workspace_list_parse(StrSlice contents, WorkspaceList *out_list);
ErrCode workspace_list_format(const WorkspaceList *list, char *out, size_t cap, size_t *out_len);
// ERR_NOT_FOUND when there is no file. Never reads more than the cap.
ErrCode workspace_list_load(const char *path, WorkspaceList *out_list);
// Temporary file + rename.
ErrCode workspace_list_save(const char *path, const WorkspaceList *list);

// --- Membership ---------------------------------------------------------------
// Index of the entry for (user, host, port), or -1.
int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const char *host,
                                     uint16_t port);
// Index of the entry signed in as user_id on the hub with this identity, or -1.
int32_t workspace_list_find_identity(const WorkspaceList *list, const char *identity_hex, uint64_t user_id);
// Adds or updates `entry` (matched by endpoint and user). ERR_ALREADY_EXISTS
// when another entry already is this (identity, user id): the same account
// reached through a second address. ERR_LIMIT_REACHED when full.
ErrCode workspace_list_upsert(WorkspaceList *list, const WorkspaceEntry *entry, uint32_t *out_index);
void workspace_list_remove(WorkspaceList *list, uint32_t index);
bool workspace_entry_is_valid(const WorkspaceEntry *entry);

// "ab12 cd34 ..." (auth_identity_fingerprint) -> 32 lowercase hex digits.
bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDENTITY_HEX + 1]);
// One or two capital letters for a tile: initials of the first two words of
// `name` (ASCII letters/digits), else of `fallback` (a host). Never empty.
void workspace_initials(const char *name, const char *fallback, char out[8]);

// --- Invite links ------------------------------------------------------------
bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite);
ErrCode workspace_invite_link_format(const WorkspaceInvite *invite, char *out, size_t cap);

#endif
