#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "crypto/sender_keys.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/app/input/app_input_internal.h"
#include "ui/components/chat/key_change_notice.h"
#include "ui/components/settings/account_views.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"

#define DM_CHANNEL 42u
#define ALICE      1u
#define BOB        2u
#define TEAM_CHANNEL 50u
#define FIRST_EXTRA  10u
#define EXTRA_COUNT  4u

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool notice_has_text(const AppState *state, const char *needle) {
    static uint8_t memory[4096];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    char text[2048] = {0};
    size_t used = 0;
    Clay_BeginLayout();
    key_change_notice_layout(state, app_active_channel(state), KEY_NOTICE_IN_COMPOSER, &frame);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) {
            continue;
        }
        Clay_StringSlice line = command->renderData.text.stringContents;
        int n = snprintf(text + used, sizeof(text) - used, "%.*s ", (int)line.length, line.chars);
        if (n < 0 || (size_t)n >= sizeof(text) - used) {
            break;
        }
        used += (size_t)n;
    }
    return used > 0 && strstr(text, needle) != NULL;
}

static bool notice_is_shown(const AppState *state) {
    return notice_has_text(state, "");
}

static void set_user_key(AppState *state, uint64_t user_id) {
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    NetEvent evt = {.type = NET_EVT_IDENTITY_KEY};
    evt.data.identity_key.user_id = user_id;
    memcpy(evt.data.identity_key.ed25519_pk, identity.pub.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(evt.data.identity_key.x25519_pk, identity.pub.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(evt.data.identity_key.signature, identity.pub.signature, E2EE_SIG_BYTES);
    app_e2ee_on_identity_key(state, &evt);
}

static void set_alice_key(AppState *state) {
    set_user_key(state, ALICE);
}

static void open_dm(AppState *state) {
    DirChannel *channel = NULL;
    NetCredentials creds = {.user_name = "bob", .method = NET_AUTH_TOKEN};
    CHECK(transport_start(&creds, NULL, NULL, &state->transport) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_dm(&state->dir, DM_CHANNEL, ALICE, &channel) == ERR_OK);
    CHECK(e2ee_identity_generate(&state->e2ee.identity) == ERR_OK);
    state->e2ee.has_identity = true;
    state->self_user_id = BOB;
    state->active_channel_id = DM_CHANNEL;
    state->conn_status = CONN_STATUS_ONLINE;
    state->modal = MODAL_NONE;
}

static void check_send_keeps_draft_and_says_why(AppState *state) {
    CHECK(input_edit_insert(&state->input, str_from_cstr("hello")));
    app_send_input(state);
    CHECK(str_equals(input_edit_text(&state->input), str_from_cstr("hello")));
    CHECK(state->window.count == 0);
    CHECK(notice_is_shown(state));
}

static void check_dialogs_say_why(AppState *state) {
    CHECK(app_prod_set_forward_body(state, str_from_cstr("fwd")));
    state->modal = MODAL_FORWARD;
    state->modal_error[0] = '\0';
    app_prod_forward_to_channel(state, 0u);
    CHECK(state->modal == MODAL_FORWARD);
    CHECK(strcmp(state->modal_error, app_e2ee_key_change_warning()) == 0);

    app_prod_open_snippet_modal(state);
    CHECK(input_edit_insert(&state->modal_inputs[1], str_from_cstr("int x;")));
    app_prod_snippet_submit(state);
    CHECK(state->modal == MODAL_CREATE_SNIPPET);
    CHECK(strcmp(state->modal_error, app_e2ee_key_change_warning()) == 0);
    state->modal = MODAL_NONE;
}

static void check_accept_releases_queue(AppState *state) {
    AppOutboxItem item = {.client_nonce = 900u, .channel_id = DM_CHANNEL,
                          .msg_kind = (uint8_t)PROTO_MSG_POST, .body = "queued", .body_len = 6u};
    app_outbox_enqueue_local(state, &item);
    app_outbox_flush(state);
    CHECK(state->outbox_count == 1u);

    app_e2ee_trust_active_dm_peer(state);
    CHECK(state->outbox_count == 0);
    CHECK(!notice_is_shown(state));
    app_send_input(state);
    CHECK(input_edit_text(&state->input).len == 0);
}

static void open_team_channel(AppState *state) {
    DirChannel *channel = NULL;
    CHECK(dir_upsert_channel(&state->dir, TEAM_CHANNEL, str_from_cstr("team"), &channel) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, BOB, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_add_member(&state->dir, TEAM_CHANNEL, BOB) == ERR_OK);
    CHECK(dir_add_member(&state->dir, TEAM_CHANNEL, ALICE) == ERR_OK);
    state->active_channel_id = TEAM_CHANNEL;
}

static void add_extra_members(AppState *state) {
    for (uint64_t i = 0; i < EXTRA_COUNT; i++) {
        char name[16];
        snprintf(name, sizeof(name), "extra%u", (unsigned)i);
        CHECK(dir_upsert_user(&state->dir, FIRST_EXTRA + i, str_from_cstr(name), PROTO_PRESENCE_ONLINE) == ERR_OK);
        CHECK(dir_add_member(&state->dir, TEAM_CHANNEL, FIRST_EXTRA + i) == ERR_OK);
    }
}

static void click_dismiss(AppState *state, KeyNoticePlace place) {
    UiHit hit = ui_hit_for_element(CLAY_IDI(KEY_NOTICE_DISMISS_ID, (uint32_t)place));
    CHECK(hit.kind == UI_HIT_KEY_NOTICE_DISMISS);
    app_handle_click(state, &hit);
}

static void add_keyless_member(AppState *state, uint64_t user_id, const char *name) {
    CHECK(dir_upsert_user(&state->dir, user_id, str_from_cstr(name), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_add_member(&state->dir, TEAM_CHANNEL, user_id) == ERR_OK);
}

static void forward_to_team(AppState *state) {
    app_prod_forward_to_channel(state, (uint32_t)dir_channel_index(&state->dir, TEAM_CHANNEL));
}

static void open_forward_dialog(AppState *state) {
    CHECK(app_prod_set_forward_body(state, str_from_cstr("fwd")));
    state->prod.b->forward_confirm_channel_id = 0;
    state->modal = MODAL_FORWARD;
}

static void check_forward_asks_first(AppState *state) {
    add_keyless_member(state, 20u, "carol");
    open_forward_dialog(state);
    forward_to_team(state);
    CHECK(state->modal == MODAL_FORWARD);
    CHECK(state->prod.b->forward_confirm_channel_id == TEAM_CHANNEL);
    app_prod_forward_to_channel(state, (uint32_t)dir_channel_index(&state->dir, DM_CHANNEL));
    CHECK(state->modal == MODAL_NONE);

    open_forward_dialog(state);
    forward_to_team(state);
    CHECK(state->modal == MODAL_FORWARD);
    forward_to_team(state);
    CHECK(state->modal == MODAL_NONE);
}

static void check_dismissal(AppState *state) {
    CHECK(notice_has_text(state, "carol"));
    click_dismiss(state, KEY_NOTICE_IN_COMPOSER);
    CHECK(!notice_is_shown(state));
    open_forward_dialog(state);
    forward_to_team(state);
    CHECK(state->modal == MODAL_NONE);

    add_keyless_member(state, 21u, "dave");
    CHECK(notice_has_text(state, "here: dave."));
    state->thread.channel_id = TEAM_CHANNEL;
    click_dismiss(state, KEY_NOTICE_IN_THREAD);
    state->thread.channel_id = 0;
    CHECK(!notice_is_shown(state));

    set_alice_key(state);
    CHECK(notice_has_text(state, "alice. Their encryption key changed."));
    click_dismiss(state, KEY_NOTICE_IN_COMPOSER);
    CHECK(notice_is_shown(state));
}

static void check_group_names_unreachable_members(AppState *state) {
    i18n_set_active(NULL);
    open_team_channel(state);
    CHECK(!notice_is_shown(state));

    set_alice_key(state);
    CHECK(notice_has_text(state, "alice. Their encryption key changed."));
    CHECK(input_edit_insert(&state->input, str_from_cstr("hello team")));
    app_send_input(state);
    CHECK(input_edit_text(&state->input).len == 0);
    CHECK(dir_trust_e2ee_key(&state->dir, ALICE) == ERR_OK);
    CHECK(!notice_is_shown(state));

    add_extra_members(state);
    CHECK(notice_has_text(state, "extra0, extra1, extra2 and 1 more. They have no encryption key yet."));
    dir_find_channel(&state->dir, TEAM_CHANNEL)->is_archived = true;
    CHECK(!notice_is_shown(state));
    dir_find_channel(&state->dir, TEAM_CHANNEL)->is_archived = false;

    dir_find_user(&state->dir, FIRST_EXTRA)->is_bot = true;
    dir_find_user(&state->dir, FIRST_EXTRA + 1u)->is_deactivated = true;
    set_user_key(state, FIRST_EXTRA + 2u);
    CHECK(notice_has_text(state, "here: extra3. They have no encryption key yet."));
    set_user_key(state, FIRST_EXTRA + 3u);
    CHECK(!notice_is_shown(state));
}

static void test_blocked_send_is_explained(SDL_Renderer *renderer) {
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    CHECK(memory != NULL && state != NULL);
    if (memory != NULL && state != NULL) {
        Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                        (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
        Clay_SetMeasureTextFunction(measure_fixed, NULL);
        CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
        open_dm(state);
        set_alice_key(state);
        CHECK(!notice_is_shown(state));
        set_alice_key(state);
        check_send_keeps_draft_and_says_why(state);
        check_dialogs_say_why(state);
        check_accept_releases_queue(state);
        check_group_names_unreachable_members(state);
        check_forward_asks_first(state);
        check_dismissal(state);
        app_shutdown(state);
        Clay_SetCurrentContext(NULL);
    }
    free(state);
    free(memory);
}

static void deliver_identity_key(AppState *state, uint64_t user_id, const E2eePublicBundle *pub) {
    NetEvent evt = {.type = NET_EVT_IDENTITY_KEY};
    evt.data.identity_key.user_id = user_id;
    memcpy(evt.data.identity_key.ed25519_pk, pub->ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(evt.data.identity_key.x25519_pk, pub->x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(evt.data.identity_key.signature, pub->signature, E2EE_SIG_BYTES);
    app_e2ee_on_identity_key(state, &evt);
}

static void deliver_sender_key(AppState *state, uint64_t channel_id, uint64_t sender_id,
                               const E2eeIdentity *sender_id_key, const SkChain *chain) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    CHECK(sk_dist_seal(sender_id_key, sender_id, &state->e2ee.identity.pub, state->self_user_id,
                       channel_id, chain, sealed, sizeof(sealed), &sealed_len) == ERR_OK);
    NetEvent evt = {.type = NET_EVT_SENDER_KEY};
    evt.data.sender_key.channel_id = channel_id;
    evt.data.sender_key.sender_id = sender_id;
    evt.data.sender_key.epoch = chain->epoch;
    evt.data.sender_key.ciphertext = sealed;
    evt.data.sender_key.ciphertext_len = sealed_len;
    app_group_on_sender_key(state, &evt);
}

static void deliver_group_msg(AppState *state, uint64_t channel_id, uint64_t author_id,
                              uint64_t msg_id, E2eeMsgKind kind, uint64_t target_id,
                              const E2eeIdentity *author_key, SkChain *chain, const char *text) {
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t inner_len = 0;
    size_t env_len = 0;
    E2eePayloadInput in = {.kind = kind, .target_message_id = target_id, .text = str_from_cstr(text)};
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(sk_group_seal_v2(author_key, chain, channel_id, author_id, msg_id, 2000, kind, target_id,
                           bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    NetEvent evt = {.type = NET_EVT_E2EE_MESSAGE};
    evt.data.e2ee_message.message_id = msg_id;
    evt.data.e2ee_message.channel_id = channel_id;
    evt.data.e2ee_message.author_id = author_id;
    evt.data.e2ee_message.sent_at_ms = 2000;
    evt.data.e2ee_message.msg_kind = (ProtoMsgKind)kind;
    evt.data.e2ee_message.target_message_id = target_id;
    evt.data.e2ee_message.ciphertext = env;
    evt.data.e2ee_message.ciphertext_len = env_len;
    app_e2ee_on_message(state, &evt);
}

static void deliver_dm_msg(AppState *state, uint64_t channel_id, uint64_t author_id,
                           uint64_t msg_id, E2eeMsgKind kind, uint64_t target_id,
                           const E2eeIdentity *author_key, const char *text) {
    uint8_t dm_key[E2EE_KEY_BYTES];
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    uint8_t env[E2EE_MAX_ENVELOPE_BYTES];
    size_t inner_len = 0;
    size_t env_len = 0;
    E2eePayloadInput in = {.kind = kind, .target_message_id = target_id, .text = str_from_cstr(text)};
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(e2ee_derive_dm_key(author_key, author_id, &state->e2ee.identity.pub, state->self_user_id,
                             channel_id, dm_key) == ERR_OK);
    CHECK(e2ee_dm_seal_v2(author_key, dm_key, channel_id, author_id, msg_id, 3000, kind, target_id,
                          bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    NetEvent evt = {.type = NET_EVT_E2EE_MESSAGE};
    evt.data.e2ee_message.message_id = msg_id;
    evt.data.e2ee_message.channel_id = channel_id;
    evt.data.e2ee_message.author_id = author_id;
    evt.data.e2ee_message.sent_at_ms = 3000;
    evt.data.e2ee_message.msg_kind = (ProtoMsgKind)kind;
    evt.data.e2ee_message.target_message_id = target_id;
    evt.data.e2ee_message.ciphertext = env;
    evt.data.e2ee_message.ciphertext_len = env_len;
    app_e2ee_on_message(state, &evt);
}

typedef struct {
    uint32_t count;
    uint64_t ids[16];
    char bodies[16][128];
} CollectedMsgs;

static void collect_db_msg(const DbMessage *msg, void *userdata) {
    CollectedMsgs *out = userdata;
    if (out->count >= 16u) {
        return;
    }
    out->ids[out->count] = msg->id;
    snprintf(out->bodies[out->count], sizeof(out->bodies[out->count]), "%.*s",
             (int)msg->body.len, msg->body.ptr);
    out->count++;
}

static void count_hit(const DbMessage *msg, void *userdata) {
    (void)msg;
    (*(int *)userdata)++;
}

static void remove_db_files(const char *path) {
    char extra[128];
    unlink(path);
    snprintf(extra, sizeof(extra), "%s-wal", path);
    unlink(extra);
    snprintf(extra, sizeof(extra), "%s-shm", path);
    unlink(extra);
}

static void test_late_accept_unlocks_group_and_dm(SDL_Renderer *renderer) {
    char db_path[] = "clack_late_accept_XXXXXX";
    int fd = mkstemp(db_path);
    CHECK(fd >= 0);
    close(fd);

    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *bob = calloc(1, sizeof(*bob));
    AppConfig config = {0};
    CHECK(memory != NULL && bob != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(app_init(bob, &config, renderer, NULL, NULL) == ERR_OK);
    open_dm(bob);
    open_team_channel(bob);

    DbContext *db = NULL;
    CHECK(db_open(db_path, &db) == ERR_OK);
    CHECK(db_upsert_user(db, ALICE, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, BOB, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(db, TEAM_CHANNEL, str_from_cstr("team")) == ERR_OK);
    CHECK(db_upsert_dm(db, DM_CHANNEL, ALICE) == ERR_OK);
    CHECK(store_start(&db, NULL, NULL, &bob->store) == ERR_OK);

    E2eeIdentity alice_old = {0};
    E2eeIdentity alice_new = {0};
    CHECK(e2ee_identity_generate(&alice_old) == ERR_OK);
    CHECK(e2ee_identity_generate(&alice_new) == ERR_OK);
    deliver_identity_key(bob, ALICE, &alice_old.pub);
    deliver_identity_key(bob, ALICE, &alice_new.pub);
    CHECK(dir_find_user(&bob->dir, ALICE)->e2ee_key_changed);

    SkChain alice_chain = {0};
    CHECK(sk_chain_generate(&alice_chain) == ERR_OK);
    deliver_sender_key(bob, TEAM_CHANNEL, ALICE, &alice_new, &alice_chain);
    CHECK(bob->group.pending_key_count == 1u);
    CHECK(bob->group.receiver_count == 0u);

    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 100u, E2EE_MSG_POST, 0u, &alice_new, &alice_chain,
                      "hello after rotation");
    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 101u, E2EE_MSG_POST, 0u, &alice_new, &alice_chain,
                      "second draft");
    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 102u, E2EE_MSG_EDIT, 101u, &alice_new, &alice_chain,
                      "second edited");
    deliver_dm_msg(bob, DM_CHANNEL, ALICE, 200u, E2EE_MSG_POST, 0u, &alice_new, "dm while locked");
    deliver_dm_msg(bob, DM_CHANNEL, ALICE, 201u, E2EE_MSG_EDIT, 200u, &alice_new, "dm edited");

    CHECK(bob->window.count == 2u);
    CHECK(strstr(mw_msg_body(&bob->window, &bob->window.items[0]).ptr, "locked") != NULL);
    CHECK(bob->e2ee.pending_msg_count == 5u);

    const DirUser *alice_dir = dir_find_user(&bob->dir, ALICE);
    uint32_t alice_idx = (uint32_t)(alice_dir - bob->dir.users);
    UiHit trust_hit = ui_hit_for_element(CLAY_IDI(KEY_NOTICE_TRUST_KEY_ID, alice_idx));
    CHECK(trust_hit.kind == UI_HIT_E2EE_TRUST_KEY && trust_hit.index == alice_idx + 1u);
    app_handle_click(bob, &trust_hit);

    CHECK(!dir_find_user(&bob->dir, ALICE)->e2ee_key_changed);
    CHECK(bob->group.pending_key_count == 0u);
    CHECK(bob->group.receiver_count == 1u);
    CHECK(bob->e2ee.pending_msg_count == 0u);
    CHECK(str_equals(mw_msg_body(&bob->window, &bob->window.items[0]), str_from_cstr("hello after rotation")));
    CHECK(str_equals(mw_msg_body(&bob->window, &bob->window.items[1]), str_from_cstr("second edited")));

    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 103u, E2EE_MSG_POST, 0u, &alice_new, &alice_chain,
                      "third after accept");
    CHECK(bob->window.count == 3u);
    CHECK(str_equals(mw_msg_body(&bob->window, &bob->window.items[2]), str_from_cstr("third after accept")));

    E2eeIdentity alice_third = {0};
    CHECK(e2ee_identity_generate(&alice_third) == ERR_OK);
    deliver_identity_key(bob, ALICE, &alice_third.pub);
    CHECK(dir_find_user(&bob->dir, ALICE)->e2ee_key_changed);
    bob->notify.card_user_id = ALICE;
    UiHit profile_trust = ui_hit_for_element(
        CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_PROFILE_TRUST_KEY, 0)));
    CHECK(profile_trust.kind == UI_HIT_ACCOUNT_ACTION);
    app_handle_click(bob, &profile_trust);
    CHECK(!dir_find_user(&bob->dir, ALICE)->e2ee_key_changed);

    app_shutdown(bob);
    Clay_SetCurrentContext(NULL);
    free(bob);
    free(memory);

    CHECK(db_open(db_path, &db) == ERR_OK);
    CollectedMsgs team_rows = {0};
    CHECK(db_load_page(db, TEAM_CHANNEL, DB_PAGE_LATEST, 0, 10, collect_db_msg, &team_rows) == ERR_OK);
    CHECK(team_rows.count == 3u);
    CHECK(strcmp(team_rows.bodies[0], "hello after rotation") == 0);
    CHECK(strcmp(team_rows.bodies[1], "second edited") == 0);
    CHECK(strcmp(team_rows.bodies[2], "third after accept") == 0);

    CollectedMsgs dm_rows = {0};
    CHECK(db_load_page(db, DM_CHANNEL, DB_PAGE_LATEST, 0, 10, collect_db_msg, &dm_rows) == ERR_OK);
    CHECK(dm_rows.count == 1u && strcmp(dm_rows.bodies[0], "dm edited") == 0);

    int hits = 0;
    CHECK(db_search_messages(db, str_from_cstr("rotation"), 10, count_hit, &hits) == ERR_OK && hits == 1);
    db_close(&db);
    remove_db_files(db_path);
}

static void test_sender_retires_own_chain_when_peer_key_changes(SDL_Renderer *renderer) {
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *alice = calloc(1, sizeof(*alice));
    AppConfig config = {0};
    CHECK(memory != NULL && alice != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(app_init(alice, &config, renderer, NULL, NULL) == ERR_OK);

    DirChannel *team = NULL;
    NetCredentials creds = {.user_name = "alice", .method = NET_AUTH_TOKEN};
    CHECK(transport_start(&creds, NULL, NULL, &alice->transport) == ERR_OK);
    CHECK(dir_upsert_user(&alice->dir, ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&alice->dir, BOB, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_channel(&alice->dir, TEAM_CHANNEL, str_from_cstr("team"), &team) == ERR_OK);
    CHECK(dir_add_member(&alice->dir, TEAM_CHANNEL, ALICE) == ERR_OK);
    CHECK(dir_add_member(&alice->dir, TEAM_CHANNEL, BOB) == ERR_OK);
    CHECK(e2ee_identity_generate(&alice->e2ee.identity) == ERR_OK);
    alice->e2ee.has_identity = true;
    alice->self_user_id = ALICE;
    alice->active_channel_id = TEAM_CHANNEL;
    alice->conn_status = CONN_STATUS_ONLINE;

    E2eeIdentity bob_old = {0};
    E2eeIdentity bob_new = {0};
    CHECK(e2ee_identity_generate(&bob_old) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob_new) == ERR_OK);
    deliver_identity_key(alice, BOB, &bob_old.pub);

    CHECK(app_group_send_text(alice, team, 1u, str_from_cstr("before change")) == ERR_OK);
    uint32_t old_epoch = alice->group.own[0].chain.epoch;
    CHECK(old_epoch != 0u && alice->group.own[0].recipient_count == 2u);

    deliver_identity_key(alice, BOB, &bob_new.pub);
    CHECK(dir_find_user(&alice->dir, BOB)->e2ee_key_changed);
    CHECK(alice->group.own[0].chain.epoch == 0u);
    CHECK(alice->group.own[0].recipient_count == 0u);

    CHECK(app_group_send_text(alice, team, 2u, str_from_cstr("while untrusted")) == ERR_OK);
    uint32_t mid_epoch = alice->group.own[0].chain.epoch;
    CHECK(mid_epoch != 0u && alice->group.own[0].recipient_count == 1u);

    app_e2ee_trust_peer(alice, BOB);
    CHECK(!dir_find_user(&alice->dir, BOB)->e2ee_key_changed);
    CHECK(app_group_send_text(alice, team, 3u, str_from_cstr("after trust")) == ERR_OK);
    CHECK(alice->group.own[0].recipient_count == 2u);

    app_shutdown(alice);
    Clay_SetCurrentContext(NULL);
    free(alice);
    free(memory);
}

static void test_restart_resync_recovers_locked_history(SDL_Renderer *renderer) {
    char db_path[] = "clack_restart_resync_XXXXXX";
    int fd = mkstemp(db_path);
    CHECK(fd >= 0);
    close(fd);

    E2eeIdentity alice_old = {0};
    E2eeIdentity alice_new = {0};
    E2eeIdentity bob_id = {0};
    CHECK(e2ee_identity_generate(&alice_old) == ERR_OK);
    CHECK(e2ee_identity_generate(&alice_new) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob_id) == ERR_OK);

    SkChain old_chain = {0};
    SkChain new_chain = {0};
    CHECK(sk_chain_generate(&old_chain) == ERR_OK);
    CHECK(sk_chain_generate(&new_chain) == ERR_OK);
    SkChain new_chain_sender = new_chain;

    DbContext *db = NULL;
    CHECK(db_open(db_path, &db) == ERR_OK);
    CHECK(db_upsert_user(db, ALICE, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, BOB, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(db, TEAM_CHANNEL, str_from_cstr("team")) == ERR_OK);
    CHECK(db_insert_member(db, TEAM_CHANNEL, ALICE) == ERR_OK);
    CHECK(db_insert_member(db, TEAM_CHANNEL, BOB) == ERR_OK);
    DbMessage m_old = {.id = 50u, .channel_id = TEAM_CHANNEL, .author_id = ALICE,
                       .body = str_from_cstr("before change"), .sent_at_ms = 1000};
    DbMessage m_locked = {.id = 100u, .channel_id = TEAM_CHANNEL, .author_id = ALICE,
                          .body = str_from_cstr("[E2EE message locked: sender's identity key changed]"),
                          .sent_at_ms = 2000};
    CHECK(db_insert_message(db, &m_old, 0, NULL) == ERR_OK);
    CHECK(db_insert_message(db, &m_locked, 0, NULL) == ERR_OK);

    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *bob = calloc(1, sizeof(*bob));
    AppConfig config = {0};
    CHECK(memory != NULL && bob != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(app_init(bob, &config, renderer, NULL, NULL) == ERR_OK);
    open_dm(bob);
    open_team_channel(bob);
    bob->e2ee.identity = bob_id;
    CHECK(store_start(&db, NULL, NULL, &bob->store) == ERR_OK);

    DirChannel *team = dir_find_channel(&bob->dir, TEAM_CHANNEL);
    team->last_message_id = 100u;
    CHECK(dir_restore_e2ee_key(&bob->dir, ALICE, true, &alice_new.pub, true,
                               alice_old.pub.ed25519_pk, true) == ERR_OK);
    dir_find_user(&bob->dir, ALICE)->e2ee_needs_resync = true;

    ChatMessageInput ui_old = {.id = 50u, .author_id = ALICE, .author = str_from_cstr("alice"),
                               .body = str_from_cstr("before change"), .sent_at_ms = 1000};
    ChatMessageInput ui_locked = {.id = 100u, .author_id = ALICE, .author = str_from_cstr("alice"),
                                  .body = str_from_cstr("[E2EE message locked: sender's identity key changed]"),
                                  .sent_at_ms = 2000};
    CHECK(mw_insert(&bob->window, &ui_old, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(mw_insert(&bob->window, &ui_locked, MW_TRIM_OLDEST) == MW_INSERTED);

    deliver_sender_key(bob, TEAM_CHANNEL, ALICE, &alice_new, &new_chain);
    CHECK(bob->group.pending_key_count == 1u);

    app_e2ee_trust_peer(bob, ALICE);
    CHECK(team->resync_author_id == ALICE && team->resync_upto_id == 100u);
    CHECK(bob->group.pending_key_count == 0u && bob->group.receiver_count == 1u);

    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 50u, E2EE_MSG_POST, 0u, &alice_old, &old_chain,
                      "before change");
    deliver_group_msg(bob, TEAM_CHANNEL, ALICE, 100u, E2EE_MSG_POST, 0u, &alice_new, &new_chain_sender,
                      "recovered after restart");
    CHECK(str_equals(mw_msg_body(&bob->window, &bob->window.items[0]), str_from_cstr("before change")));
    CHECK(str_equals(mw_msg_body(&bob->window, &bob->window.items[1]), str_from_cstr("recovered after restart")));

    app_shutdown(bob);
    Clay_SetCurrentContext(NULL);
    free(bob);
    free(memory);

    CHECK(db_open(db_path, &db) == ERR_OK);
    CollectedMsgs rows = {0};
    CHECK(db_load_page(db, TEAM_CHANNEL, DB_PAGE_LATEST, 0, 10, collect_db_msg, &rows) == ERR_OK);
    CHECK(rows.count == 2u);
    CHECK(strcmp(rows.bodies[0], "before change") == 0);
    CHECK(strcmp(rows.bodies[1], "recovered after restart") == 0);
    db_close(&db);
    remove_db_files(db_path);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_blocked_send_is_explained(renderer);
        test_late_accept_unlocks_group_and_dm(renderer);
        test_sender_retires_own_chain_when_peer_key_changes(renderer);
        test_restart_resync_recovers_locked_history(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("key_change");
}
