#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"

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

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_translated_refusal_survives_reset(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("auth_refused");
}
