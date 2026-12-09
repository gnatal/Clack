#ifndef CLACK_UI_ACCOUNT_FILE_H
#define CLACK_UI_ACCOUNT_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/transport.h"

// Which account Clack opens when it starts: the last one that signed in.
// The file ("last-account" in the user data directory) holds two lines,
//
//     alice
//     chat.example.org:7200
//
// and nothing else. A user name and a server address are not secrets (both
// show in the app to everyone on that server); the session token stays in
// the OS keychain. The file is treated as untrusted input on load: every
// field is validated exactly like the command line's --name and --server.

#define ACCOUNT_FILE_NAME      "last-account"
#define ACCOUNT_FILE_MAX_BYTES 512u

typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
} AccountRef;

// "host:port" (a hostname or IPv4 literal: letters, digits, '.', '-') or
// "[v6]:port" (an IPv6 literal in brackets), with a port 1-65535. Whitespace
// around it is ignored. The host is stored without brackets. False leaves
// outputs alone.
bool account_endpoint_parse(StrSlice text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *out_port);
// The canonical text of an endpoint: "host:port" or "[v6]:port".
#define ACCOUNT_ENDPOINT_MAX_BYTES (NET_MAX_HOST_BYTES + 9u)
ErrCode account_endpoint_format(const char *host, uint16_t port, char *out, size_t cap);
// The host alone (as account_endpoint_parse stores it).
bool account_host_text_is_valid(StrSlice host);

// The file's contents. Parse is strict: exactly two valid lines (a final
// newline is optional). Format writes the canonical form.
bool account_file_parse(StrSlice contents, AccountRef *out_ref);
ErrCode account_file_format(const AccountRef *ref, char *out, size_t cap, size_t *out_len);

// ERR_NOT_FOUND when there is no file; ERR_INVALID_ARG when it is not valid.
ErrCode account_file_load(const char *path, AccountRef *out_ref);
// Writes a temporary file, then renames it over `path`: a crash never leaves
// a half-written file.
ErrCode account_file_save(const char *path, const AccountRef *ref);

// The local history file of an account on a server, inside data_dir (which
// ends with a path separator, as SDL_GetPrefPath returns it). Name and host
// are validated, so neither can contain '/' or form "..".
ErrCode account_db_path(const char *data_dir, const AccountRef *ref, char *out, size_t cap);

#endif
