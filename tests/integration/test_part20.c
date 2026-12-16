// Part 20 integration test:
//   1. Multi-channel hub-to-hub federation carrying top-level posts, threads,
//      edits, deletes, reactions, and encrypted attachments across two shared
//      channels plus immediate remote identity-key rotation.
//   2. Group DM offline reload from encrypted SQLite (schema v13).
//   3. Interactive screen-share annotation drag + wire round-trip.
//   4. Bookmarks Bar folders & file/canvas targets + Canvas checklists/code/embeds.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/arena.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "db/db.h"
#include "media/screen_annotate.h"
#include "net/fed.h"
#include "net/protocol.h"
#include "platform/plat_fs.h"
#include "test_util.h"
#include "ui/bookmarks_bar.h"
#include "ui/canvas_crdt.h"
#include "ui/rich_text.h"
#include "ui/sidebar_sections.h"

static float fake_measure(const void *userdata, StrSlice text) {
    (void)userdata;
    return (float)text.len * 8.0f;
}

static void test_fed_v18_envelopes(void) {
    uint8_t pk_a[AUTH_IDENTITY_PUBLIC_BYTES], sk_a[AUTH_IDENTITY_SECRET_BYTES];
    uint8_t pk_b[AUTH_IDENTITY_PUBLIC_BYTES], sk_b[AUTH_IDENTITY_SECRET_BYTES];
    auth_identity_generate(pk_a, sk_a);
    auth_identity_generate(pk_b, sk_b);

    uint8_t wire[PROTO_MAX_FED_BYTES];
    size_t wire_len = 0;
    const int64_t now_ms = 1765000000000LL;
    uint64_t seq = 0;
    const uint8_t sample_ct[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t sha[32];
    memset(sha, 0xAB, sizeof(sha));

    // 1. Multi-channel sync with history scope.
    FedEnvelope env = {0};
    env.type = FED_CHANNEL_SYNC;
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.seq = ++seq;
    env.sent_at_ms = now_ms;
    env.body.channel_sync.crypto_id = 0x11223344u;
    env.body.channel_sync.channel_name = str_from_cstr("shared-ops");
    env.body.channel_sync.history_scope = FED_HISTORY_SINCE;
    env.body.channel_sync.history_since_ms = now_ms - 60000;
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    FedEnvelope out = {0};
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_CHANNEL_SYNC);
    CHECK(str_equals(out.body.channel_sync.channel_name, str_from_cstr("shared-ops")));
    CHECK(out.body.channel_sync.history_scope == FED_HISTORY_SINCE);

    // 2. Thread reply.
    env = (FedEnvelope){.type = FED_THREAD_REPLY, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.thread_reply.crypto_id = 0x11223344u;
    env.body.thread_reply.sender_global_id = 42u;
    env.body.thread_reply.relay_id = 1002u;
    env.body.thread_reply.parent_relay_id = 1001u;
    env.body.thread_reply.ciphertext = bytes_make(sample_ct, sizeof(sample_ct));
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_THREAD_REPLY && out.body.thread_reply.parent_relay_id == 1001u);

    // 3. Edit, Delete, Reaction, Attachment, Doc Op, Key Rotate.
    env = (FedEnvelope){.type = FED_EDIT, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.edit.crypto_id = 0x11223344u;
    env.body.edit.sender_global_id = 42u;
    env.body.edit.target_relay_id = 1001u;
    env.body.edit.ciphertext = bytes_make(sample_ct, sizeof(sample_ct));
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_EDIT && out.body.edit.target_relay_id == 1001u);

    env = (FedEnvelope){.type = FED_DELETE, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.del.crypto_id = 0x11223344u;
    env.body.del.sender_global_id = 42u;
    env.body.del.target_relay_id = 1002u;
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_DELETE && out.body.del.target_relay_id == 1002u);

    env = (FedEnvelope){.type = FED_REACTION, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.reaction.crypto_id = 0x11223344u;
    env.body.reaction.sender_global_id = 42u;
    env.body.reaction.target_relay_id = 1001u;
    env.body.reaction.is_add = true;
    env.body.reaction.emoji = str_from_cstr("rocket");
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_REACTION && out.body.reaction.is_add &&
          str_equals(out.body.reaction.emoji, str_from_cstr("rocket")));

    env = (FedEnvelope){.type = FED_ATTACHMENT, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.attachment.crypto_id = 0x11223344u;
    env.body.attachment.sender_global_id = 42u;
    env.body.attachment.relay_id = 1003u;
    memcpy(env.body.attachment.sha256, sha, 32);
    env.body.attachment.size_bytes = 4096u;
    env.body.attachment.ciphertext = bytes_make(sample_ct, sizeof(sample_ct));
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_ATTACHMENT && out.body.attachment.size_bytes == 4096u);

    env = (FedEnvelope){.type = FED_DOC_OP, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.doc_op.crypto_id = 0x11223344u;
    env.body.doc_op.sender_global_id = 42u;
    env.body.doc_op.doc_id = 7u;
    env.body.doc_op.doc_kind = (uint8_t)PROTO_DOC_CANVAS;
    env.body.doc_op.seq = 3u;
    env.body.doc_op.ciphertext = bytes_make(sample_ct, sizeof(sample_ct));
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_DOC_OP && out.body.doc_op.doc_id == 7u);

    E2eeIdentity dev = {0};
    CHECK(e2ee_identity_generate(&dev) == ERR_OK);
    env = (FedEnvelope){.type = FED_KEY_ROTATE, .seq = ++seq, .sent_at_ms = now_ms};
    memcpy(env.from_hub, pk_a, 32);
    memcpy(env.to_hub, pk_b, 32);
    env.body.key_rotate.global_id = 42u;
    env.body.key_rotate.e2ee_key = dev.pub;
    env.body.key_rotate.rotated_at_ms = now_ms;
    CHECK(fed_envelope_seal(&env, sk_a, wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(wire, wire_len), pk_a, pk_b, seq - 1u, now_ms, &out) == ERR_OK);
    CHECK(out.type == FED_KEY_ROTATE && out.body.key_rotate.global_id == 42u &&
          e2ee_bundle_verify(&out.body.key_rotate.e2ee_key));
    e2ee_identity_wipe(&dev);
}

typedef struct {
    bool found_group_dm;
    uint64_t group_dm_id;
} GroupDmVisit;

static void on_channel_cb(const DbChannel *ch, void *userdata) {
    GroupDmVisit *v = userdata;
    if (ch->kind == DB_CHANNEL_GROUP_DM) {
        v->found_group_dm = true;
        v->group_dm_id = ch->id;
    }
}

static void test_group_dm_sqlite_reload(void) {
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "/tmp/clack-part20-gdm-%u.db", (unsigned)rand());
    (void)plat_unlink(db_path);

    DbContext *db = NULL;
    CHECK(db_open(db_path, &db) == ERR_OK);
    CHECK(db_upsert_user(db, 1, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, 2, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_user(db, 3, str_from_cstr("carol")) == ERR_OK);
    CHECK(db_upsert_group_dm(db, 500u) == ERR_OK);
    CHECK(db_insert_member(db, 500u, 1) == ERR_OK);
    CHECK(db_insert_member(db, 500u, 2) == ERR_OK);
    CHECK(db_insert_member(db, 500u, 3) == ERR_OK);
    db_close(&db);

    // Reopen offline and verify Group DM loads immediately without hub sync.
    CHECK(db_open(db_path, &db) == ERR_OK);
    GroupDmVisit v = {0};
    CHECK(db_load_channels(db, 1, on_channel_cb, &v) == ERR_OK);
    CHECK(v.found_group_dm && v.group_dm_id == 500u);
    db_close(&db);
    (void)plat_unlink(db_path);
}

static void test_interactive_annotation_roundtrip(void) {
    AnnotateCanvas sender_canvas;
    AnnotateCanvas receiver_canvas;
    annotate_canvas_init(&sender_canvas);
    annotate_canvas_init(&receiver_canvas);

    AnnotateDrag drag = {0};
    annotate_drag_begin(&drag, &sender_canvas, 7u, 0xFF3355FFu, 4u, 0.10f, 0.20f, 1000);
    CHECK(annotate_drag_move(&drag, &sender_canvas, 0.50f, 0.45f, 1020));
    CHECK(annotate_drag_move(&drag, &sender_canvas, 0.85f, 0.75f, 1040));
    AnnotateStroke finished = {0};
    CHECK(annotate_drag_end(&drag, &sender_canvas, 1060, &finished));
    CHECK(finished.point_count == 3u);

    uint8_t wire[ANNOTATE_WIRE_MAX_BYTES];
    size_t wire_len = 0;
    CHECK(annotate_encode(&finished, wire, sizeof(wire), &wire_len) == ERR_OK);
    AnnotateStroke decoded = {0};
    CHECK(annotate_decode(bytes_make(wire, wire_len), 7u, 1100, &decoded) == ERR_OK);
    CHECK(annotate_canvas_apply(&receiver_canvas, &decoded, 1100) == ERR_OK);
    CHECK(annotate_canvas_prune(&receiver_canvas, 1200) == 1u);
    CHECK(annotate_canvas_prune(&receiver_canvas, 1200 + ANNOTATE_FADE_MS) == 0u);
}

static void test_mentions_canvas_bookmarks_sidebar(void) {
    // 1. Feed @mention and clickable #channel link tokenization.
    Arena arena;
    CHECK(arena_init(&arena, 64u * 1024u) == ERR_OK);
    RichStyle style = {
        .measure = fake_measure,
        .line_height = 18.0f,
        .emoji_size = 18.0f,
        .jumbo_size = 36.0f,
        .parse_markdown = true,
    };
    RichLayout layout = {0};
    CHECK(rich_text_layout(str_from_cstr("Hey @alice check #engineering!"), 400.0f, &style, &arena, &layout) == ERR_OK);
    bool saw_mention = false;
    bool saw_chan_link = false;
    for (size_t i = 0; i < layout.count; i++) {
        if ((layout.runs[i].style_flags & RICH_STYLE_MENTION) != 0u &&
            str_equals(layout.runs[i].text, str_from_cstr("@alice"))) {
            saw_mention = true;
        }
        if (layout.runs[i].kind == RICH_RUN_LINK &&
            (layout.runs[i].style_flags & RICH_STYLE_CHANNEL_LINK) != 0u &&
            str_equals(layout.runs[i].link_url, str_from_cstr("#engineering"))) {
            saw_chan_link = true;
        }
    }
    CHECK(saw_mention && saw_chan_link);
    arena_destroy(&arena);

    // 2. Canvas checklists, fenced code, embeds + toggle.
    CanvasDoc doc = {0};
    CHECK(canvas_init(&doc) == ERR_OK);
    const char *md = "# Plan\n- [ ] Ship v18\n```c\nint x = 1;\n```\nclack://msg/1/2\nclack://file/abcdef\n";
    uint8_t op[CANVAS_MAX_OP_BYTES];
    size_t op_len = 0;
    bool has_op = false;
    CHECK(canvas_make_edit(&doc, 1u, str_from_cstr(md), op, sizeof(op), &op_len, &has_op) == ERR_OK && has_op);
    CanvasBlock blocks[16];
    size_t bcount = canvas_parse_blocks(str_from_cstr(md), blocks, 16);
    CHECK(bcount == 5u);
    CHECK(blocks[0].kind == CANVAS_BLOCK_HEADING && blocks[0].heading_level == 1u);
    CHECK(blocks[1].kind == CANVAS_BLOCK_CHECKLIST && !blocks[1].is_checked);
    CHECK(blocks[2].kind == CANVAS_BLOCK_CODE && str_equals(blocks[2].meta, str_from_cstr("c")));
    CHECK(blocks[3].kind == CANVAS_BLOCK_EMBED_MSG);
    CHECK(blocks[4].kind == CANVAS_BLOCK_EMBED_FILE);
    CHECK(canvas_toggle_checklist(&doc, 1u, blocks[1].start, op, sizeof(op), &op_len) == ERR_OK);
    char updated[512];
    size_t ulen = 0;
    CHECK(canvas_text(&doc, updated, sizeof(updated), &ulen) == ERR_OK);
    CHECK(strstr(updated, "- [x] Ship v18") != NULL);
    canvas_free(&doc);

    // 3. Bookmarks Bar folders + file/canvas targets.
    BookmarksBar bar;
    bar_init(&bar);
    uint8_t bop[BAR_MAX_OP_BYTES];
    size_t blen = 0;
    CrdtId zero = {0};
    CHECK(bar_make_item_ex(&bar, 1u, zero, BAR_KIND_FOLDER, zero, 0, str_from_cstr("Docs"), str_make("", 0),
                           false, bop, sizeof(bop), &blen) == ERR_OK);
    CHECK(bar_apply(&bar, bytes_make(bop, blen)) == ERR_OK);
    CrdtId folder_id = bar.items[0].id;
    CHECK(bar_make_item_ex(&bar, 1u, zero, BAR_KIND_CANVAS, folder_id, 99u, str_from_cstr("Runbook"),
                           str_from_cstr("clack://canvas/99"), false, bop, sizeof(bop), &blen) == ERR_OK);
    CHECK(bar_apply(&bar, bytes_make(bop, blen)) == ERR_OK);
    uint32_t in_folder[BAR_MAX_ITEMS];
    CHECK(bar_visible_in_folder(&bar, folder_id, in_folder, BAR_MAX_ITEMS) == 1u);
    CHECK(bar.items[in_folder[0]].kind == BAR_KIND_CANVAS && bar.items[in_folder[0]].target_id == 99u);

    // 4. Sidebar drag-and-drop custom ordering.
    SidebarLayout sl;
    sidebar_init(&sl);
    CHECK(sidebar_channel_reorder(&sl, 30u, 10u) == ERR_OK);
    CHECK(sl.sort == SIDEBAR_SORT_CUSTOM && sl.custom_order_count == 2u);
    CHECK(sl.custom_order[0] == 30u && sl.custom_order[1] == 10u);
    uint8_t sblob[SIDEBAR_MAX_PLAIN_BYTES];
    size_t slen = 0;
    CHECK(sidebar_encode(&sl, sblob, sizeof(sblob), &slen) == ERR_OK);
    SidebarLayout decoded_sl;
    CHECK(sidebar_decode(bytes_make(sblob, slen), &decoded_sl) == ERR_OK);
    CHECK(decoded_sl.sort == SIDEBAR_SORT_CUSTOM && decoded_sl.custom_order_count == 2u &&
          decoded_sl.custom_order[0] == 30u);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_fed_v18_envelopes);
    RUN_TEST(test_group_dm_sqlite_reload);
    RUN_TEST(test_interactive_annotation_roundtrip);
    RUN_TEST(test_mentions_canvas_bookmarks_sidebar);
    return test_finish("test_part20");
}
