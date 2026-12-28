#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "media/cache.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"
#include "ui/components/chat/input_bar.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"

#define CH_GENERAL 10u
#define CH_OTHER   11u
#define THREAD_ID  200u

static Clay_Dimensions measure_fixed(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    (void)config;
    (void)userdata;
    return (Clay_Dimensions){(float)text.length * 8.0f, 16.0f};
}

static bool transfers_collect_text(const AppState *state, uint64_t parent_id, char *out, size_t cap) {
    static uint8_t memory[8192];
    Arena frame = {.base = memory, .capacity = sizeof(memory), .max_capacity = sizeof(memory)};
    out[0] = '\0';
    size_t used = 0;
    Clay_BeginLayout();
    input_bar_transfers_for(state, parent_id, &frame);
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

static void click_dismiss_stage_error(AppState *state, bool in_thread) {
    Clay_ElementId id = CLAY_IDI(INPUT_BAR_STAGE_ERROR_DISMISS_ID, in_thread ? 1u : 0u);
    UiHit hit = ui_hit_for_element(id);
    CHECK(hit.kind == UI_HIT_STAGE_ERROR_DISMISS);
    CHECK(hit.index == (in_thread ? 1u : 0u));
    app_handle_click(state, &hit);
}

static void drain_until_idle(AppState *state) {
    for (int i = 0; i < 400 && state->preparing_uploads > 0; i++) {
        app_media_drain(state);
        test_sleep_us(5000);
    }
    app_media_drain(state);
    CHECK(state->preparing_uploads == 0);
}

static bool write_sparse_file(const char *path, off_t size) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    bool ok = ftruncate(fd, size) == 0;
    close(fd);
    return ok;
}

static bool write_small_file(const char *path, const char *body) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    size_t n = strlen(body);
    bool ok = (n == 0) || (fwrite(body, 1, n, f) == n);
    fclose(f);
    return ok;
}

static void expect_stage_error(AppState *state, const char *path,
                               const char *want_name, const char *want_reason) {
    char text[1024];
    app_media_stage_path(state, false, path);
    drain_until_idle(state);
    CHECK(state->attachments.count == 0);
    CHECK(transfers_collect_text(state, 0u, text, sizeof(text)));
    if (want_name != NULL) {
        CHECK(strstr(text, want_name) != NULL);
    }
    CHECK(strstr(text, want_reason) != NULL);
    click_dismiss_stage_error(state, false);
    CHECK(!transfers_collect_text(state, 0u, text, sizeof(text)));
}

static void check_single_file_failures(AppState *state, const char *dir) {
    char huge[TEST_TMP_PATH_BYTES + 32];
    char edge[TEST_TMP_PATH_BYTES + 32];
    char empty[TEST_TMP_PATH_BYTES + 32];
    char locked[TEST_TMP_PATH_BYTES + 32];
    char missing[TEST_TMP_PATH_BYTES + 32];
    snprintf(huge, sizeof(huge), "%s/huge.bin", dir);
    snprintf(edge, sizeof(edge), "%s/exact25mb.bin", dir);
    snprintf(empty, sizeof(empty), "%s/empty.txt", dir);
    snprintf(locked, sizeof(locked), "%s/secret.txt", dir);
    snprintf(missing, sizeof(missing), "%s/missing.txt", dir);

    CHECK(write_sparse_file(huge, (off_t)(ATTACH_MAX_BYTES + 1024u)));
    CHECK(write_sparse_file(edge, (off_t)ATTACH_MAX_BYTES));
    CHECK(write_small_file(empty, ""));
    CHECK(write_small_file(locked, "private"));

    expect_stage_error(state, huge, "huge.bin", "25 MB");
    expect_stage_error(state, edge, "exact25mb.bin", "25 MB");
    expect_stage_error(state, empty, "empty.txt", "empty");
    expect_stage_error(state, dir, NULL, "could not be read");
    expect_stage_error(state, missing, "missing.txt", "could not be found");

#ifndef _WIN32
    if (geteuid() != 0 && chmod(locked, 0) == 0) {
        expect_stage_error(state, locked, "secret.txt", "permission denied");
        chmod(locked, 0600);
    }
#endif

    unlink(huge);
    unlink(edge);
    unlink(empty);
    unlink(locked);
}

static void check_batch_and_limit_failures(AppState *state, const char *dir) {
    char huge[TEST_TMP_PATH_BYTES + 32];
    char empty[TEST_TMP_PATH_BYTES + 32];
    char good[TEST_TMP_PATH_BYTES + 32];
    snprintf(huge, sizeof(huge), "%s/huge.bin", dir);
    snprintf(empty, sizeof(empty), "%s/empty.txt", dir);
    snprintf(good, sizeof(good), "%s/hello.txt", dir);
    CHECK(write_sparse_file(huge, (off_t)(ATTACH_MAX_BYTES + 1024u)));
    CHECK(write_small_file(empty, ""));
    CHECK(write_small_file(good, "hello world"));

    char text[1024];
    app_media_stage_path(state, false, good);
    app_media_stage_path(state, false, huge);
    app_media_stage_path(state, false, empty);
    drain_until_idle(state);
    CHECK(state->attachments.count == 1u && state->attachments.items[0].is_ready);
    CHECK(strcmp(state->attachments.items[0].display_name, "hello.txt") == 0);
    CHECK(transfers_collect_text(state, 0u, text, sizeof(text)));
    CHECK(strstr(text, "(1 more)") != NULL);
    click_dismiss_stage_error(state, false);

    for (size_t i = state->attachments.count; i < APP_MAX_STAGED_ATTACHMENTS; i++) {
        app_media_stage_path(state, false, good);
    }
    drain_until_idle(state);
    CHECK(state->attachments.count == APP_MAX_STAGED_ATTACHMENTS);
    app_media_stage_path(state, false, good);
    CHECK(transfers_collect_text(state, 0u, text, sizeof(text)));
    CHECK(strstr(text, "at most 10 files") != NULL);
    app_switch_channel(state, CH_OTHER);
    CHECK(state->attachments.count == 0);
    CHECK(!transfers_collect_text(state, 0u, text, sizeof(text)));
    app_switch_channel(state, CH_GENERAL);

    unlink(huge);
    unlink(empty);
    unlink(good);
}

static void check_thread_and_upload_errors(AppState *state, const char *dir) {
    char missing[TEST_TMP_PATH_BYTES + 32];
    snprintf(missing, sizeof(missing), "%s/thread-missing.bin", dir);
    state->thread.is_open = true;
    state->thread.channel_id = CH_GENERAL;
    state->thread.root_id = THREAD_ID;

    char text[1024];
    app_media_stage_path(state, true, missing);
    drain_until_idle(state);
    CHECK(state->thread.attachments.count == 0);
    CHECK(!transfers_collect_text(state, 0u, text, sizeof(text)));
    CHECK(transfers_collect_text(state, THREAD_ID, text, sizeof(text)));
    CHECK(strstr(text, "thread-missing.bin") != NULL);
    click_dismiss_stage_error(state, true);
    CHECK(!transfers_collect_text(state, THREAD_ID, text, sizeof(text)));

    Attachment att = {.size = 123u};
    att.sha256[0] = 0xAB;
    CHECK(attachment_set_name(&att, str_from_cstr("report.pdf")));
    AppUpload *up = app_media_track_upload(state, &att);
    CHECK(up != NULL);
    up->channel_id = CH_GENERAL;
    up->parent_id = 0u;
    NetEvent evt = {.type = NET_EVT_UPLOAD_FAILED};
    memcpy(evt.data.transfer.sha256, att.sha256, sizeof(att.sha256));
    evt.data.transfer.reason = ERR_LIMIT_REACHED;
    app_media_on_net_event(state, &evt);
    CHECK(transfers_collect_text(state, 0u, text, sizeof(text)));
    CHECK(strstr(text, "report.pdf") != NULL && strstr(text, "quota is full") != NULL);
    click_dismiss_stage_error(state, false);
    CHECK(!transfers_collect_text(state, 0u, text, sizeof(text)));
}

static void test_attachment_errors(SDL_Renderer *renderer) {
    char dir[TEST_TMP_PATH_BYTES];
    char cache_dir[TEST_TMP_PATH_BYTES + 16];
    CHECK(test_tmp_make_dir("att-err", dir));
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache", dir);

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
    CHECK(media_cache_open(cache_dir, &state->media_cache) == ERR_OK);
    DirChannel *ch = NULL;
    CHECK(dir_upsert_channel(&state->dir, CH_GENERAL, str_from_cstr("general"), &ch) == ERR_OK);
    CHECK(dir_upsert_channel(&state->dir, CH_OTHER, str_from_cstr("other"), &ch) == ERR_OK);
    state->active_channel_id = CH_GENERAL;
    state->conn_status = CONN_STATUS_ONLINE;
    state->modal = MODAL_NONE;

    check_single_file_failures(state, dir);
    check_batch_and_limit_failures(state, dir);
    check_thread_and_upload_errors(state, dir);

    app_shutdown(state);
    Clay_SetCurrentContext(NULL);
    free(state);
    free(memory);
    test_tmp_remove_dir(cache_dir);
    test_tmp_remove_dir(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_attachment_errors(renderer);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("attachment_errors");
}
