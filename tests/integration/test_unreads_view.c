#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "crypto/crypto.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/navigation/sidebar.h"
#include "ui/components/panels/unreads_view.h"
#include "ui/render/clay_util.h"
#include "ui/platform/a11y.h"

#define ALICE   1u
#define BOB     2u
#define DM      42u
#define CHANNEL 43u

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static void click(AppState *state, Clay_ElementId id) {
    UiHit hit = ui_hit_for_element(id);
    CHECK(hit.kind != UI_HIT_NONE);
    app_handle_click(state, &hit);
}

static void open_channels(AppState *state) {
    DirChannel *channel = NULL;
    CHECK(dir_upsert_user(&state->dir, ALICE, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_dm(&state->dir, DM, ALICE, &channel) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CHANNEL, str_from_cstr("general"), &channel) == ERR_OK);
    state->self_user_id = BOB;
    state->active_channel_id = DM;
    state->modal = MODAL_NONE;
}

static bool row_is_shown(AppState *state, uint32_t index, Arena *frame) {
    Clay_BeginLayout();
    unreads_view_layout(state, frame);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    uint32_t wanted = CLAY_IDI(UNREADS_VIEW_ITEM_ID, index).id;
    bool is_found = false;
    for (int32_t i = 0; i < commands.length; i++) {
        is_found = is_found || Clay_RenderCommandArray_Get(&commands, i)->id == wanted;
    }
    arena_reset(frame);
    return is_found;
}

static void check_page_opens_a_conversation(AppState *state, Arena *frame) {
    DirChannel *general = dir_find_channel(&state->dir, CHANNEL);
    uint32_t dm_index = (uint32_t)dir_channel_index(&state->dir, DM);
    uint32_t general_index = (uint32_t)dir_channel_index(&state->dir, CHANNEL);
    app_count_incoming(state, general, ALICE);
    click(state, CLAY_ID(SIDEBAR_UNREADS_ID));
    CHECK(state->prod.is_unreads_open && app_alt_view_is_open(state));
    CHECK(row_is_shown(state, general_index, frame));
    CHECK(!row_is_shown(state, dm_index, frame));

    click(state, CLAY_IDI(UNREADS_VIEW_ITEM_ID, general_index));
    CHECK(state->active_channel_id == CHANNEL);
    CHECK(!app_alt_view_is_open(state));
    CHECK(general->unread_count == 0);
}

static void check_covered_channel_counts(AppState *state, Arena *frame) {
    DirChannel *general = dir_find_channel(&state->dir, CHANNEL);
    uint32_t index = (uint32_t)dir_channel_index(&state->dir, CHANNEL);
    app_count_incoming(state, general, ALICE);
    CHECK(general->unread_count == 0);
    click(state, CLAY_ID(SIDEBAR_UNREADS_ID));
    app_count_incoming(state, general, BOB);
    CHECK(general->unread_count == 0);
    app_count_incoming(state, general, ALICE);
    CHECK(general->unread_count == 1u);
    CHECK(row_is_shown(state, index, frame));
    click(state, CLAY_ID(SIDEBAR_UNREADS_ID));
    CHECK(!app_alt_view_is_open(state));
    CHECK(general->unread_count == 0);
}

static void check_pages_replace_each_other(AppState *state) {
    app_notify_open_activity(state, true);
    click(state, CLAY_ID(SIDEBAR_LATER_ID));
    CHECK(state->prod.b->is_later_view_open && !state->notify.is_activity_open);
    click(state, CLAY_ID(SIDEBAR_UNREADS_ID));
    CHECK(state->prod.is_unreads_open && !state->prod.b->is_later_view_open);
    click(state, CLAY_ID(SIDEBAR_THREADS_ID));
    CHECK(state->threads_view.is_active && !state->prod.is_unreads_open);

    click(state, CLAY_ID(SIDEBAR_LATER_ID));
    int32_t active = dir_channel_index(&state->dir, state->active_channel_id);
    click(state, CLAY_IDI(SIDEBAR_ROW_ID, (uint32_t)active));
    CHECK(!app_alt_view_is_open(state));
}

static void run_checks(SDL_Renderer *renderer, void *memory, size_t clay_bytes, AppState *state) {
    AppConfig config = {0};
    Arena frame = {0};
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){800.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(arena_init(&frame, 1u << 20) == ERR_OK);
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
    open_channels(state);
    check_page_opens_a_conversation(state, &frame);
    check_covered_channel_counts(state, &frame);
    check_pages_replace_each_other(state);
    app_shutdown(state);
    arena_destroy(&frame);
    Clay_SetCurrentContext(NULL);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    CHECK(renderer != NULL && memory != NULL && state != NULL);
    if (renderer != NULL && memory != NULL && state != NULL) {
        run_checks(renderer, memory, clay_bytes, state);
    }
    free(state);
    free(memory);
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("unreads_view");
}
