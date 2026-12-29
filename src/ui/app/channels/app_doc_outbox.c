#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app/app.h"
#include "ui/app/app_internal.h"

#define APP_OUTBOX_FIRST_CAP 16u
#define APP_OUTBOX_MAX_ITEMS 4096u
#define APP_OUTBOX_MAX_BYTES (4u * 1024u * 1024u)
#define APP_OUTBOX_RESEND_MS 10000

static void app_doc_outbox_remove(AppDocOutbox *box, size_t index) {
    AppDocDraft *draft = &box->items[index];
    box->bytes -= draft->op_len;
    crypto_wipe(draft->op, draft->op_len);
    free(draft->op);
    draft->op = NULL;
    doc_key_wipe(&draft->key);
    memmove(&box->items[index], &box->items[index + 1u], (box->count - index - 1u) * sizeof(AppDocDraft));
    box->count--;
    crypto_wipe(&box->items[box->count], sizeof(AppDocDraft));
}

void app_doc_outbox_free(AppChannels *chan) {
    AppDocOutbox *box = &chan->outbox;
    while (box->count > 0) {
        app_doc_outbox_remove(box, box->count - 1u);
    }
    free(box->items);
    *box = (AppDocOutbox){0};
}

bool app_doc_outbox_reserve(AppState *state) {
    AppDocOutbox *box = &state->chan->outbox;
    if (box->count >= APP_OUTBOX_MAX_ITEMS || box->bytes + CANVAS_MAX_OP_BYTES > APP_OUTBOX_MAX_BYTES) {
        return false;
    }
    if (box->count < box->cap) {
        return true;
    }
    size_t cap = (box->cap == 0) ? APP_OUTBOX_FIRST_CAP : box->cap * 2u;
    AppDocDraft *items = calloc(cap, sizeof(AppDocDraft));
    if (items == NULL) {
        return false;
    }
    if (box->count > 0) {
        memcpy(items, box->items, box->count * sizeof(AppDocDraft));
        crypto_wipe(box->items, box->count * sizeof(AppDocDraft));
    }
    free(box->items);
    box->items = items;
    box->cap = cap;
    return true;
}

ErrCode app_doc_outbox_add(AppState *state, uint64_t doc_id, ByteSlice op) {
    AppDocOutbox *box = &state->chan->outbox;
    if (op.len == 0 || box->count >= box->cap) {
        return ERR_INVALID_ARG;
    }
    uint8_t *copy = malloc(op.len);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, op.ptr, op.len);
    box->items[box->count] = (AppDocDraft){
        .channel_id = state->chan->docs.channel_id,
        .doc_id = doc_id,
        .author_id = state->self_user_id,
        .nonce = crdt_new_replica(),
        .op = copy,
        .op_len = op.len,
    };
    box->count++;
    box->bytes += op.len;
    return ERR_OK;
}

static AppDocDraft *app_doc_outbox_first(AppState *state, uint64_t channel_id) {
    AppDocOutbox *box = &state->chan->outbox;
    for (size_t i = 0; i < box->count; i++) {
        if (box->items[i].channel_id == channel_id && box->items[i].author_id == state->self_user_id) {
            return &box->items[i];
        }
    }
    return NULL;
}

static ErrCode app_doc_outbox_send_closed(AppState *state, const DirChannel *channel, const AppDocDraft *draft) {
    if (state->conn_status != CONN_STATUS_ONLINE || !state->e2ee.has_identity || !draft->has_key ||
        draft->key.epoch < channel->member_epoch) {
        return ERR_UNAVAILABLE;
    }
    static uint8_t sealed[PROTO_MAX_DOC_OP_BYTES];
    size_t len = 0;
    DocOpContext ctx = {.channel_id = draft->channel_id, .doc_id = draft->doc_id,
                        .doc_kind = (uint8_t)PROTO_DOC_CANVAS, .author_id = draft->author_id};
    ErrCode err = doc_op_seal(&state->e2ee.identity, &ctx, &draft->key, bytes_make(draft->op, draft->op_len), sealed,
                              sizeof(sealed), &len);
    if (err != ERR_OK) {
        return err;
    }
    NetCommand cmd = {0};
    err = net_command_make_doc_op(draft->channel_id, draft->doc_id, PROTO_DOC_CANVAS, draft->nonce, 0,
                                  draft->key.key_id, bytes_make(sealed, len), &cmd);
    if (err == ERR_OK) {
        app_send_command(state, &cmd);
    }
    return err;
}

void app_doc_outbox_flush(AppState *state, uint64_t channel_id) {
    AppDocDraft *draft = app_doc_outbox_first(state, channel_id);
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (draft == NULL || draft->is_sent || channel == NULL || channel->is_archived) {
        return;
    }
    bool is_open = channel_id == state->chan->docs.channel_id;
    ErrCode err = is_open ? app_docs_send_draft(state, draft) : app_doc_outbox_send_closed(state, channel, draft);
    if (err == ERR_OK) {
        draft->is_sent = true;
        draft->sent_ms = 0;
    } else if (err != ERR_UNAVAILABLE) {
        LOG_WARN("could not send a canvas edit: %s", err_str(err));
    }
}

void app_doc_outbox_restore(AppState *state) {
    const AppDocOutbox *box = &state->chan->outbox;
    for (size_t i = 0; i < box->count; i++) {
        const AppDocDraft *draft = &box->items[i];
        if (draft->channel_id == state->chan->docs.channel_id && draft->author_id == state->self_user_id) {
            app_docs_restore_draft(state, draft);
        }
    }
}

void app_doc_outbox_keep_key(AppState *state) {
    AppDocOutbox *box = &state->chan->outbox;
    DocKey key = {0};
    if (box->count == 0 || !app_docs_confirmed_key(state, &key)) {
        return;
    }
    for (size_t i = 0; i < box->count; i++) {
        if (box->items[i].channel_id == state->chan->docs.channel_id) {
            box->items[i].key = key;
            box->items[i].has_key = true;
        }
    }
    doc_key_wipe(&key);
}

void app_doc_outbox_on_echo(AppState *state, const NetEvent *evt) {
    AppDocOutbox *box = &state->chan->outbox;
    uint64_t channel_id = evt->data.doc_op.channel_id;
    if (evt->data.doc_op.author_id != state->self_user_id || evt->data.doc_op.client_nonce == 0) {
        return;
    }
    for (size_t i = 0; i < box->count; i++) {
        if (box->items[i].channel_id == channel_id && box->items[i].nonce == evt->data.doc_op.client_nonce) {
            app_doc_outbox_remove(box, i);
            app_doc_outbox_flush(state, channel_id);
            return;
        }
    }
}

void app_doc_outbox_on_disconnected(AppState *state) {
    AppDocOutbox *box = &state->chan->outbox;
    for (size_t i = 0; i < box->count; i++) {
        box->items[i].is_sent = false;
    }
}

void app_doc_outbox_forget_channel(AppState *state, uint64_t channel_id) {
    AppDocOutbox *box = &state->chan->outbox;
    for (size_t i = box->count; i > 0; i--) {
        if (box->items[i - 1u].channel_id == channel_id) {
            app_doc_outbox_remove(box, i - 1u);
        }
    }
}

void app_doc_outbox_tick(AppState *state, int64_t now_ms) {
    AppDocOutbox *box = &state->chan->outbox;
    for (size_t i = 0; i < box->count; i++) {
        AppDocDraft *draft = &box->items[i];
        if (!draft->is_sent) {
            continue;
        }
        if (draft->sent_ms == 0) {
            draft->sent_ms = now_ms;
        } else if (now_ms - draft->sent_ms >= APP_OUTBOX_RESEND_MS) {
            draft->is_sent = false;
            app_doc_outbox_flush(state, draft->channel_id);
        }
    }
}

int64_t app_doc_outbox_next_deadline_ms(const AppState *state) {
    const AppDocOutbox *box = &state->chan->outbox;
    int64_t due = -1;
    for (size_t i = 0; i < box->count; i++) {
        const AppDocDraft *draft = &box->items[i];
        int64_t at = draft->sent_ms + APP_OUTBOX_RESEND_MS;
        if (draft->is_sent && draft->sent_ms != 0 && (due < 0 || at < due)) {
            due = at;
        }
    }
    return due;
}

size_t app_doc_outbox_count(const AppState *state, uint64_t channel_id) {
    const AppDocOutbox *box = &state->chan->outbox;
    size_t count = 0;
    for (size_t i = 0; i < box->count; i++) {
        count += (box->items[i].channel_id == channel_id) ? 1u : 0u;
    }
    return count;
}
