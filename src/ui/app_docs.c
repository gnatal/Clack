// Part 16: the open channel's end-to-end encrypted documents (canvases,
// lists, the bookmarks bar) on the client.
//
// The hub keeps one ordered log per channel (DOC_OP seq 1, 2, 3, ...). We
// process it strictly in order: a gap means we missed something, so we
// DOC_SYNC from the last op we processed. Every op is opened with the
// channel's document keyring (doc_keys.c); key shares addressed to us add
// keys, and ops we cannot open yet wait in a small pending queue that is
// retried, in log order, whenever a key arrives.
//
// Before writing, we make sure the newest key was made for the channel's
// current member_epoch (bumped whenever someone leaves): if not, we make a
// fresh key and share it with every member first, so people who left never
// read new edits. Members who joined later get every key we hold (they
// need the old ones to read the documents' history); one member per key
// (the lowest-id online holder) fills such gaps after a sync.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app.h"
#include "ui/app_internal.h"

#define APP_DOC_FILL_MAX_SHARES 32u  // Per pass: bounded work and traffic.
#define APP_DOC_PLAIN_CAP       16384u

// ===========================================================================
// State
// ===========================================================================

static void app_doc_free(AppDoc *doc) {
    if (doc->canvas != NULL) {
        canvas_free(doc->canvas);
        free(doc->canvas);
        doc->canvas = NULL;
    }
    if (doc->list != NULL) {
        list_free(doc->list);
        free(doc->list);
        doc->list = NULL;
    }
}

static void app_docs_drop_pending(AppDocState *docs, uint32_t index) {
    free(docs->pending[index].ciphertext);
    docs->pending[index].ciphertext = NULL;
    memmove(&docs->pending[index], &docs->pending[index + 1u],
            (size_t)(docs->pending_count - index - 1u) * sizeof(AppPendingOp));
    docs->pending_count--;
}

void app_docs_reset(AppChannels *chan) {
    AppDocState *docs = &chan->docs;
    for (uint32_t i = 0; i < docs->doc_count; i++) {
        app_doc_free(&docs->docs[i]);
    }
    while (docs->pending_count > 0) {
        app_docs_drop_pending(docs, docs->pending_count - 1u);
    }
    AppDocShare *shares = docs->shares;
    crypto_wipe(docs, sizeof(*docs));  // Keys are secrets.
    docs->shares = shares;
    bar_init(&docs->bar);
}

static AppDocState *app_docs_of(AppState *state) {
    return (state->chan != NULL) ? &state->chan->docs : NULL;
}

static void app_docs_request_sync(AppState *state) {
    AppDocState *docs = app_docs_of(state);
    if (docs == NULL || docs->channel_id == 0 || docs->is_sync_in_flight ||
        state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_DOC_SYNC;
    cmd.data.doc_sync.channel_id = docs->channel_id;
    cmd.data.doc_sync.after_seq = docs->applied_seq;
    docs->is_sync_in_flight = true;
    app_send_command(state, &cmd);
}

void app_docs_open_channel(AppState *state, uint64_t channel_id) {
    if (state->chan == NULL) {
        return;
    }
    app_docs_reset(state->chan);
    AppDocState *docs = &state->chan->docs;
    docs->channel_id = channel_id;
    docs->replica = crdt_new_replica();
    docs->next_nonce = 1;
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel != NULL && channel->docs_rev > 0) {
        app_docs_request_sync(state);
    } else {
        docs->is_synced = true;  // Nothing written yet.
    }
}

static const DocKey *app_docs_key(const AppDocState *docs, uint32_t key_id) {
    for (uint32_t i = 0; i < docs->key_count; i++) {
        if (docs->keys[i].key_id == key_id) {
            return &docs->keys[i];
        }
    }
    return NULL;
}

static void app_docs_add_key(AppDocState *docs, const DocKey *key) {
    if (app_docs_key(docs, key->key_id) != NULL) {
        return;
    }
    if (docs->key_count >= APP_DOC_MAX_KEYS) {
        // Forget the oldest: documents sealed with it stop opening for us.
        crypto_wipe(&docs->keys[0], sizeof(DocKey));
        memmove(&docs->keys[0], &docs->keys[1], (APP_DOC_MAX_KEYS - 1u) * sizeof(DocKey));
        docs->key_count--;
    }
    docs->keys[docs->key_count] = *key;
    docs->key_count++;
}

static bool app_docs_has_share(const AppDocState *docs, uint64_t recipient_id, uint32_t key_id) {
    for (uint32_t i = 0; i < docs->share_count; i++) {
        if (docs->shares[i].recipient_id == recipient_id && docs->shares[i].key_id == key_id) {
            return true;
        }
    }
    return false;
}

static void app_docs_note_share(AppDocState *docs, uint64_t recipient_id, uint32_t key_id) {
    if (docs->shares != NULL && docs->share_count < APP_DOC_MAX_SHARES &&
        !app_docs_has_share(docs, recipient_id, key_id)) {
        docs->shares[docs->share_count].recipient_id = recipient_id;
        docs->shares[docs->share_count].key_id = key_id;
        docs->share_count++;
    }
}

static AppDoc *app_docs_find(AppDocState *docs, uint64_t doc_id) {
    for (uint32_t i = 0; i < docs->doc_count; i++) {
        if (docs->docs[i].doc_id == doc_id) {
            return &docs->docs[i];
        }
    }
    return NULL;
}

// A document seen for the first time (its first op, ours or anyone's).
static AppDoc *app_docs_add(AppDocState *docs, uint64_t doc_id, ProtoDocKind kind) {
    if (docs->doc_count >= APP_DOC_MAX || (kind != PROTO_DOC_CANVAS && kind != PROTO_DOC_LIST)) {
        return NULL;
    }
    AppDoc *doc = &docs->docs[docs->doc_count];
    memset(doc, 0, sizeof(*doc));
    doc->doc_id = doc_id;
    doc->kind = kind;
    if (kind == PROTO_DOC_CANVAS) {
        doc->canvas = calloc(1, sizeof(CanvasDoc));
        if (doc->canvas == NULL || canvas_init(doc->canvas) != ERR_OK) {
            free(doc->canvas);
            doc->canvas = NULL;
            return NULL;
        }
    } else {
        doc->list = calloc(1, sizeof(ListTable));
        if (doc->list == NULL || list_init(doc->list) != ERR_OK) {
            free(doc->list);
            doc->list = NULL;
            return NULL;
        }
    }
    docs->doc_count++;
    return doc;
}

// ===========================================================================
// Applying ops
// ===========================================================================

typedef enum {
    APP_DOC_APPLIED,
    APP_DOC_WAIT,     // No key yet, or the document waits for an earlier op.
    APP_DOC_DROPPED,  // Forged, malformed or over a cap: never retried.
} AppDocOutcome;

// Canvas title: its first non-empty line without the leading '#'s.
static void app_doc_refresh_title(AppDoc *doc) {
    if (doc->list != NULL) {
        snprintf(doc->title, sizeof(doc->title), "%s", doc->list->title[0] != '\0' ? doc->list->title : "Untitled list");
        return;
    }
    char head[APP_DOC_TITLE_BYTES * 4u];
    size_t len = 0;
    size_t start = 0;
    size_t n = 0;
    for (uint32_t i = 0; i < doc->canvas->count && n + 4u < sizeof(head); i++) {
        const CanvasElem *e = &doc->canvas->elems[i];
        if (e->is_deleted) {
            continue;
        }
        if (e->bytes[0] == '\n' && n > start) {
            break;
        }
        memcpy(head + n, e->bytes, e->len);
        n += e->len;
    }
    while (start < n && (head[start] == '#' || head[start] == ' ' || head[start] == '\n')) {
        start++;
    }
    len = utf8_floor_boundary(head + start, n - start, APP_DOC_TITLE_BYTES);
    snprintf(doc->title, sizeof(doc->title), "%.*s", (int)len, head + start);
    if (doc->title[0] == '\0') {
        snprintf(doc->title, sizeof(doc->title), "Untitled canvas");
    }
}

static AppDocOutcome app_docs_apply_plain(AppDocState *docs, const AppPendingOp *op, ByteSlice plain) {
    if (op->kind == PROTO_DOC_BOOKMARKS) {
        return (bar_apply(&docs->bar, plain) == ERR_OK) ? APP_DOC_APPLIED : APP_DOC_DROPPED;
    }
    AppDoc *doc = app_docs_find(docs, op->doc_id);
    if (doc == NULL) {
        doc = app_docs_add(docs, op->doc_id, op->kind);
    }
    if (doc == NULL || doc->kind != op->kind) {
        return APP_DOC_DROPPED;
    }
    ErrCode err = (doc->canvas != NULL) ? canvas_apply(doc->canvas, plain)
                                        : list_apply(doc->list, plain, op->author_id, op->sent_at_ms);
    if (err == ERR_NOT_FOUND) {
        return APP_DOC_WAIT;  // A causality gap: an earlier op of this document is still pending.
    }
    app_doc_refresh_title(doc);
    return (err == ERR_OK) ? APP_DOC_APPLIED : APP_DOC_DROPPED;
}

static AppDocOutcome app_docs_open_op(AppState *state, const AppPendingOp *op) {
    AppDocState *docs = &state->chan->docs;
    const DocKey *key = app_docs_key(docs, op->key_id);
    const DirUser *author = dir_find_user(&state->dir, op->author_id);
    if (key == NULL || author == NULL || !author->has_e2ee_key) {
        return APP_DOC_WAIT;
    }
    static uint8_t plain[APP_DOC_PLAIN_CAP];  // UI thread only.
    size_t plain_len = 0;
    DocOpContext ctx = {.channel_id = docs->channel_id, .doc_id = op->doc_id, .doc_kind = (uint8_t)op->kind,
                        .author_id = op->author_id};
    ErrCode err = doc_op_open(&author->e2ee_key, &ctx, key, bytes_make(op->ciphertext, op->ciphertext_len), plain,
                              sizeof(plain), &plain_len);
    if (err != ERR_OK) {
        LOG_WARN("dropping a document op that does not verify (channel %llu, seq %llu)",
                 (unsigned long long)docs->channel_id, (unsigned long long)op->seq);
        return APP_DOC_DROPPED;
    }
    AppDocOutcome outcome = app_docs_apply_plain(docs, op, bytes_make(plain, plain_len));
    crypto_wipe(plain, plain_len);
    return outcome;
}

static void app_docs_retry_pending(AppState *state) {
    AppDocState *docs = &state->chan->docs;
    uint32_t i = 0;
    while (i < docs->pending_count) {
        AppDocOutcome outcome = app_docs_open_op(state, &docs->pending[i]);
        if (outcome == APP_DOC_WAIT) {
            i++;
        } else {
            app_docs_drop_pending(docs, i);
        }
    }
}

static void app_docs_park(AppDocState *docs, const AppPendingOp *op) {
    if (docs->pending_count >= APP_DOC_MAX_PENDING) {
        app_docs_drop_pending(docs, 0);  // Oldest first: bounded memory.
    }
    AppPendingOp *slot = &docs->pending[docs->pending_count];
    *slot = *op;
    slot->ciphertext = malloc(op->ciphertext_len);
    if (slot->ciphertext == NULL) {
        return;
    }
    memcpy(slot->ciphertext, op->ciphertext, op->ciphertext_len);
    docs->pending_count++;
}

static void app_docs_on_key_share(AppState *state, const NetEvent *evt) {
    AppDocState *docs = &state->chan->docs;
    uint32_t key_id = evt->data.doc_op.key_id;
    app_docs_note_share(docs, evt->data.doc_op.recipient_id, key_id);
    if (evt->data.doc_op.recipient_id != state->self_user_id || app_docs_key(docs, key_id) != NULL ||
        !state->e2ee.has_identity) {
        return;
    }
    const DirUser *sender = dir_find_user(&state->dir, evt->data.doc_op.author_id);
    if (sender == NULL || !sender->has_e2ee_key) {
        return;  // Another member re-shares it once they see the gap.
    }
    DocKey key = {0};
    ByteSlice sealed = bytes_make(evt->data.doc_op.ciphertext, evt->data.doc_op.ciphertext_len);
    ErrCode err = doc_share_open(&state->e2ee.identity, state->self_user_id, &sender->e2ee_key, sender->id,
                                 docs->channel_id, key_id, sealed, &key);
    if (err == ERR_OK) {
        app_docs_add_key(docs, &key);
        app_docs_retry_pending(state);
    }
    doc_key_wipe(&key);
}

static void app_docs_process(AppState *state, const NetEvent *evt) {
    AppDocState *docs = &state->chan->docs;
    if (evt->data.doc_op.doc_kind == PROTO_DOC_KEYS) {
        app_docs_on_key_share(state, evt);
        return;
    }
    AppPendingOp op = {
        .seq = evt->data.doc_op.seq,
        .doc_id = evt->data.doc_op.doc_id,
        .kind = evt->data.doc_op.doc_kind,
        .key_id = evt->data.doc_op.key_id,
        .author_id = evt->data.doc_op.author_id,
        .sent_at_ms = evt->data.doc_op.sent_at_ms,
        .ciphertext = evt->data.doc_op.ciphertext,
        .ciphertext_len = evt->data.doc_op.ciphertext_len,
    };
    // Ops of a document already waiting keep their order behind it.
    bool is_doc_waiting = false;
    for (uint32_t i = 0; i < docs->pending_count; i++) {
        is_doc_waiting = is_doc_waiting || docs->pending[i].doc_id == op.doc_id;
    }
    AppDocOutcome outcome = is_doc_waiting ? APP_DOC_WAIT : app_docs_open_op(state, &op);
    if (outcome == APP_DOC_WAIT) {
        app_docs_park(docs, &op);
    }
}

void app_docs_on_op(AppState *state, const NetEvent *evt) {
    AppDocState *docs = app_docs_of(state);
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.doc_op.channel_id);
    if (channel != NULL && evt->data.doc_op.seq > channel->docs_rev) {
        channel->docs_rev = evt->data.doc_op.seq;
    }
    if (docs == NULL || evt->data.doc_op.channel_id != docs->channel_id) {
        return;  // Another channel's: read when it is opened.
    }
    uint64_t seq = evt->data.doc_op.seq;
    if (seq <= docs->applied_seq) {
        return;  // Already processed (a sync overlapping live ops).
    }
    if (seq != docs->applied_seq + 1u) {
        app_docs_request_sync(state);  // We missed something: catch up in order.
        return;
    }
    bool is_canvas_open = state->modal == MODAL_CHANNELS && state->chan->view == CHV_CANVAS;
    if (is_canvas_open) {
        app_docs_canvas_commit(state);  // Our unsent typing first, so it merges (no-op when clean).
    }
    docs->applied_seq = seq;
    app_docs_process(state, evt);
    if (is_canvas_open) {
        app_docs_canvas_load_editor(state);
    }
    state->needs_redraw = true;
}

void app_docs_on_sync_done(AppState *state, const NetEvent *evt) {
    AppDocState *docs = app_docs_of(state);
    if (docs == NULL || evt->data.doc_sync_done.channel_id != docs->channel_id) {
        return;
    }
    docs->is_sync_in_flight = false;
    const DirChannel *channel = dir_find_channel(&state->dir, docs->channel_id);
    bool is_behind = channel != NULL && docs->applied_seq < channel->docs_rev;
    if (evt->data.doc_sync_done.has_more || is_behind) {
        app_docs_request_sync(state);
        return;
    }
    docs->is_synced = true;
    app_docs_fill_gaps(state);
    state->needs_redraw = true;
}

// ===========================================================================
// Writing
// ===========================================================================

static void app_docs_send_raw(AppState *state, uint64_t doc_id, ProtoDocKind kind, uint64_t recipient_id,
                              uint32_t key_id, ByteSlice sealed) {
    AppDocState *docs = &state->chan->docs;
    NetCommand cmd = {0};
    uint64_t nonce = docs->next_nonce++;
    if (net_command_make_doc_op(docs->channel_id, doc_id, kind, nonce, recipient_id, key_id, sealed, &cmd) ==
        ERR_OK) {
        app_send_command(state, &cmd);
    }
}

static bool app_docs_share_key(AppState *state, const DocKey *key, const DirUser *member) {
    AppDocState *docs = &state->chan->docs;
    uint8_t sealed[DOC_SHARE_SEALED_BYTES];
    size_t len = 0;
    if (!member->has_e2ee_key ||
        doc_share_seal(&state->e2ee.identity, state->self_user_id, &member->e2ee_key, member->id, docs->channel_id,
                       key, sealed, sizeof(sealed), &len) != ERR_OK) {
        return false;
    }
    app_docs_send_raw(state, 0, PROTO_DOC_KEYS, member->id, key->key_id, bytes_make(sealed, len));
    app_docs_note_share(docs, member->id, key->key_id);
    return true;
}

// A fresh key, shared with every member we can seal for (ourselves too:
// our other devices).
static const DocKey *app_docs_rotate(AppState *state, uint32_t epoch) {
    AppDocState *docs = &state->chan->docs;
    DocKey key = {0};
    doc_key_generate(epoch, &key);
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, docs->channel_id, &first);
    for (size_t i = 0; i < count; i++) {
        const DirUser *member = dir_find_user(&state->dir, state->dir.members[first + i].user_id);
        if (member != NULL) {
            (void)app_docs_share_key(state, &key, member);
        }
    }
    app_docs_add_key(docs, &key);
    doc_key_wipe(&key);
    return &docs->keys[docs->key_count - 1u];
}

// The key to write with: the newest one, unless the members changed since.
static const DocKey *app_docs_write_key(AppState *state) {
    AppDocState *docs = &state->chan->docs;
    const DirChannel *channel = dir_find_channel(&state->dir, docs->channel_id);
    uint32_t epoch = (channel != NULL) ? channel->member_epoch : 0u;
    const DocKey *newest = NULL;
    for (uint32_t i = 0; i < docs->key_count; i++) {
        if (newest == NULL || docs->keys[i].epoch >= newest->epoch) {
            newest = &docs->keys[i];
        }
    }
    if (newest != NULL && newest->epoch >= epoch) {
        return newest;
    }
    return app_docs_rotate(state, epoch);
}

ErrCode app_docs_send(AppState *state, uint64_t doc_id, ProtoDocKind kind, ByteSlice plain) {
    AppDocState *docs = app_docs_of(state);
    if (docs == NULL || docs->channel_id == 0 || !state->e2ee.has_identity ||
        state->conn_status != CONN_STATUS_ONLINE) {
        return ERR_UNAVAILABLE;
    }
    if (!docs->is_synced) {
        return ERR_UNAVAILABLE;  // Writing before we know the keys would fork them.
    }
    const DocKey *key = app_docs_write_key(state);
    static uint8_t sealed[PROTO_MAX_DOC_OP_BYTES];  // UI thread only.
    size_t len = 0;
    DocOpContext ctx = {.channel_id = docs->channel_id, .doc_id = doc_id, .doc_kind = (uint8_t)kind,
                        .author_id = state->self_user_id};
    ErrCode err = doc_op_seal(&state->e2ee.identity, &ctx, key, plain, sealed, sizeof(sealed), &len);
    if (err == ERR_OK) {
        app_docs_send_raw(state, doc_id, kind, 0, key->key_id, bytes_make(sealed, len));
    }
    return err;
}

// One member per key fills the gaps: the lowest-id online holder.
static bool app_docs_should_fill(const AppState *state, uint32_t key_id) {
    const AppDocState *docs = &state->chan->docs;
    for (uint32_t i = 0; i < docs->share_count; i++) {
        uint64_t holder = docs->shares[i].recipient_id;
        if (docs->shares[i].key_id != key_id || holder >= state->self_user_id) {
            continue;
        }
        const DirUser *user = dir_find_user(&state->dir, holder);
        if (user != NULL && user->is_online && dir_is_member(&state->dir, docs->channel_id, holder)) {
            return false;  // Someone before us will do it.
        }
    }
    return true;
}

void app_docs_fill_gaps(AppState *state) {
    AppDocState *docs = app_docs_of(state);
    if (docs == NULL || !docs->is_synced || !state->e2ee.has_identity || state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    uint32_t sent = 0;
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, docs->channel_id, &first);
    for (uint32_t k = 0; k < docs->key_count && sent < APP_DOC_FILL_MAX_SHARES; k++) {
        if (!app_docs_should_fill(state, docs->keys[k].key_id)) {
            continue;
        }
        for (size_t i = 0; i < count && sent < APP_DOC_FILL_MAX_SHARES; i++) {
            const DirUser *member = dir_find_user(&state->dir, state->dir.members[first + i].user_id);
            if (member != NULL && !app_docs_has_share(docs, member->id, docs->keys[k].key_id) &&
                app_docs_share_key(state, &docs->keys[k], member)) {
                sent++;
            }
        }
    }
}

// ===========================================================================
// Creating documents and the canvas editor
// ===========================================================================

static uint64_t app_docs_new_id(const AppDocState *docs) {
    uint64_t id = 0;
    while (id == 0 || id == 1u || app_docs_find((AppDocState *)docs, id) != NULL) {
        id = crdt_new_replica() & 0x7FFFFFFFFFFFFFFFull;  // 1 is the bookmarks bar.
    }
    return id;
}

static ErrCode app_docs_first_op(AppState *state, AppDoc *doc, StrSlice title) {
    AppDocState *docs = &state->chan->docs;
    static uint8_t op[CANVAS_MAX_OP_BYTES];  // UI thread only.
    size_t len = 0;
    if (doc->canvas != NULL) {
        char text[LIST_MAX_NAME_BYTES + 8];
        int n = snprintf(text, sizeof(text), "# %.*s\n", (int)title.len, title.ptr);
        bool has_op = false;
        ErrCode err = canvas_make_edit(doc->canvas, docs->replica, str_make(text, (size_t)n), op, sizeof(op), &len,
                                       &has_op);
        return (err == ERR_OK) ? app_docs_send(state, doc->doc_id, PROTO_DOC_CANVAS, bytes_make(op, len)) : err;
    }
    ErrCode err = list_make_title(doc->list, docs->replica, title, op, sizeof(op), &len);
    if (err == ERR_OK) {
        err = list_apply(doc->list, bytes_make(op, len), state->self_user_id, 0);
    }
    return (err == ERR_OK) ? app_docs_send(state, doc->doc_id, PROTO_DOC_LIST, bytes_make(op, len)) : err;
}

ErrCode app_docs_create(AppState *state, ProtoDocKind kind, StrSlice title, uint32_t *out_index) {
    AppDocState *docs = app_docs_of(state);
    if (docs == NULL || docs->channel_id == 0 || title.len == 0 || title.len > LIST_MAX_NAME_BYTES ||
        !utf8_is_valid(title.ptr, title.len) || str_has_control_chars(title, false)) {
        return ERR_INVALID_ARG;
    }
    if (!docs->is_synced || state->conn_status != CONN_STATUS_ONLINE) {
        return ERR_UNAVAILABLE;
    }
    AppDoc *doc = app_docs_add(docs, app_docs_new_id(docs), kind);
    if (doc == NULL) {
        return ERR_LIMIT_REACHED;
    }
    ErrCode err = app_docs_first_op(state, doc, title);
    if (err != ERR_OK) {
        app_doc_free(doc);
        docs->doc_count--;
        return err;
    }
    app_doc_refresh_title(doc);
    *out_index = docs->doc_count - 1u;
    return ERR_OK;
}

static AppDoc *app_docs_open_canvas(AppState *state) {
    AppChannels *chan = state->chan;
    if (chan == NULL || chan->open_doc >= chan->docs.doc_count) {
        return NULL;
    }
    AppDoc *doc = &chan->docs.docs[chan->open_doc];
    return (doc->canvas != NULL) ? doc : NULL;
}

void app_docs_canvas_commit(AppState *state) {
    AppDoc *doc = app_docs_open_canvas(state);
    if (doc == NULL) {
        return;
    }
    static uint8_t op[CANVAS_MAX_OP_BYTES];  // UI thread only.
    StrSlice target = input_edit_text(&state->modal_inputs[0]);
    for (uint32_t guard = 0; guard < 64u; guard++) {  // A long paste takes a few ops.
        size_t len = 0;
        bool has_op = false;
        ErrCode err = canvas_make_edit(doc->canvas, state->chan->docs.replica, target, op, sizeof(op), &len, &has_op);
        if (err != ERR_OK || !has_op) {
            break;
        }
        if (app_docs_send(state, doc->doc_id, PROTO_DOC_CANVAS, bytes_make(op, len)) != ERR_OK) {
            app_notice(state, "Canvas changes are kept here until you are back online.");
            break;
        }
    }
    app_doc_refresh_title(doc);
    state->chan->canvas_edited_ms = 0;
}

void app_docs_canvas_load_editor(AppState *state) {
    AppDoc *doc = app_docs_open_canvas(state);
    if (doc == NULL) {
        return;
    }
    static char text[INPUT_EDIT_MAX_BYTES + 1];  // UI thread only.
    size_t len = 0;
    InputEdit *edit = &state->modal_inputs[0];
    if (canvas_text(doc->canvas, text, sizeof(text), &len) != ERR_OK) {
        app_notice(state, "This canvas is larger than the editor (%u kB).", INPUT_EDIT_MAX_BYTES / 1024u);
        return;
    }
    if (str_equals(input_edit_text(edit), str_make(text, len))) {
        return;
    }
    size_t cursor = edit->cursor;
    input_edit_clear(edit);
    edit->multiline = true;
    (void)input_edit_insert(edit, str_make(text, len));
    size_t at = (cursor < edit->len) ? utf8_floor_boundary(edit->text, edit->len, cursor) : edit->len;
    (void)input_edit_select_range(edit, at, at);
}

// ===========================================================================
// Hooks from the rest of the app
// ===========================================================================

void app_channels_on_channel(AppState *state, uint64_t channel_id) {
    AppDocState *docs = app_docs_of(state);
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (docs == NULL || channel == NULL || channel_id != docs->channel_id) {
        return;
    }
    if (channel->docs_rev > docs->applied_seq) {
        docs->is_synced = false;
        app_docs_request_sync(state);  // Reconnected, or we missed live ops.
    }
}

void app_channels_on_member_change(AppState *state, uint64_t channel_id) {
    AppDocState *docs = app_docs_of(state);
    if (docs != NULL && channel_id == docs->channel_id) {
        app_docs_fill_gaps(state);  // Someone joined: they need the keys.
    }
}

void app_channels_on_channel_switch(AppState *state) {
    AppDocState *docs = app_docs_of(state);
    if (docs != NULL && docs->channel_id != state->active_channel_id) {
        app_docs_open_channel(state, state->active_channel_id);
    }
}
