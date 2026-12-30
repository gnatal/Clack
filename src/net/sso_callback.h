#ifndef CLACK_NET_SSO_CALLBACK_H
#define CLACK_NET_SSO_CALLBACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SSO_MAX_CODE_BYTES 2048u

typedef enum {
    SSO_CALLBACK_OTHER,
    SSO_CALLBACK_CODE,
    SSO_CALLBACK_REFUSED,
} SsoCallbackKind;

SsoCallbackKind sso_callback_parse(StrSlice request, const char *state, char out_code[SSO_MAX_CODE_BYTES + 1]);
bool sso_query_find(StrSlice query, const char *name, char *out, size_t cap);
bool sso_query_find_wrapped(StrSlice query, const char *name, char *out, size_t cap);
bool sso_query_append(char *out, size_t cap, const char *name, const char *value);

ErrCode sso_listener_open(int *out_fd, uint16_t *out_port);
ErrCode sso_listener_wait(int listen_fd, int wake_fd, uint64_t deadline_ms, const char *state,
                          char out_code[SSO_MAX_CODE_BYTES + 1]);

#endif
