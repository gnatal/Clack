#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/app/input/app_input_internal.h"
#include "ui/components/chat/key_change_notice.h"
#include "ui/render/clay_util.h"

#define DM_CHANNEL 42u
#define ALICE      1u
#define BOB        2u

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool notice_is_shown(const AppState *state) {
    Clay_BeginLayout();
    key_change_notice_layout(state, app_active_channel(state));
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        if (Clay_RenderCommandArray_Get(&commands, i)->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            return true;
        }
    }
    return false;
}

static void set_alice_key(AppState *state) {
    E2eeIdentity alice = {0};
    CHECK(e2ee_identity_generate(&alice) == ERR_OK);
    NetEvent evt = {.type = NET_EVT_IDENTITY_KEY};
    evt.data.identity_key.user_id = ALICE;
    memcpy(evt.data.identity_key.ed25519_pk, alice.pub.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(evt.data.identity_key.x25519_pk, alice.pub.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(evt.data.identity_key.signature, alice.pub.signature, E2EE_SIG_BYTES);
    app_e2ee_on_identity_key(state, &evt);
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
