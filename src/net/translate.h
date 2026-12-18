#ifndef CLACK_NET_TRANSLATE_H
#define CLACK_NET_TRANSLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "net/unfurl.h"

#define TRANSLATE_MAX_URL_BYTES   256u
#define TRANSLATE_MAX_LANG_BYTES  16u
#define TRANSLATE_MAX_INPUT_BYTES 8192u
#define TRANSLATE_MAX_RESP_BYTES  65536u
#define TRANSLATE_TIMEOUT_MS      5000u

typedef struct {
    uint64_t message_id;
    ErrCode status;
    char lang[TRANSLATE_MAX_LANG_BYTES];
    char *text;
    size_t text_len;
} TranslateResult;

typedef void (*TranslateWakeFn)(void *ctx);
typedef struct TranslateWorker TranslateWorker;

bool translate_validate_url(StrSlice url, UnfurlParsedUrl *out);
bool translate_sockaddr_is_allowed(const struct sockaddr *sa);
bool translate_lang_is_valid(StrSlice lang);
ErrCode translate_build_request_json(StrSlice text, StrSlice target_lang,
                                     char *out, size_t cap, size_t *out_len);
bool translate_parse_response_json(StrSlice json, char *out_text, size_t out_cap, size_t *out_len);

ErrCode translate_fetch_sync(StrSlice url, StrSlice target_lang, StrSlice text,
                             char *out_text, size_t out_cap, size_t *out_len);

ErrCode translate_worker_start(TranslateWakeFn wake_fn, void *wake_ctx, TranslateWorker **out_worker);
void translate_worker_stop(TranslateWorker **worker);
bool translate_worker_submit(TranslateWorker *worker, uint64_t message_id,
                             StrSlice url, StrSlice target_lang, StrSlice text);
bool translate_worker_poll(TranslateWorker *worker, TranslateResult *out);
void translate_result_release(TranslateResult *res);

#endif
