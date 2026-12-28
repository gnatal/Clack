#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "db/db.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/dialogs/welcome.h"
#include "ui/components/navigation/server_key_banner.h"
#include "ui/components/settings/settings_modal.h"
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

static uint32_t g_clay_errors = 0;

static void on_clay_error(Clay_ErrorData error) {
    (void)error;
    g_clay_errors++;
}

static size_t collect_commands_text(Clay_RenderCommandArray commands, char *out, size_t cap) {
    out[0] = '\0';
    size_t used = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        if (cmd->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) {
            continue;
        }
        Clay_StringSlice line = cmd->renderData.text.stringContents;
        int n = snprintf(out + used, cap - used, "%.*s ", (int)line.length, line.chars);
        if (n < 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return used;
}

static void collect_welcome_text(const AppState *state, char *out, size_t cap) {
    static uint8_t frame_mem[65536];
    Arena frame = {.base = frame_mem, .capacity = sizeof(frame_mem), .max_capacity = sizeof(frame_mem)};
    Clay_SetLayoutDimensions((Clay_Dimensions){state->window_w, state->window_h});
    Clay_BeginLayout();
    welcome_layout(state, &frame);
    (void)collect_commands_text(Clay_EndLayout(), out, cap);
}

static void collect_account_settings_text(const AppState *state, char *out, size_t cap) {
    static uint8_t frame_mem[65536];
    Arena frame = {.base = frame_mem, .capacity = sizeof(frame_mem), .max_capacity = sizeof(frame_mem)};
    Clay_SetLayoutDimensions((Clay_Dimensions){1200.0f, 760.0f});
    Clay_BeginLayout();
    settings_modal_panel(state, &frame);
    (void)collect_commands_text(Clay_EndLayout(), out, cap);
}

static void check_no_keychain_notice_views(AppState *state) {
    char text[4096];
    state->config.use_keychain = false;
    const char *notice = app_auth_ephemeral_cache_notice(state);
    CHECK(notice != NULL);
    CHECK(strstr(notice, "--no-keychain") != NULL);
    CHECK(strstr(notice, "empty local cache") != NULL);

    state->window_w = 1200.0f;
    state->window_h = 760.0f;
    state->auth_mode = AUTH_MODE_SIGN_IN;
    collect_welcome_text(state, text, sizeof(text));
    CHECK(strstr(text, notice) != NULL);

    state->window_w = 800.0f;
    state->window_h = 600.0f;
    state->auth_mode = AUTH_MODE_REGISTER;
    collect_welcome_text(state, text, sizeof(text));
    CHECK(strstr(text, notice) != NULL);

    state->settings_tab = SETTINGS_TAB_ACCOUNT;
    collect_account_settings_text(state, text, sizeof(text));
    CHECK(strstr(text, notice) != NULL);

    state->config.use_keychain = true;
    const char *with_kc = app_auth_ephemeral_cache_notice(state);
    collect_welcome_text(state, text, sizeof(text));
    if (keychain_is_available()) {
        CHECK(with_kc == NULL);
        CHECK(strstr(text, "empty local cache") == NULL);
        collect_account_settings_text(state, text, sizeof(text));
        CHECK(strstr(text, "empty local cache") == NULL);
    } else {
        CHECK(with_kc != NULL);
        CHECK(strstr(with_kc, "--no-keychain") == NULL);
        CHECK(strstr(with_kc, "empty local cache") != NULL);
        CHECK(strstr(text, with_kc) != NULL);
        collect_account_settings_text(state, text, sizeof(text));
        CHECK(strstr(text, with_kc) != NULL);
    }
    CHECK(g_clay_errors == 0u);
}

static void test_no_keychain_notice_in_ui(SDL_Renderer *renderer) {
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    CHECK(memory != NULL && state != NULL);
    if (memory != NULL && state != NULL) {
        g_clay_errors = 0;
        Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                        (Clay_Dimensions){1200.0f, 760.0f},
                        (Clay_ErrorHandler){.errorHandlerFunction = on_clay_error});
        Clay_SetMeasureTextFunction(measure_fixed, NULL);
        CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
        i18n_set_active(NULL);
        snprintf(state->config.user_name, sizeof(state->config.user_name), "alice");
        snprintf(state->config.server_host, sizeof(state->config.server_host), "127.0.0.1");
        state->config.server_port = 7200u;
        check_no_keychain_notice_views(state);
        app_shutdown(state);
        Clay_SetCurrentContext(NULL);
    }
    free(state);
    free(memory);
}

static void test_no_keychain_starts_with_empty_cache(void) {
    char dir[TEST_TMP_PATH_BYTES] = {0};
    CHECK(test_tmp_make_dir("no-keychain", dir));
    AppState *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    if (state != NULL) {
        state->config.use_keychain = false;
        snprintf(state->config.user_name, sizeof(state->config.user_name), "alice");
        snprintf(state->config.server_host, sizeof(state->config.server_host), "127.0.0.1");
        state->config.server_port = 7200u;
        snprintf(state->config.db_path, sizeof(state->config.db_path), "%s/cache.db", dir);

        DbContext *db = NULL;
        CHECK(app_storage_open(state, &db) == ERR_OK && db != NULL);
        DbSession session = {0};
        snprintf(session.server, sizeof(session.server), "127.0.0.1:7200");
        snprintf(session.user_name, sizeof(session.user_name), "alice");
        session.user_id = 42u;
        CHECK(db_save_session(db, &session) == ERR_OK);
        db_close(&db);
        crypto_wipe(&state->db_key, sizeof(state->db_key));

        CHECK(app_storage_open(state, &db) == ERR_OK && db != NULL);
        DbSession reloaded = {0};
        CHECK(db_load_session(db, &reloaded) == ERR_NOT_FOUND);
        db_close(&db);
        crypto_wipe(&state->db_key, sizeof(state->db_key));
    }
    free(state);
    test_tmp_remove_dir(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_translated_refusal_survives_reset(renderer);
        test_key_change_is_explained_without_sign_in(renderer);
        test_no_keychain_notice_in_ui(renderer);
    }
    test_no_keychain_starts_with_empty_cache();
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("auth_refused");
}
