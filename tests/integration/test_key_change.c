#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/app/input/app_input_internal.h"
#include "ui/components/chat/key_change_notice.h"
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
    snprintf(state->prod.b->forward_body, sizeof(state->prod.b->forward_body), "fwd");
    state->prod.b->forward_body_len = 3u;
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
    snprintf(state->prod.b->forward_body, sizeof(state->prod.b->forward_body), "fwd");
    state->prod.b->forward_body_len = 3u;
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

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_blocked_send_is_explained(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("key_change");
}
