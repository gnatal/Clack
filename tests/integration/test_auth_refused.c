#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/navigation/server_key_banner.h"
#include "ui/render/clay_util.h"

#define REFUSAL_CATALOG                                                                  \
    "{\"_meta\":{\"language\":\"pt-BR\",\"direction\":\"ltr\"},"                         \
    "\"messages\":{\"Wrong user name or password.\":\"Nome ou senha incorretos.\"}}"

static void test_translated_refusal_survives_reset(SDL_Renderer *renderer) {
    AppState *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    if (state == NULL) {
        return;
    }
    AppConfig config = {0};
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);

    I18nCatalog *catalog = NULL;
    CHECK(i18n_catalog_parse(str_from_cstr(REFUSAL_CATALOG), &catalog) == ERR_OK);
    i18n_set_active(catalog);

    snprintf(state->config.db_path, sizeof(state->config.db_path), "clack_auth_refused_missing.db");
    state->has_account = true;
    state->account.last_method = NET_AUTH_LOGIN;
    state->conn_status = CONN_STATUS_AUTHENTICATING;
    CHECK(state->modal == MODAL_SIGN_IN);

    CHECK(app_auth_on_server_error(state, ERR_AUTH_FAILED));
    CHECK(!state->has_account);
    CHECK(state->modal == MODAL_SIGN_IN);
    CHECK(state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(state->modal_error, "Nome ou senha incorretos.") == 0);

    app_shutdown(state);
    i18n_set_active(NULL);
    free(state);
}

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool banner_is_shown(const AppState *state) {
    Clay_BeginLayout();
    server_key_banner_layout(state);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        if (Clay_RenderCommandArray_Get(&commands, i)->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            return true;
        }
    }
    return false;
}

static void check_key_change_is_explained(AppState *state) {
    snprintf(state->config.user_name, sizeof(state->config.user_name), "alice");
    snprintf(state->config.server_host, sizeof(state->config.server_host), "127.0.0.1");
    state->config.server_port = 1;
    state->modal = MODAL_NONE;
    state->conn_status = CONN_STATUS_AUTHENTICATING;
    CHECK(!banner_is_shown(state));

    NetEvent evt = {.type = NET_EVT_DISCONNECTED};
    evt.data.disconnected.reason = ERR_NET;
    app_auth_on_disconnected(state, &evt);
    CHECK(!banner_is_shown(state));

    evt.data.disconnected.reason = ERR_IDENTITY_CHANGED;
    app_auth_on_disconnected(state, &evt);
    CHECK(state->conn_status == CONN_STATUS_REFUSED);
    CHECK(state->needs_redraw);
    CHECK(banner_is_shown(state));

    state->modal = MODAL_SIGN_IN;
    app_auth_on_disconnected(state, &evt);
    CHECK(strcmp(state->modal_error, app_auth_hub_key_warning()) == 0);

    NetCredentials creds = {.method = NET_AUTH_TOKEN};
    CHECK(app_auth_start(state, &creds) == ERR_OK);
    CHECK(!banner_is_shown(state));
}

static void test_key_change_is_explained_without_sign_in(SDL_Renderer *renderer) {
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
        check_key_change_is_explained(state);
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
        test_translated_refusal_survives_reset(renderer);
        test_key_change_is_explained_without_sign_in(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("auth_refused");
}
