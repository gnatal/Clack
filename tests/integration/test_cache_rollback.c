#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "crypto/keychain.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/navigation/cache_replaced_banner.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"

#define FAKE_ITEMS 16u
#define CH_GENERAL 1u

typedef struct {
    bool is_used;
    char service[64];
    char account[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u];
    uint8_t secret[KEYCHAIN_MAX_SECRET_BYTES];
    size_t len;
} FakeItem;

typedef struct {
    FakeItem items[FAKE_ITEMS];
    bool is_guard_load_broken;
    bool is_guard_save_broken;
} FakeKeychain;

static FakeKeychain g_keychain;

static bool fake_is_guard(const char *service) {
    return strcmp(service, KEYCHAIN_DB_GUARD_SERVICE) == 0;
}

static FakeItem *fake_find(const char *service, StrSlice account) {
    for (size_t i = 0; i < FAKE_ITEMS; i++) {
        FakeItem *item = &g_keychain.items[i];
        if (item->is_used && strcmp(item->service, service) == 0 &&
            str_equals(str_from_cstr(item->account), account)) {
            return item;
        }
    }
    return NULL;
}

bool keychain_is_available(void) {
    return true;
}

ErrCode keychain_delete(const char *service, StrSlice account) {
    FakeItem *item = fake_find(service, account);
    if (item != NULL) {
        memset(item, 0, sizeof(*item));
    }
    return ERR_OK;
}

ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret) {
    if (account.len == 0 || account.len > KEYCHAIN_MAX_ACCOUNT_BYTES || secret.len > KEYCHAIN_MAX_SECRET_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (g_keychain.is_guard_save_broken && fake_is_guard(service)) {
        return ERR_IO;
    }
    FakeItem *item = fake_find(service, account);
    for (size_t i = 0; i < FAKE_ITEMS && item == NULL; i++) {
        item = g_keychain.items[i].is_used ? NULL : &g_keychain.items[i];
    }
    if (item == NULL) {
        return ERR_LIMIT_REACHED;
    }
    memset(item, 0, sizeof(*item));
    item->is_used = true;
    snprintf(item->service, sizeof(item->service), "%s", service);
    memcpy(item->account, account.ptr, account.len);
    memcpy(item->secret, secret.ptr, secret.len);
    item->len = secret.len;
    return ERR_OK;
}

ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, size_t *out_len) {
    *out_len = 0;
    if (g_keychain.is_guard_load_broken && fake_is_guard(service)) {
        return ERR_IO;
    }
    const FakeItem *item = fake_find(service, account);
    if (item == NULL) {
        return ERR_NOT_FOUND;
    }
    if (item->len > out_cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, item->secret, item->len);
    *out_len = item->len;
    return ERR_OK;
}

static void fake_forget_guards(void) {
    for (size_t i = 0; i < FAKE_ITEMS; i++) {
        if (g_keychain.items[i].is_used && fake_is_guard(g_keychain.items[i].service)) {
            memset(&g_keychain.items[i], 0, sizeof(g_keychain.items[i]));
        }
    }
}

typedef struct {
    char dir[TEST_TMP_PATH_BYTES];
    char path[600];
    char copy[640];
    char aside[640];
    AppState *state;
} Fixture;

static void fixture_init(Fixture *f) {
    memset(&g_keychain, 0, sizeof(g_keychain));
    memset(f, 0, sizeof(*f));
    CHECK(test_tmp_make_dir("rollback", f->dir));
    snprintf(f->path, sizeof(f->path), "%s/cache.db", f->dir);
    snprintf(f->copy, sizeof(f->copy), "%s/copy.db", f->dir);
    snprintf(f->aside, sizeof(f->aside), "%s%s", f->path, DB_SET_ASIDE_SUFFIX);
    f->state = calloc(1, sizeof(*f->state));
    CHECK(f->state != NULL);
    if (f->state == NULL) {
        exit(1);
    }
    AppConfig *config = &f->state->config;
    config->use_keychain = true;
    config->server_port = 7200u;
    snprintf(config->user_name, sizeof(config->user_name), "alice");
    snprintf(config->server_host, sizeof(config->server_host), "127.0.0.1");
    snprintf(config->db_path, sizeof(config->db_path), "%s", f->path);
}

static void fixture_destroy(Fixture *f) {
    free(f->state);
    f->state = NULL;
    test_tmp_remove_dir(f->dir);
}

static void copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    FILE *out = fopen(to, "wb");
    CHECK(in != NULL && out != NULL);
    static uint8_t buf[1u << 16];
    size_t got = 0;
    while (in != NULL && out != NULL && (got = fread(buf, 1, sizeof(buf), in)) > 0) {
        CHECK(fwrite(buf, 1, got, out) == got);
    }
    if (in != NULL) {
        fclose(in);
    }
    if (out != NULL) {
        fclose(out);
    }
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f != NULL) {
        fclose(f);
    }
    return f != NULL;
}

static void on_message(const DbMessage *msg, void *userdata) {
    (void)msg;
    (*(uint32_t *)userdata)++;
}

static uint32_t count_messages(DbContext *db) {
    uint32_t count = 0;
    CHECK(db_load_page(db, CH_GENERAL, DB_PAGE_LATEST, 0, 100, on_message, &count) == ERR_OK);
    return count;
}

static void add_message(DbContext *db, uint64_t id) {
    DbMessage msg = {.id = id, .channel_id = CH_GENERAL, .author_id = 7, .body = str_from_cstr("hello"),
                     .sent_at_ms = 1};
    CHECK(db_insert_message(db, &msg, 1, NULL) == ERR_OK);
}

static uint32_t run_session(Fixture *f, uint64_t new_message_id) {
    DbContext *db = NULL;
    CHECK(app_storage_open(f->state, &db) == ERR_OK && db != NULL);
    if (db == NULL) {
        return 0;
    }
    uint32_t found = count_messages(db);
    if (new_message_id != 0) {
        add_message(db, new_message_id);
    }
    bool was_replaced = f->state->is_cache_replaced_notice_shown;
    CHECK(store_start(&db, NULL, NULL, &f->state->store) == ERR_OK);
    app_storage_close(f->state);
    CHECK(f->state->store == NULL && !f->state->is_cache_replaced_notice_shown);
    f->state->is_cache_replaced_notice_shown = was_replaced;
    return found;
}

static void test_normal_restarts_keep_history(void) {
    Fixture f;
    fixture_init(&f);
    CHECK(run_session(&f, 1) == 0);
    CHECK(run_session(&f, 2) == 1);
    DbContext *db = NULL;
    CHECK(app_storage_open(f.state, &db) == ERR_OK);
    add_message(db, 3);
    db_close(&db);
    CHECK(run_session(&f, 0) == 3);
    CHECK(!f.state->is_cache_replaced_notice_shown);
    CHECK(!file_exists(f.aside));
    fixture_destroy(&f);
}

static void test_older_copy_is_set_aside(void) {
    Fixture f;
    fixture_init(&f);
    run_session(&f, 1);
    copy_file(f.path, f.copy);
    CHECK(run_session(&f, 2) == 1);
    for (int round = 0; round < 2; round++) {
        copy_file(f.copy, f.path);
        CHECK(run_session(&f, 5) == 0);
        CHECK(f.state->is_cache_replaced_notice_shown);
        CHECK(file_exists(f.aside));
        CHECK(run_session(&f, 0) == 1);
        CHECK(!f.state->is_cache_replaced_notice_shown);
    }
    fixture_destroy(&f);
}

static void test_copy_taken_while_running_is_older_after_close(void) {
    Fixture f;
    fixture_init(&f);
    run_session(&f, 1);
    DbContext *db = NULL;
    CHECK(app_storage_open(f.state, &db) == ERR_OK);
    char live_wal[640];
    char copy_wal[680];
    snprintf(live_wal, sizeof(live_wal), "%s-wal", f.path);
    snprintf(copy_wal, sizeof(copy_wal), "%s-wal", f.copy);
    copy_file(f.path, f.copy);
    copy_file(live_wal, copy_wal);
    CHECK(store_start(&db, NULL, NULL, &f.state->store) == ERR_OK);
    app_storage_close(f.state);
    copy_file(f.copy, f.path);
    copy_file(copy_wal, live_wal);
    CHECK(run_session(&f, 0) == 0);
    CHECK(f.state->is_cache_replaced_notice_shown);
    fixture_destroy(&f);
}

static void test_copies_without_a_generation_are_older(void) {
    Fixture f;
    fixture_init(&f);
    run_session(&f, 1);
    CHECK(db_delete_files(f.path) == ERR_OK);
    DbContext *db = NULL;
    CHECK(db_open(f.path, &db) == ERR_OK);
    add_message(db, 9);
    uint64_t forged = 0;
    CHECK(db_advance_generation(db, 1000u, &forged) == ERR_OK && forged == 1001u);
    db_close(&db);
    CHECK(run_session(&f, 0) == 0);
    CHECK(f.state->is_cache_replaced_notice_shown);
    fixture_destroy(&f);
}

static void test_deleted_file_starts_over_quietly(void) {
    Fixture f;
    fixture_init(&f);
    run_session(&f, 1);
    copy_file(f.path, f.copy);
    CHECK(db_delete_files(f.path) == ERR_OK);
    CHECK(run_session(&f, 2) == 0);
    CHECK(!f.state->is_cache_replaced_notice_shown);
    copy_file(f.copy, f.path);
    CHECK(run_session(&f, 0) == 0);
    CHECK(f.state->is_cache_replaced_notice_shown);
    fixture_destroy(&f);
}

static void test_keychain_failures(void) {
    Fixture f;
    fixture_init(&f);
    run_session(&f, 1);
    g_keychain.is_guard_save_broken = true;
    CHECK(run_session(&f, 2) == 1);
    g_keychain.is_guard_save_broken = false;
    CHECK(run_session(&f, 0) == 2);
    CHECK(!f.state->is_cache_replaced_notice_shown);

    g_keychain.is_guard_load_broken = true;
    DbContext *db = NULL;
    CHECK(app_storage_open(f.state, &db) == ERR_IO && db == NULL);
    g_keychain.is_guard_load_broken = false;
    CHECK(run_session(&f, 0) == 2);

    fake_forget_guards();
    CHECK(run_session(&f, 0) == 2);
    CHECK(!f.state->is_cache_replaced_notice_shown);
    fixture_destroy(&f);
}

static void test_each_file_has_its_own_generation(void) {
    Fixture f;
    fixture_init(&f);
    for (int i = 0; i < 3; i++) {
        run_session(&f, 0);
    }
    run_session(&f, 1);
    snprintf(f.state->config.db_path, sizeof(f.state->config.db_path), "%s/other.db", f.dir);
    CHECK(run_session(&f, 1) == 0);
    CHECK(run_session(&f, 0) == 1);
    CHECK(!f.state->is_cache_replaced_notice_shown);
    snprintf(f.state->config.db_path, sizeof(f.state->config.db_path), "%s", f.path);
    CHECK(run_session(&f, 0) == 1);
    CHECK(!f.state->is_cache_replaced_notice_shown);
    fixture_destroy(&f);
}

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool banner_is_shown(const AppState *state) {
    static uint8_t memory[8192];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    Clay_BeginLayout();
    cache_replaced_banner_layout(state, &frame);
    Clay_RenderCommandArray commands = Clay_EndLayout();
    for (int32_t i = 0; i < commands.length; i++) {
        if (Clay_RenderCommandArray_Get(&commands, i)->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            return true;
        }
    }
    return false;
}

static void test_banner_shows_and_dismisses(void) {
    size_t clay_bytes = Clay_MinMemorySize();
    void *memory = malloc(clay_bytes);
    AppState *state = calloc(1, sizeof(*state));
    CHECK(memory != NULL && state != NULL);
    if (memory != NULL && state != NULL) {
        Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory),
                        (Clay_Dimensions){900.0f, 600.0f}, (Clay_ErrorHandler){0});
        Clay_SetMeasureTextFunction(measure_fixed, NULL);
        i18n_set_active(NULL);
        CHECK(!banner_is_shown(state));
        state->is_cache_replaced_notice_shown = true;
        CHECK(banner_is_shown(state));
        UiHit hit = ui_hit_for_element(CLAY_ID(CACHE_REPLACED_DISMISS_ID));
        CHECK(hit.kind == UI_HIT_CACHE_NOTICE_DISMISS);
        app_handle_click(state, &hit);
        CHECK(!banner_is_shown(state));
        Clay_SetCurrentContext(NULL);
    }
    free(state);
    free(memory);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_normal_restarts_keep_history);
    RUN_TEST(test_older_copy_is_set_aside);
    RUN_TEST(test_copy_taken_while_running_is_older_after_close);
    RUN_TEST(test_copies_without_a_generation_are_older);
    RUN_TEST(test_deleted_file_starts_over_quietly);
    RUN_TEST(test_keychain_failures);
    RUN_TEST(test_each_file_has_its_own_generation);
    RUN_TEST(test_banner_shows_and_dismisses);
    SDL_Quit();
    return test_finish("cache_rollback");
}
