#ifndef CLACK_SERVER_FEATURES_APPS_SLACK_PAYLOAD_H
#define CLACK_SERVER_FEATURES_APPS_SLACK_PAYLOAD_H

#include <stddef.h>

#include "core/err.h"
#include "core/str.h"

#define SLACK_MAX_PAYLOAD_BYTES 32768u
#define SLACK_MAX_TOKENS        2048u

ErrCode slack_payload_to_body(StrSlice json, char *out, size_t cap, size_t *out_len);

#endif
