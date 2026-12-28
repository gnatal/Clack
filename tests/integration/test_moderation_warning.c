#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/navigation/moderation_banner.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"

#define ADMIN_ID     1u
#define MEMBER_ID    2u
#define CH_GENERAL   10u
#define CH_RANDOM    11u
#define CH_GONE      99u
#define MSG_REPORTED 500u

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool banner_collect_text(const AppState *state, char *out, size_t cap) {
    static uint8_t memory[8192];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    out[0] = '\0';
    size_t used = 0;
    Clay_BeginLayout();
    moderation_banner_layout(state, &frame);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) {
            continue;
        }
        Clay_StringSlice line = command->renderData.text.stringContents;
        int n = snprintf(out + used, cap - used, "%.*s ", (int)line.length, line.chars);
        if (n < 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return used > 0;
}

static void deliver_warning(AppState *state, uint64_t channel_id, uint64_t message_id, uint64_t by_user_id,
                            const char *note) {
    NetEvent evt = {.type = NET_EVT_MODERATION};
    evt.data.moderation.kind = PROTO_MODERATION_WARNING;
    evt.data.moderation.channel_id = channel_id;
    evt.data.moderation.message_id = message_id;
    evt.data.moderation.by_user_id = by_user_id;
    snprintf(evt.data.moderation.note, sizeof(evt.data.moderation.note), "%s", note);
    app_admin_on_net_event(state, &evt);
}

static void click_warning_action(AppState *state, AdminAction action) {
    Clay_ElementId id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(action, 0));
    UiHit hit = ui_hit_for_element(id);
    CHECK(hit.kind == UI_HIT_ADMIN_ACTION);
    CHECK((hit.index >> 16) == (uint32_t)action);
    app_handle_click(state, &hit);
}

static void seed_directory(AppState *state) {
    DirChannel *ch = NULL;
    CHECK(dir_upsert_user(&state->dir, ADMIN_ID, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&state->dir, MEMBER_ID, str_from_cstr("carol"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_GENERAL, str_from_cstr("general"), &ch) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_RANDOM, str_from_cstr("random"), &ch) == ERR_OK);
    state->self_user_id = MEMBER_ID;
    state->active_channel_id = CH_RANDOM;
    state->conn_status = CONN_STATUS_ONLINE;
    state->modal = MODAL_NONE;
}

static void remove_db_files(const char *path) {
    char side[512];
    unlink(path);
    snprintf(side, sizeof(side), "%s-wal", path);
    unlink(side);
    snprintf(side, sizeof(side), "%s-shm", path);
    unlink(side);
}

static void test_banner_shows_jumps_and_dismisses(SDL_Renderer *renderer) {
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    CHECK(memory != NULL && state != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){900.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
    i18n_set_active(NULL);
    seed_directory(state);

    char text[2048];
    CHECK(!banner_collect_text(state, text, sizeof(text)));
    CHECK(state->admin == NULL);

    deliver_warning(state, CH_GENERAL, MSG_REPORTED, ADMIN_ID, "Please keep \xe2\x80\xaeit civil");
    CHECK(state->admin == NULL);
    CHECK(app_admin_warning_count(state) == 1u);
    CHECK(banner_collect_text(state, text, sizeof(text)));
    CHECK(strstr(text, "alice") != NULL);
    CHECK(strstr(text, "#general") != NULL);
    CHECK(strstr(text, "Please keep it civil") != NULL);
    CHECK(strstr(text, "\xe2\x80\xae") == NULL);
    CHECK(strstr(text, "View message") != NULL);
    CHECK(strstr(text, "Dismiss") != NULL);

    deliver_warning(state, CH_RANDOM, 600u, ADMIN_ID, "");
    CHECK(app_admin_warning_count(state) == 2u);
    CHECK(banner_collect_text(state, text, sizeof(text)));
    CHECK(strstr(text, "(1 more)") != NULL);

    state->notify.is_activity_open = true;
    click_warning_action(state, ADM_ACT_WARNING_VIEW);
    CHECK(state->active_channel_id == CH_GENERAL);
    CHECK(!state->notify.is_activity_open);
    CHECK(app_admin_warning_count(state) == 2u);

    click_warning_action(state, ADM_ACT_WARNING_DISMISS);
    CHECK(app_admin_warning_count(state) == 1u);
    CHECK(banner_collect_text(state, text, sizeof(text)));
    CHECK(strstr(text, "#random") != NULL);
    CHECK(strstr(text, "about your message") != NULL);
    CHECK(strstr(text, "(1 more)") == NULL);

    click_warning_action(state, ADM_ACT_WARNING_DISMISS);
    CHECK(app_admin_warning_count(state) == 0u);
    CHECK(!banner_collect_text(state, text, sizeof(text)));

    deliver_warning(state, CH_GONE, 0u, 0u, "Check the workspace rules");
    CHECK(banner_collect_text(state, text, sizeof(text)));
    CHECK(strstr(text, "an admin") != NULL);
    CHECK(strstr(text, "Check the workspace rules") != NULL);
    CHECK(strstr(text, "View message") == NULL);
    CHECK(strstr(text, "Dismiss") != NULL);

    for (uint32_t i = 0; i < 20u; i++) {
        deliver_warning(state, CH_GENERAL, 700u + i, ADMIN_ID, "burst");
    }
    CHECK(app_admin_warning_count(state) == APP_MOD_WARNINGS_MAX);

    app_shutdown(state);
    Clay_SetCurrentContext(NULL);
    free(state);
    free(memory);
}

static void test_warning_persists_across_restart_until_dismissed(SDL_Renderer *renderer) {
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "/tmp/clack-test-modwarn-%ld.db", (long)getpid());
    remove_db_files(db_path);

    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    CHECK(memory != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){900.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);

    DbContext *db = NULL;
    CHECK(db_open(db_path, &db) == ERR_OK);
    AppState *first = calloc(1, sizeof(*first));
    AppConfig config = {0};
    CHECK(first != NULL && app_init(first, &config, renderer, NULL, NULL) == ERR_OK);
    seed_directory(first);
    CHECK(store_start(&db, NULL, NULL, &first->store) == ERR_OK);
    deliver_warning(first, CH_GENERAL, MSG_REPORTED, ADMIN_ID, "Read the channel topic");
    app_shutdown(first);
    free(first);

    CHECK(db_open(db_path, &db) == ERR_OK);
    AppState *second = calloc(1, sizeof(*second));
    CHECK(second != NULL && app_init(second, &config, renderer, NULL, NULL) == ERR_OK);
    i18n_set_active(NULL);
    seed_directory(second);
    CHECK(db_load_moderation_warnings(db, DB_MAX_MOD_WARNINGS, app_admin_on_stored_warning, second) == ERR_OK);
    CHECK(store_start(&db, NULL, NULL, &second->store) == ERR_OK);

    char text[2048];
    CHECK(app_admin_warning_count(second) == 1u);
    CHECK(banner_collect_text(second, text, sizeof(text)));
    CHECK(strstr(text, "Read the channel topic") != NULL);

    click_warning_action(second, ADM_ACT_WARNING_DISMISS);
    CHECK(app_admin_warning_count(second) == 0u);
    app_shutdown(second);
    free(second);

    CHECK(db_open(db_path, &db) == ERR_OK);
    AppState *third = calloc(1, sizeof(*third));
    CHECK(third != NULL && app_init(third, &config, renderer, NULL, NULL) == ERR_OK);
    CHECK(db_load_moderation_warnings(db, DB_MAX_MOD_WARNINGS, app_admin_on_stored_warning, third) == ERR_OK);
    CHECK(app_admin_warning_count(third) == 0u);
    db_close(&db);
    app_shutdown(third);
    free(third);

    Clay_SetCurrentContext(NULL);
    free(memory);
    remove_db_files(db_path);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_banner_shows_jumps_and_dismisses(renderer);
        test_warning_persists_across_restart_until_dismissed(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("moderation_warning");
}
