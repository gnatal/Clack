#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"

#define USER_SELF  1u
#define USER_ALICE 2u
#define CH_GENERAL 10u
#define CH_RANDOM  11u

#define HUB_MAX_OPS   512u
#define ALICE_REPLICA 77u
#define LINE          "0123456789 0123456789 0123456789 0123456789 012345678\n"
#define LINE_COUNT    800u

typedef struct {
    uint64_t channel_id;
    uint64_t doc_id;
    ProtoDocKind kind;
    uint64_t nonce;
    uint64_t recipient_id;
    uint32_t key_id;
    uint64_t author_id;
    uint64_t seq;
    uint8_t *ciphertext;
    size_t len;
} HubOp;

typedef struct {
    AppState *state;
    E2eeIdentity alice;
    HubOp ops[HUB_MAX_OPS];
    uint32_t op_count;
    uint32_t echoed;
    uint32_t canvas_sends;
    uint64_t sync_channel;
    uint64_t sync_after;
    bool is_losing;
    DocKey keys[8];
    uint32_t key_count;
} FakeHub;

static FakeHub g_hub;
static char g_text[CANVAS_MAX_ELEMS * 4u + 1u];
static char g_big[sizeof(LINE) * LINE_COUNT];

static uint64_t hub_rev(uint64_t channel_id) {
    uint64_t rev = 0;
    for (uint32_t i = 0; i < g_hub.op_count; i++) {
        rev += (g_hub.ops[i].channel_id == channel_id) ? 1u : 0u;
    }
    return rev;
}

static void hub_store(HubOp op, const uint8_t *ciphertext, size_t len) {
    CHECK(g_hub.op_count < HUB_MAX_OPS);
    op.seq = hub_rev(op.channel_id) + 1u;
    op.ciphertext = malloc(len);
    CHECK(op.ciphertext != NULL);
    memcpy(op.ciphertext, ciphertext, len);
    op.len = len;
    g_hub.ops[g_hub.op_count++] = op;
}

static void hub_remember_keys(void) {
    const AppDocState *docs = &g_hub.state->chan->docs;
    for (uint32_t i = 0; i < docs->key_count; i++) {
        bool is_known = false;
        for (uint32_t k = 0; k < g_hub.key_count; k++) {
            is_known = is_known || g_hub.keys[k].key_id == docs->keys[i].key_id;
        }
        if (!is_known && g_hub.key_count < 8u) {
            g_hub.keys[g_hub.key_count++] = docs->keys[i];
        }
    }
}

static void on_send_command(const NetCommand *cmd, void *userdata) {
    (void)userdata;
    hub_remember_keys();
    if (cmd->type == NET_CMD_DOC_SYNC) {
        g_hub.sync_channel = cmd->data.doc_sync.channel_id;
        g_hub.sync_after = cmd->data.doc_sync.after_seq;
    }
    if (cmd->type != NET_CMD_DOC_OP) {
        return;
    }
    g_hub.canvas_sends += (cmd->data.doc_op.doc_kind == PROTO_DOC_CANVAS) ? 1u : 0u;
    if (g_hub.is_losing) {
        return;
    }
    HubOp op = {.channel_id = cmd->data.doc_op.channel_id, .doc_id = cmd->data.doc_op.doc_id,
                .kind = cmd->data.doc_op.doc_kind, .nonce = cmd->data.doc_op.client_nonce,
                .recipient_id = cmd->data.doc_op.recipient_id, .key_id = cmd->data.doc_op.key_id,
                .author_id = USER_SELF};
    hub_store(op, cmd->data.doc_op.ciphertext, cmd->data.doc_op.ciphertext_len);
}

static void hub_deliver(const HubOp *op, bool is_live) {
    NetEvent evt = {.type = NET_EVT_DOC_OP};
    evt.data.doc_op.channel_id = op->channel_id;
    evt.data.doc_op.doc_id = op->doc_id;
    evt.data.doc_op.doc_kind = op->kind;
    evt.data.doc_op.client_nonce = is_live ? op->nonce : 0u;
    evt.data.doc_op.recipient_id = op->recipient_id;
    evt.data.doc_op.key_id = op->key_id;
    evt.data.doc_op.ciphertext = op->ciphertext;
    evt.data.doc_op.ciphertext_len = op->len;
    evt.data.doc_op.seq = op->seq;
    evt.data.doc_op.author_id = op->author_id;
    app_channels_on_net_event(g_hub.state, &evt);
}

static void hub_answer_sync(void) {
    uint64_t channel_id = g_hub.sync_channel;
    g_hub.sync_channel = 0;
    for (uint32_t i = 0; i < g_hub.op_count; i++) {
        if (g_hub.ops[i].channel_id == channel_id && g_hub.ops[i].seq > g_hub.sync_after) {
            hub_deliver(&g_hub.ops[i], false);
        }
    }
    NetEvent evt = {.type = NET_EVT_DOC_SYNC_DONE};
    evt.data.doc_sync_done.channel_id = channel_id;
    app_channels_on_net_event(g_hub.state, &evt);
}

static void hub_run(void) {
    while (g_hub.echoed < g_hub.op_count || g_hub.sync_channel != 0) {
        if (g_hub.sync_channel != 0) {
            hub_answer_sync();
        } else {
            hub_deliver(&g_hub.ops[g_hub.echoed++], true);
        }
    }
}

static void go_offline(void) {
    g_hub.state->conn_status = CONN_STATUS_CONNECTING;
    g_hub.echoed = g_hub.op_count;
    app_channels_on_disconnected(g_hub.state);
}

static void go_online(void) {
    static const uint64_t CHANNELS[] = {CH_GENERAL, CH_RANDOM};
    g_hub.is_losing = false;
    g_hub.state->conn_status = CONN_STATUS_ONLINE;
    for (size_t i = 0; i < 2u; i++) {
        dir_find_channel(&g_hub.state->dir, CHANNELS[i])->docs_rev = hub_rev(CHANNELS[i]);
        app_channels_on_channel(g_hub.state, CHANNELS[i]);
    }
    hub_run();
}

static bool hub_canvas(uint64_t doc_id, CanvasDoc *out) {
    static uint8_t plain[CANVAS_MAX_OP_BYTES];
    bool is_ok = canvas_init(out) == ERR_OK;
    for (uint32_t i = 0; i < g_hub.op_count && is_ok; i++) {
        const HubOp *op = &g_hub.ops[i];
        if (op->kind != PROTO_DOC_CANVAS || op->doc_id != doc_id) {
            continue;
        }
        const E2eePublicBundle *author = (op->author_id == USER_ALICE) ? &g_hub.alice.pub
                                                                       : &g_hub.state->e2ee.identity.pub;
        DocOpContext ctx = {.channel_id = op->channel_id, .doc_id = doc_id, .doc_kind = (uint8_t)PROTO_DOC_CANVAS,
                            .author_id = op->author_id};
        size_t len = 0;
        ErrCode err = ERR_NOT_FOUND;
        for (uint32_t k = 0; k < g_hub.key_count; k++) {
            if (g_hub.keys[k].key_id == op->key_id) {
                err = doc_op_open(author, &ctx, &g_hub.keys[k], bytes_make(op->ciphertext, op->len), plain,
                                  sizeof(plain), &len);
            }
        }
        is_ok = err == ERR_OK && canvas_apply(out, bytes_make(plain, len)) == ERR_OK;
    }
    return is_ok;
}

static bool hub_reads(uint64_t doc_id, StrSlice expect) {
    CanvasDoc doc = {0};
    size_t len = 0;
    bool is_ok = hub_canvas(doc_id, &doc) && canvas_text(&doc, g_text, sizeof(g_text), &len) == ERR_OK &&
                 str_equals(str_make(g_text, len), expect);
    canvas_free(&doc);
    return is_ok;
}

static bool hub_reads_cstr(uint64_t doc_id, const char *expect) {
    return hub_reads(doc_id, str_from_cstr(expect));
}

static void alice_writes(uint64_t doc_id, StrSlice target) {
    static uint8_t op[CANVAS_MAX_OP_BYTES];
    static uint8_t sealed[PROTO_MAX_DOC_OP_BYTES];
    CanvasDoc doc = {0};
    CHECK(hub_canvas(doc_id, &doc));
    const DocKey *key = &g_hub.keys[g_hub.key_count - 1u];
    bool has_op = true;
    while (has_op) {
        size_t len = 0;
        size_t sealed_len = 0;
        CHECK(canvas_make_edit(&doc, ALICE_REPLICA, target, op, sizeof(op), &len, &has_op) == ERR_OK);
        if (has_op) {
            DocOpContext ctx = {.channel_id = CH_GENERAL, .doc_id = doc_id, .doc_kind = (uint8_t)PROTO_DOC_CANVAS,
                                .author_id = USER_ALICE};
            CHECK(doc_op_seal(&g_hub.alice, &ctx, key, bytes_make(op, len), sealed, sizeof(sealed), &sealed_len) ==
                  ERR_OK);
            HubOp stored = {.channel_id = CH_GENERAL, .doc_id = doc_id, .kind = PROTO_DOC_CANVAS,
                            .key_id = key->key_id, .author_id = USER_ALICE};
            hub_store(stored, sealed, sealed_len);
        }
    }
    canvas_free(&doc);
}

static StrSlice editor_text(void) {
    return input_edit_text(&g_hub.state->modal_inputs[0]);
}

static void type_at_end(const char *text) {
    InputEdit *edit = &g_hub.state->modal_inputs[0];
    (void)input_edit_select_range(edit, edit->len, edit->len);
    CHECK(input_edit_insert(edit, str_from_cstr(text)));
}

static void autosave(int64_t now_ms) {
    app_channels_tick(g_hub.state, now_ms);
    app_channels_tick(g_hub.state, now_ms + 1500);
}

static size_t unsent(void) {
    return app_doc_outbox_count(g_hub.state, CH_GENERAL);
}

static void open_canvas(uint64_t doc_id) {
    const AppDocState *docs = &g_hub.state->chan->docs;
    for (uint32_t i = 0; i < docs->doc_count; i++) {
        if (docs->docs[i].doc_id == doc_id) {
            app_channels_on_action(g_hub.state, CH_ACT_DOC_OPEN, i);
            return;
        }
    }
    CHECK(false);
}

static uint64_t new_canvas(const char *title) {
    uint32_t index = 0;
    app_switch_channel(g_hub.state, CH_GENERAL);
    hub_run();
    CHECK(app_docs_create(g_hub.state, PROTO_DOC_CANVAS, str_from_cstr(title), &index) == ERR_OK);
    app_channels_on_action(g_hub.state, CH_ACT_DOC_OPEN, index);
    return g_hub.state->chan->docs.docs[index].doc_id;
}

static void test_offline_edits_are_sent_on_reconnect(void) {
    uint64_t id = new_canvas("Plan");
    hub_run();
    CHECK(unsent() == 0 && hub_reads_cstr(id, "# Plan\n"));
    go_offline();
    type_at_end("typed offline\n");
    autosave(1000);
    CHECK(unsent() == 1u && hub_reads_cstr(id, "# Plan\n"));
    type_at_end("- [ ] task\n");
    app_channels_on_action(g_hub.state, CH_ACT_CANVAS_TOGGLE, 0);
    CHECK(unsent() == 3u && !g_hub.state->chan->is_result_error);
    app_modal_close(g_hub.state);
    alice_writes(id, str_from_cstr("# Plan B\n"));
    go_online();
    CHECK(unsent() == 0 && hub_reads_cstr(id, "# Plan B\ntyped offline\n- [x] task\n"));
    open_canvas(id);
    CHECK(str_equals(editor_text(), str_from_cstr("# Plan B\ntyped offline\n- [x] task\n")));
    app_modal_close(g_hub.state);
}

static void test_edits_survive_a_channel_switch(void) {
    uint64_t id = new_canvas("Notes");
    hub_run();
    go_offline();
    type_at_end("one\n");
    app_switch_channel(g_hub.state, CH_RANDOM);
    CHECK(g_hub.state->modal == MODAL_NONE && unsent() == 1u);
    go_online();
    CHECK(unsent() == 0 && hub_reads_cstr(id, "# Notes\none\n"));

    app_switch_channel(g_hub.state, CH_GENERAL);
    hub_run();
    open_canvas(id);
    go_offline();
    type_at_end("two\n");
    app_switch_channel(g_hub.state, CH_RANDOM);
    dir_find_channel(&g_hub.state->dir, CH_GENERAL)->member_epoch++;
    go_online();
    CHECK(unsent() == 1u && hub_reads_cstr(id, "# Notes\none\n"));
    uint32_t keys = g_hub.key_count;
    app_switch_channel(g_hub.state, CH_GENERAL);
    hub_run();
    CHECK(unsent() == 0 && g_hub.key_count == keys + 1u && hub_reads_cstr(id, "# Notes\none\ntwo\n"));
    open_canvas(id);
    CHECK(str_equals(editor_text(), str_from_cstr("# Notes\none\ntwo\n")));
    app_modal_close(g_hub.state);
}

static void test_lost_sends_are_repeated(void) {
    dir_find_channel(&g_hub.state->dir, CH_GENERAL)->member_epoch++;
    g_hub.is_losing = true;
    uint32_t stored = g_hub.op_count;
    uint64_t id = new_canvas("Lost");
    type_at_end("body\n");
    app_modal_close(g_hub.state);
    CHECK(g_hub.op_count == stored && unsent() == 2u);
    go_offline();
    go_online();
    CHECK(unsent() == 0 && hub_reads_cstr(id, "# Lost\nbody\n"));
    uint32_t key_id = g_hub.keys[g_hub.key_count - 1u].key_id;
    uint32_t shares = 0;
    for (uint32_t i = stored; i < g_hub.op_count; i++) {
        shares += (g_hub.ops[i].kind == PROTO_DOC_KEYS && g_hub.ops[i].key_id == key_id) ? 1u : 0u;
    }
    CHECK(shares == 2u);
}

static void test_unanswered_send_is_retried(void) {
    uint64_t id = new_canvas("Retry");
    hub_run();
    g_hub.is_losing = true;
    type_at_end("a\n");
    autosave(20000);
    type_at_end("b\n");
    autosave(23000);
    uint32_t sends = g_hub.canvas_sends;
    CHECK(unsent() == 2u);
    app_channels_tick(g_hub.state, 25000);
    CHECK(g_hub.canvas_sends == sends);
    CHECK(app_channels_next_deadline_ms(g_hub.state) > 25000);
    g_hub.is_losing = false;
    app_channels_tick(g_hub.state, 40000);
    CHECK(g_hub.canvas_sends == sends + 1u);
    hub_run();
    CHECK(unsent() == 0 && hub_reads_cstr(id, "# Retry\na\nb\n"));
    app_modal_close(g_hub.state);
}

static void test_a_long_canvas_keeps_its_end(void) {
    for (size_t i = 0; i < LINE_COUNT; i++) {
        memcpy(g_big + i * (sizeof(LINE) - 1u), LINE, sizeof(LINE) - 1u);
    }
    StrSlice big = str_make(g_big, (sizeof(LINE) - 1u) * LINE_COUNT);
    CHECK(big.len > INPUT_EDIT_MAX_BYTES);
    uint64_t id = new_canvas("Long");
    hub_run();
    alice_writes(id, big);
    hub_run();
    StrSlice shown = editor_text();
    CHECK(shown.len > 0 && shown.len < big.len && g_hub.state->chan->canvas_tail_len == big.len - shown.len);
    app_modal_close(g_hub.state);
    open_canvas(id);
    uint32_t sends = g_hub.canvas_sends;
    autosave(50000);
    app_modal_close(g_hub.state);
    CHECK(g_hub.canvas_sends == sends && hub_reads(id, big));

    open_canvas(id);
    InputEdit *edit = &g_hub.state->modal_inputs[0];
    CHECK(input_edit_delete_range(edit, 0, 12000));
    autosave(60000);
    hub_run();
    StrSlice rest = str_make(big.ptr + 12000, big.len - 12000);
    CHECK(hub_reads(id, rest));
    CHECK(g_hub.state->chan->canvas_tail_len == 0 && str_equals(editor_text(), rest));
    app_modal_close(g_hub.state);
}

static void test_archived_canvas_is_not_forked(void) {
    uint64_t id = new_canvas("Old");
    hub_run();
    dir_find_channel(&g_hub.state->dir, CH_GENERAL)->is_archived = true;
    type_at_end("late\n");
    autosave(80000);
    CHECK(unsent() == 0 && g_hub.state->chan->is_result_error);
    app_modal_close(g_hub.state);
    dir_find_channel(&g_hub.state->dir, CH_GENERAL)->is_archived = false;
    open_canvas(id);
    CHECK(str_equals(editor_text(), str_from_cstr("# Old\n")) && hub_reads_cstr(id, "# Old\n"));
    app_modal_close(g_hub.state);
}

static void seed(AppState *state) {
    DirChannel *channel = NULL;
    CHECK(dir_upsert_user(&state->dir, USER_SELF, str_from_cstr("me"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, USER_ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_GENERAL, str_from_cstr("general"), &channel) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_RANDOM, str_from_cstr("random"), &channel) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_GENERAL, USER_SELF) == ERR_OK);
    CHECK(dir_add_member(&state->dir, CH_GENERAL, USER_ALICE) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_hub.alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&state->e2ee.identity) == ERR_OK);
    state->e2ee.has_identity = true;
    DirUser *self = dir_find_user(&state->dir, USER_SELF);
    self->e2ee_key = state->e2ee.identity.pub;
    self->has_e2ee_key = true;
    DirUser *alice = dir_find_user(&state->dir, USER_ALICE);
    alice->e2ee_key = g_hub.alice.pub;
    alice->has_e2ee_key = true;
    state->self_user_id = USER_SELF;
    state->has_account = true;
    state->conn_status = CONN_STATUS_ONLINE;
    state->modal = MODAL_NONE;
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    CHECK(renderer != NULL && state != NULL);
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
    g_hub.state = state;
    state->on_send_command = on_send_command;
    seed(state);

    RUN_TEST(test_offline_edits_are_sent_on_reconnect);
    RUN_TEST(test_edits_survive_a_channel_switch);
    RUN_TEST(test_lost_sends_are_repeated);
    RUN_TEST(test_unanswered_send_is_retried);
    RUN_TEST(test_a_long_canvas_keeps_its_end);
    RUN_TEST(test_archived_canvas_is_not_forked);

    app_shutdown(state);
    free(state);
    for (uint32_t i = 0; i < g_hub.op_count; i++) {
        free(g_hub.ops[i].ciphertext);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("canvas_sync");
}
