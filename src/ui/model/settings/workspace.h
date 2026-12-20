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
#include "ui/model/settings/account_file.h"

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
    uint64_t user_id;
    char identity_hex[WORKSPACE_IDENTITY_HEX + 1];
    char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
} WorkspaceEntry;

typedef struct {
    WorkspaceEntry entries[WORKSPACE_MAX];
    uint32_t count;
} WorkspaceList;

typedef struct {
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
    bool use_tls;
    char code[RESET_CODE_CHARS + 1];
} WorkspaceInvite;

bool workspace_list_parse(StrSlice contents, WorkspaceList *out_list);
ErrCode workspace_list_format(const WorkspaceList *list, char *out, size_t cap, size_t *out_len);
ErrCode workspace_list_load(const char *path, WorkspaceList *out_list);
ErrCode workspace_list_save(const char *path, const WorkspaceList *list);

int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const char *host,
                                     uint16_t port);
int32_t workspace_list_find_identity(const WorkspaceList *list, const char *identity_hex, uint64_t user_id);
ErrCode workspace_list_upsert(WorkspaceList *list, const WorkspaceEntry *entry, uint32_t *out_index);
void workspace_list_remove(WorkspaceList *list, uint32_t index);
bool workspace_entry_is_valid(const WorkspaceEntry *entry);

bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDENTITY_HEX + 1]);
void workspace_initials(const char *name, const char *fallback, char out[8]);

bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite);
ErrCode workspace_invite_link_format(const WorkspaceInvite *invite, char *out, size_t cap);

#endif
