#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "crypto/crypto.h"
#include "db/db.h"
#include "db/store.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/app/personal/app_productivity_internal.h"
#include "ui/components/panels/productivity_views.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"

#define REM_FUTURE_ID    101u
#define REM_PAST_ID      102u
#define REM_COMPLETED_ID 103u
#define REM_CHANNEL_ID   10u

typedef struct {
    uint32_t count;
    DbReminder items[8];
} LoadedReminders;

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static int64_t wall_now_ms(void) {
    SDL_Time now = 0;
    CHECK(SDL_GetCurrentTime(&now));
    return (int64_t)(now / 1000000);
}

static void on_loaded_reminder(const DbReminder *r, void *userdata) {
    LoadedReminders *out = userdata;
    if (out->count < 8u) {
        out->items[out->count++] = *r;
    }
}

static const DbReminder *find_loaded(const LoadedReminders *loaded, uint64_t id) {
    for (uint32_t i = 0; i < loaded->count; i++) {
        if (loaded->items[i].id == id) {
            return &loaded->items[i];
        }
    }
    return NULL;
}

static bool layout_collect_text(const AppState *state, bool banner_only, char *out, size_t cap) {
    static uint8_t memory[16384];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    out[0] = '\0';
    size_t used = 0;
    Clay_BeginLayout();
    if (banner_only) {
        ui_reminder_banner(state, &frame);
    } else {
        ui_later_view_layout(state, &frame);
    }
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        if (cmd->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) {
            continue;
        }
        Clay_StringSlice s = cmd->renderData.text.stringContents;
        int n = snprintf(out + used, cap - used, "%.*s ", (int)s.length, s.chars);
        if (n < 0 || (size_t)n >= cap - used) {
            break;
        }
        used += (size_t)n;
    }
    return used > 0;
}

static bool layout_find_element(const AppState *state, Clay_ElementId wanted, Clay_BoundingBox *out_box) {
    static uint8_t memory[16384];
    static ClayElementInfo elements[512];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    Clay_BeginLayout();
    ui_later_view_layout(state, &frame);
    (void)Clay_EndLayout();
    size_t count = clay_util_list_elements(elements, 512u);
    for (size_t i = 0; i < count; i++) {
        if (elements[i].id.id == wanted.id) {
            if (out_box != NULL) {
                *out_box = elements[i].box;
            }
            return true;
        }
    }
    return false;
}

static void click_later_element(AppState *state, Clay_ElementId wanted, UiHitKind expected_kind,
                                uint32_t expected_index) {
    Clay_BoundingBox box = {0};
    CHECK(layout_find_element(state, wanted, &box));
    CHECK(box.width > 0.0f && box.height > 0.0f);

    float cx = box.x + box.width * 0.5f;
    float cy = box.y + box.height * 0.5f;
    Clay_SetPointerState((Clay_Vector2){cx, cy}, false);
    CHECK(layout_find_element(state, wanted, NULL));

    UiHit pointer_hit = ui_hit_test(cx, cy);
    UiHit elem_hit = ui_hit_for_element(wanted);
    CHECK(pointer_hit.kind == expected_kind && pointer_hit.index == expected_index);
    CHECK(elem_hit.kind == expected_kind && elem_hit.index == expected_index);
    app_handle_click(state, &pointer_hit);
    Clay_SetPointerState((Clay_Vector2){-1.0f, -1.0f}, false);
}

static void seed_reminders(AppState *state, int64_t now) {
    ReminderItem future = {
        .id = REM_FUTURE_ID,
        .channel_id = REM_CHANNEL_ID,
        .fire_at_ms = now + 3600ll * 1000ll,
        .created_at_ms = now - 60000ll,
        .status = REMINDER_PENDING,
        .text = "future check-in",
    };
    ReminderItem past = {
        .id = REM_PAST_ID,
        .channel_id = REM_CHANNEL_ID,
        .fire_at_ms = now - 60000ll,
        .created_at_ms = now - 120000ll,
        .status = REMINDER_ARCHIVED,
        .text = "past follow-up",
    };
    ReminderItem done = {
        .id = REM_COMPLETED_ID,
        .channel_id = REM_CHANNEL_ID,
        .fire_at_ms = now + 7200ll * 1000ll,
        .created_at_ms = now - 60000ll,
        .status = REMINDER_COMPLETED,
        .text = "completed task",
    };
    CHECK(reminders_add(&state->prod.b->reminders, &future));
    CHECK(reminders_add(&state->prod.b->reminders, &past));
    CHECK(reminders_add(&state->prod.b->reminders, &done));
    for (uint32_t i = 0; i < state->prod.b->reminders.count; i++) {
        app_prod_b_persist_reminder(state, &state->prod.b->reminders.items[i]);
    }
}

static void check_tabs_and_future_restore(AppState *state) {
    char text[2048];
    AppProdB *b = state->prod.b;
    b->is_later_view_open = true;

    b->later_tab = BOOKMARK_IN_PROGRESS;
    CHECK(layout_collect_text(state, false, text, sizeof(text)));
    CHECK(strstr(text, "future check-in") != NULL);
    CHECK(strstr(text, "Complete") != NULL && strstr(text, "Archive") != NULL);
    CHECK(!layout_find_element(state, CLAY_IDI(PROD_REMINDER_RESTORE_ID, 0u), NULL));

    b->later_tab = BOOKMARK_COMPLETED;
    CHECK(layout_collect_text(state, false, text, sizeof(text)));
    CHECK(strstr(text, "completed task") != NULL && strstr(text, "Archive") != NULL);
    CHECK(!layout_find_element(state, CLAY_IDI(PROD_REMINDER_RESTORE_ID, 2u), NULL));

    b->later_tab = BOOKMARK_IN_PROGRESS;
    click_later_element(state, CLAY_IDI(PROD_REMINDER_REMOVE_ID, 0u), UI_HIT_REMINDER_REMOVE, 0u);
    CHECK(b->reminders.items[0].status == REMINDER_ARCHIVED);

    click_later_element(state, CLAY_IDI(PROD_LATER_TAB_ID, BOOKMARK_ARCHIVED), UI_HIT_LATER_TAB, BOOKMARK_ARCHIVED);
    CHECK(b->later_tab == BOOKMARK_ARCHIVED);
    CHECK(layout_collect_text(state, false, text, sizeof(text)));
    CHECK(strstr(text, "Archived (2)") != NULL);
    CHECK(strstr(text, "future check-in") != NULL && strstr(text, "past follow-up") != NULL);
    CHECK(strstr(text, "Restore") != NULL && strstr(text, "Delete") != NULL);

    uint64_t sync_before = b->personal_sync_version;
    click_later_element(state, CLAY_IDI(PROD_REMINDER_RESTORE_ID, 0u), UI_HIT_REMINDER_RESTORE, 0u);
    CHECK(b->reminders.items[0].status == REMINDER_PENDING);
    CHECK(b->reminders.items[1].status == REMINDER_ARCHIVED);
    CHECK(b->reminders.items[2].status == REMINDER_COMPLETED);
    CHECK(b->personal_sync_version == sync_before + 1u);
    CHECK(b->active_due_reminder_id == 0u);
    CHECK(!layout_find_element(state, CLAY_IDI(PROD_REMINDER_RESTORE_ID, 0u), NULL));

    b->later_tab = BOOKMARK_IN_PROGRESS;
    CHECK(layout_collect_text(state, false, text, sizeof(text)));
    CHECK(strstr(text, "In Progress (1)") != NULL && strstr(text, "Archived (1)") != NULL);
    CHECK(strstr(text, "Scheduled for") != NULL && strstr(text, "future check-in") != NULL);
}

static void check_past_restore_and_guards(AppState *state) {
    char text[2048];
    AppProdB *b = state->prod.b;
    uint64_t sync_before = b->personal_sync_version;

    app_prod_reminder_restore(state, 0u);
    app_prod_reminder_restore(state, 2u);
    app_prod_reminder_restore(state, 99u);
    CHECK(b->personal_sync_version == sync_before);
    CHECK(b->reminders.items[0].status == REMINDER_PENDING);
    CHECK(b->reminders.items[2].status == REMINDER_COMPLETED);

    b->later_tab = BOOKMARK_ARCHIVED;
    click_later_element(state, CLAY_IDI(PROD_REMINDER_RESTORE_ID, 1u), UI_HIT_REMINDER_RESTORE, 1u);
    CHECK(b->reminders.items[1].status == REMINDER_DUE);
    CHECK(b->active_due_reminder_id == REM_PAST_ID);
    CHECK(b->personal_sync_version == sync_before + 1u);

    b->later_tab = BOOKMARK_IN_PROGRESS;
    CHECK(layout_collect_text(state, false, text, sizeof(text)));
    CHECK(strstr(text, "In Progress (2)") != NULL && strstr(text, "Archived (0)") != NULL);
    CHECK(strstr(text, "[DUE]") != NULL && strstr(text, "past follow-up") != NULL);
    CHECK(layout_collect_text(state, true, text, sizeof(text)));
    CHECK(strstr(text, "past follow-up") != NULL && strstr(text, "Complete") != NULL);
}

static void verify_persisted_states(const char *db_path) {
    DbContext *db = NULL;
    LoadedReminders loaded = {0};
    CHECK(db_open(db_path, &db) == ERR_OK);
    CHECK(db_load_reminders(db, 16u, on_loaded_reminder, &loaded) == ERR_OK);
    const DbReminder *f = find_loaded(&loaded, REM_FUTURE_ID);
    const DbReminder *p = find_loaded(&loaded, REM_PAST_ID);
    const DbReminder *d = find_loaded(&loaded, REM_COMPLETED_ID);
    CHECK(f != NULL && f->state == 0u);
    CHECK(p != NULL && p->state == 0u);
    CHECK(d != NULL && d->state == 1u);
    db_close(&db);
}

static void run_checks(SDL_Renderer *renderer) {
    char dir[TEST_TMP_PATH_BYTES];
    char db_path[TEST_TMP_PATH_BYTES + 32];
    CHECK(test_tmp_make_dir("rem-restore", dir));
    snprintf(db_path, sizeof(db_path), "%s/client.db", dir);

    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    AppConfig config = {0};
    DbContext *db = NULL;
    CHECK(memory != NULL && state != NULL);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                    (Clay_Dimensions){900.0f, 600.0f}, (Clay_ErrorHandler){0});
    Clay_SetMeasureTextFunction(measure_fixed, NULL);
    CHECK(app_init(state, &config, renderer, NULL, NULL) == ERR_OK);
    CHECK(db_open(db_path, &db) == ERR_OK);
    CHECK(store_start(&db, NULL, NULL, &state->store) == ERR_OK);
    DirChannel *ch = NULL;
    CHECK(dir_upsert_channel(&state->dir, REM_CHANNEL_ID, str_from_cstr("general"), &ch) == ERR_OK);
    state->active_channel_id = REM_CHANNEL_ID;
    state->modal = MODAL_NONE;

    seed_reminders(state, wall_now_ms());
    check_tabs_and_future_restore(state);
    check_past_restore_and_guards(state);

    app_shutdown(state);
    Clay_SetCurrentContext(NULL);
    free(state);
    free(memory);

    verify_persisted_states(db_path);
    test_tmp_remove_dir(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        run_checks(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("reminder_restore");
}
