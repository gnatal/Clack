#ifndef CLACK_UI_ACCOUNT_FILE_H
#define CLACK_UI_ACCOUNT_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "net/protocol.h"
#include "net/transport.h"

#define ACCOUNT_FILE_NAME      "last-account"
#define ACCOUNT_FILE_MAX_BYTES 512u

typedef struct {
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    char host[NET_MAX_HOST_BYTES + 1];
    uint16_t port;
} AccountRef;

bool account_endpoint_parse(StrSlice text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *out_port);
#define ACCOUNT_ENDPOINT_MAX_BYTES (NET_MAX_HOST_BYTES + 9u)
ErrCode account_endpoint_format(const char *host, uint16_t port, char *out, size_t cap);

bool account_file_parse(StrSlice contents, AccountRef *out_ref);
ErrCode account_file_format(const AccountRef *ref, char *out, size_t cap, size_t *out_len);

ErrCode account_file_load(const char *path, AccountRef *out_ref);
ErrCode account_file_save(const char *path, const AccountRef *ref);

ErrCode account_db_path(const char *data_dir, const AccountRef *ref, char *out, size_t cap);

#endif
