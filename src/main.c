#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>

#include "cli.h"
#include "core/arena.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "media/ff_lazy.h"
#include "platform/plat_mem.h"
#include "ui/platform/a11y_focus.h"
#include "ui/app/app.h"
#include "ui/render/render.h"
#include "ui/render/text.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"
#include "workspaces.h"

#define FRAME_ARENA_BYTES      (512u * 1024u)
#define CLAY_MAX_ELEMENTS      1536
#define CLAY_MAX_MEASURE_WORDS 4096
#define SCROLL_SPEED           40.0f
#define IDLE_WAIT_MS           (-1)
#define PLAYBACK_WAIT_MS       5
#define GLYPH_BACKLOG_WAIT_MS  1
#define DRAG_SCROLL_FACTOR     0.35f
#define DRAG_SCROLL_MAX        40.0f
#define DRAG_SCROLL_WAIT_MS    16
#define SCREENSHOT_DELAY_MS    1500
#define BENCH_IDLE_SETTLE_S    20u
#define BENCH_SCROLL_PER_FRAME 60.0f

static Uint32 g_wake_event_type = 0;
static atomic_bool g_wake_pending = false;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    UiText *text;
    Arena persistent;
    Arena frame;
    Workspaces workspaces;
    AppState *app;
    float wheel_x;
    float wheel_y;
    Uint64 last_frame_ns;
    Uint64 screenshot_at_ms;
    uint32_t frames_rendered;
    int64_t startup_start_ns;
    PlatMemStats baseline_mem;
    Uint64 bench_start_ns;
    Uint64 bench_work_ns;
    bool bench_memory_logged;
    bool bench_idle_active;
    int64_t bench_idle_start_ns;
    uint64_t bench_idle_cpu_ns;
    uint64_t bench_idle_wakeups;
    bool has_glyph_backlog;
    uint32_t applied_zoom_pct;
    SDL_Cursor *text_cursor;
    SDL_Cursor *default_cursor;
    SDL_Cursor *pointer_cursor;
    SDL_Cursor *current_cursor;
    SDL_Window *popout_win[POPOUT_MAX_WINDOWS];
    SDL_Renderer *popout_ren[POPOUT_MAX_WINDOWS];
    A11yFocus *focus;
} MainCtx;

static void main_wake_ui(void *userdata) {
    (void)userdata;
    if (atomic_exchange(&g_wake_pending, true)) {
        return;
    }
    SDL_Event event = {0};
    event.type = g_wake_event_type;
    SDL_PushEvent(&event);
}

static void main_clay_error(Clay_ErrorData error) {
    static bool s_was_logged[CLAY_ERROR_TYPE_INTERNAL_ERROR + 1];
    size_t type = (size_t)error.errorType;
    if (type < sizeof(s_was_logged) / sizeof(s_was_logged[0])) {
        if (s_was_logged[type]) {
            return;
        }
        s_was_logged[type] = true;
    }
    LOG_ERROR("clay: %.*s (further reports of this kind are not logged)", (int)error.errorText.length,
              error.errorText.chars);
}

static ErrCode main_init_clay(MainCtx *m) {
    Clay_SetMaxElementCount(CLAY_MAX_ELEMENTS);
    Clay_SetMaxMeasureTextCacheWordCount(CLAY_MAX_MEASURE_WORDS);
    size_t clay_bytes = Clay_MinMemorySize();
    LOG_DEBUG("clay memory: %zu bytes", clay_bytes);
    ErrCode err = arena_init(&m->persistent, clay_bytes + 64);
    if (err != ERR_OK) {
        return err;
    }
    void *memory = arena_alloc(&m->persistent, clay_bytes, 64);
    if (memory == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(m->window, &w, &h);
    Clay_Arena clay_arena = Clay_CreateArenaWithCapacityAndMemory(clay_bytes, memory);
    Clay_Initialize(clay_arena, (Clay_Dimensions){(float)w, (float)h},
                    (Clay_ErrorHandler){.errorHandlerFunction = main_clay_error});
    Clay_SetMeasureTextFunction(ui_text_measure, m->text);
    return ERR_OK;
}

static float main_ui_scale(SDL_Window *window) {
    float scale = SDL_GetWindowDisplayScale(window);
    if (scale <= 0.0f) {
        scale = SDL_GetWindowPixelDensity(window);
    }
    return (scale > 0.0f) ? scale : 1.0f;
}

static float main_coord_scale(SDL_Window *window) {
    float scale = main_ui_scale(window);
    float density = SDL_GetWindowPixelDensity(window);
    if (density <= 0.0f) {
        density = 1.0f;
    }
    return density / scale;
}

static void main_layout_size(SDL_Window *window, float *out_w, float *out_h) {
    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    float scale = main_ui_scale(window);
    *out_w = (float)pw / scale;
    *out_h = (float)ph / scale;
}

static ErrCode main_init_window(MainCtx *m, const AppConfig *config) {
    char title[96];
    SDL_snprintf(title, sizeof(title), "Clack - %s", config->user_name);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!SDL_CreateWindowAndRenderer(title, 1200, 760, flags, &m->window, &m->renderer)) {
        LOG_ERROR("could not create window: %s", SDL_GetError());
        return ERR_IO;
    }
    if (config->bench_startup || config->bench_memory_s > 0 || config->bench_idle_s > 0) {
        plat_mem_query(&m->baseline_mem);
    }
    SDL_SetWindowMinimumSize(m->window, 760, 420);
    SDL_SetRenderDrawBlendMode(m->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderVSync(m->renderer, config->bench_frames > 0 ? 0 : 1);
    return ui_text_create(m->renderer, config->font_path, main_ui_scale(m->window), &m->text);
}

static void main_save_screenshot(MainCtx *m) {
    SDL_Surface *shot = SDL_RenderReadPixels(m->renderer, NULL);
    if (shot == NULL || !SDL_SaveBMP(shot, m->app->config.screenshot_path)) {
        LOG_ERROR("screenshot failed: %s", SDL_GetError());
    } else {
        LOG_INFO("screenshot saved to %s", m->app->config.screenshot_path);
    }
    SDL_DestroySurface(shot);
    m->app->should_quit = true;
}

static void main_render_frame(MainCtx *m) {
    Uint64 work_start_ns = SDL_GetTicksNS();
    float w = 0.0f;
    float h = 0.0f;
    main_layout_size(m->window, &w, &h);
    Clay_SetLayoutDimensions((Clay_Dimensions){w, h});
    m->app->window_w = w;
    m->app->window_h = h;
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mouse_x, &mouse_y);
    float cs = main_coord_scale(m->window);
    Clay_SetPointerState((Clay_Vector2){mouse_x * cs, mouse_y * cs}, (buttons & SDL_BUTTON_LMASK) != 0);

    Uint64 now_ns = SDL_GetTicksNS();
    float dt = (float)(now_ns - m->last_frame_ns) / 1e9f;
    m->last_frame_ns = now_ns;
    Clay_UpdateScrollContainers(false, (Clay_Vector2){m->wheel_x * SCROLL_SPEED, m->wheel_y * SCROLL_SPEED}, dt);
    m->wheel_x = 0.0f;
    m->wheel_y = 0.0f;

    AppState *app = m->app;
    if (app->prefs.zoom_pct != m->applied_zoom_pct && app->prefs.zoom_pct > 0) {
        ui_text_set_zoom(m->text, (float)app->prefs.zoom_pct / 100.0f);
        Clay_ResetMeasureTextCache();
        m->applied_zoom_pct = app->prefs.zoom_pct;
    }
    if (app->feed_anchor.is_set && !app->should_scroll_to_bottom) {
        ui_feed_restore_anchor(app, app->feed_anchor, &m->frame);
    }
    app->feed_anchor.is_set = false;
    Clay_RenderCommandArray commands = ui_build_layout(app, m->text, &m->frame);
    if (app->should_scroll_to_bottom) {
        ui_feed_scroll_to_bottom();
        commands = ui_build_layout(app, m->text, &m->frame);
        app->should_scroll_to_bottom = false;
    }
    glyph_atlas_upload_pending(ui_text_atlas(m->text));
    Clay_Color bg = THEME_BG;
    SDL_SetRenderDrawColor(m->renderer, (Uint8)bg.r, (Uint8)bg.g, (Uint8)bg.b, 255);
    SDL_RenderClear(m->renderer);
    m->has_glyph_backlog = ui_render(m->renderer, m->text, commands, app->prefs.reduced_motion);
    a11y_focus_after_render(m->focus, app, m->renderer, m->text, commands, w, h);
    if (m->screenshot_at_ms != 0 && SDL_GetTicks() >= m->screenshot_at_ms) {
        main_save_screenshot(m);
    }
    if (m->frames_rendered >= 1) {
        m->bench_work_ns += SDL_GetTicksNS() - work_start_ns;
    }
    SDL_RenderPresent(m->renderer);
    FeedLayoutInfo info = ui_feed_layout_info(app, &m->frame);
    app_feed_after_layout(app, &info);
    arena_reset(&m->frame);
}

static void main_handle_press(MainCtx *m, const SDL_MouseButtonEvent *button) {
    float cs = main_coord_scale(m->window);
    float px = button->x * cs;
    float py = button->y * cs;
    bool is_shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    (void)app_handle_pointer_press(m->app, px, py, button->clicks, is_shift, &m->frame);
}

static void main_update_input_drag(MainCtx *m, float x, float y) {
    size_t offset = 0;
    if (ui_input_text_hit(m->app, x, y, true, &m->frame, &offset)) {
        app_input_drag(m->app, offset);
    }
}

static bool main_update_sidebar_drag(MainCtx *m, float x, float y) {
    if (!app_sidebar_drag_is_armed(m->app)) {
        return false;
    }
    app_handle_pointer_drag(m->app, x, y, &m->frame);
    if (!app_sidebar_drag_is_active(m->app)) {
        return false;
    }
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
    if (!ui_sidebar_bounds(&left, &right, &top, &bottom) || x < left || x > right || bottom - top < 1.0f) {
        return false;
    }
    float edge = 24.0f;
    if (y < top - edge || y > bottom + edge) {
        return false;
    }
    float dy = 0.0f;
    if (y < top + edge) {
        dy = -SDL_clamp((top + edge - y) * DRAG_SCROLL_FACTOR, 2.0f, DRAG_SCROLL_MAX);
    } else if (y > bottom - edge) {
        dy = SDL_clamp((y - (bottom - edge)) * DRAG_SCROLL_FACTOR, 2.0f, DRAG_SCROLL_MAX);
    }
    if (dy == 0.0f || !ui_sidebar_scroll_by(dy)) {
        return false;
    }
    m->app->needs_redraw = true;
    app_handle_pointer_drag(m->app, x, y, &m->frame);
    return true;
}

static bool main_update_drag(MainCtx *m) {
    float x = 0.0f;
    float y = 0.0f;
    SDL_GetMouseState(&x, &y);
    float cs = main_coord_scale(m->window);
    x *= cs;
    y *= cs;
    if (app_sidebar_drag_is_armed(m->app)) {
        return main_update_sidebar_drag(m, x, y);
    }
    if (m->app->is_input_dragging) {
        main_update_input_drag(m, x, y);
        return false;
    }
    if (!m->app->selection.is_dragging) {
        return false;
    }
    float top = 0.0f;
    float bottom = 0.0f;
    if (!ui_feed_bounds(&top, &bottom) || bottom - top < 1.0f) {
        return false;
    }
    float overshoot = 0.0f;
    if (y < top) {
        overshoot = top - y;
    } else if (y > bottom) {
        overshoot = bottom - y;
    }
    if (overshoot != 0.0f) {
        float step = SDL_clamp(overshoot * DRAG_SCROLL_FACTOR, -DRAG_SCROLL_MAX, DRAG_SCROLL_MAX);
        ui_feed_scroll_by(step);
        m->app->needs_redraw = true;
    }
    FeedTextHit text = ui_feed_text_hit(m->app, x, SDL_clamp(y, top, bottom - 1.0f), true, &m->frame);
    if (text.found) {
        app_select_drag(m->app, text.message_id, text.offset);
    }
    return overshoot != 0.0f;
}

static bool main_is_over_code_copy(MainCtx *m, float x, float y) {
    if (m->app->threads_view.is_active) {
        return false;
    }
    StrSlice copy_code = {0};
    bool is_target = ui_feed_rich_click(m->app, x, y, &m->frame, NULL, &copy_code);
    return is_target && copy_code.len > 0;
}

static SDL_Cursor *main_pick_cursor(MainCtx *m, float x, float y) {
    if (app_sidebar_drag_is_active(m->app) || app_avatar_drag_is_active(m->app) ||
        app_call_draw_is_active(m->app)) {
        return m->pointer_cursor;
    }
    if (m->app->selection.is_dragging || m->app->is_input_dragging) {
        return m->text_cursor;
    }
    size_t offset = 0;
    if (ui_input_text_hit(m->app, x, y, false, &m->frame, &offset)) {
        return m->text_cursor;
    }
    bool is_feed_open = m->app->modal == MODAL_NONE && !m->app->viewer.is_open;
    if (is_feed_open && main_is_over_code_copy(m, x, y)) {
        return m->pointer_cursor;
    }
    if (is_feed_open && ui_feed_pointer_over_text()) {
        return m->text_cursor;
    }
    return m->default_cursor;
}

static void main_update_cursor(MainCtx *m, float x, float y) {
    float cs = main_coord_scale(m->window);
    x *= cs;
    y *= cs;
    Clay_SetPointerState((Clay_Vector2){x, y}, false);
    SDL_Cursor *wanted = main_pick_cursor(m, x, y);
    if (wanted != NULL && wanted != m->current_cursor) {
        SDL_SetCursor(wanted);
        m->current_cursor = wanted;
    }
}

static void main_sync_popouts(MainCtx *m) {
    PopoutRegistry *reg = &m->app->popouts;
    for (uint32_t i = 0; i < POPOUT_MAX_WINDOWS; i++) {
        PopoutSlot *slot = &reg->slots[i];
        if (!slot->is_open && m->popout_win[i] != NULL) {
            SDL_DestroyRenderer(m->popout_ren[i]);
            SDL_DestroyWindow(m->popout_win[i]);
            m->popout_ren[i] = NULL;
            m->popout_win[i] = NULL;
            continue;
        }
        if (slot->is_open && m->popout_win[i] == NULL) {
            SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
            if (SDL_CreateWindowAndRenderer(slot->title, 540, 620, flags,
                                            &m->popout_win[i], &m->popout_ren[i])) {
                SDL_SetRenderDrawBlendMode(m->popout_ren[i], SDL_BLENDMODE_BLEND);
                slot->sdl_window_id = (uint32_t)SDL_GetWindowID(m->popout_win[i]);
                slot->needs_redraw = true;
            } else {
                popout_registry_close(reg, i);
                continue;
            }
        }
        if (slot->is_open && slot->needs_redraw && m->popout_ren[i] != NULL) {
            Clay_Color bg = THEME_BG;
            SDL_SetRenderDrawColor(m->popout_ren[i], (Uint8)bg.r, (Uint8)bg.g, (Uint8)bg.b, 255);
            SDL_RenderClear(m->popout_ren[i]);
            SDL_RenderPresent(m->popout_ren[i]);
            slot->needs_redraw = false;
        }
    }
}

static void main_handle_motion(MainCtx *m, const SDL_MouseMotionEvent *motion) {
    if (app_sidebar_drag_is_armed(m->app) || app_avatar_drag_is_active(m->app) ||
        app_call_draw_is_active(m->app)) {
        float cs = main_coord_scale(m->window);
        app_handle_pointer_drag(m->app, motion->x * cs, motion->y * cs, &m->frame);
    }
    main_update_cursor(m, motion->x, motion->y);
}

static void main_handle_release(MainCtx *m, const SDL_MouseButtonEvent *button) {
    float cs = main_coord_scale(m->window);
    if (!app_sidebar_drag_is_armed(m->app)) {
        main_update_drag(m);
    }
    app_handle_pointer_release(m->app, button->x * cs, button->y * cs, &m->frame);
    main_update_cursor(m, button->x, button->y);
}

static void main_handle_wheel(MainCtx *m, const SDL_MouseWheelEvent *wheel) {
    float direction = (wheel->direction == SDL_MOUSEWHEEL_FLIPPED) ? -1.0f : 1.0f;
    float cs = main_coord_scale(m->window);
    if (app_handle_pointer_wheel(m->app, wheel->mouse_x * cs, wheel->mouse_y * cs, wheel->y * direction)) {
        return;
    }
    m->wheel_x += wheel->x * direction;
    m->wheel_y += wheel->y * direction;
}

static void main_handle_event(MainCtx *m, const SDL_Event *event) {
    if (event->type == g_wake_event_type) {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        int32_t pop = popout_registry_find_by_sdl_id(&m->app->popouts, (uint32_t)event->window.windowID);
        if (pop >= 0) {
            popout_registry_close(&m->app->popouts, (uint32_t)pop);
            main_sync_popouts(m);
            return;
        }
    }
    if (event->type == SDL_EVENT_MOUSE_MOTION) {
        main_handle_motion(m, &event->motion);
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
        main_handle_release(m, &event->button);
    }
    if (event->type == SDL_EVENT_MOUSE_WHEEL && !m->app->viewer.is_open) {
        main_handle_wheel(m, &event->wheel);
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        a11y_focus_on_pointer(m->focus);
        main_handle_press(m, &event->button);
    }
    if (event->type == SDL_EVENT_KEY_DOWN && a11y_focus_handle_key(m->focus, m->app, &event->key)) {
        return;
    }
    if (event->type == SDL_EVENT_TEXT_INPUT && a11y_focus_swallows_text(m->focus, &event->text)) {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
        event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        float scale = main_ui_scale(m->window);
        if (scale != ui_text_density(m->text)) {
            ui_text_set_density(m->text, scale);
            Clay_ResetMeasureTextCache();
        }
        m->app->needs_redraw = true;
    }
    workspaces_handle_event(&m->workspaces, event, &m->frame);
    m->app = workspaces_active(&m->workspaces);
}

static int64_t main_monotonic_ns(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static double main_mb(uint64_t bytes) {
    return (double)bytes / (1024.0 * 1024.0);
}

static void main_log_startup(const MainCtx *m, double startup_ms, const GlyphAtlasStats *atlas) {
    PlatMemStats mem;
    plat_mem_query(&mem);
    uint64_t base = m->baseline_mem.heap_dirty_bytes;
    uint64_t app_heap = (mem.heap_dirty_bytes > base) ? mem.heap_dirty_bytes - base : 0;
    LOG_INFO("bench-startup: cold-start to interactive UI = %.2f ms, app heap = %.2f MB (heap %.2f MB, "
             "SDL baseline %.2f MB), footprint = %.2f MB, RSS = %.2f MB, malloc in use = %.2f MB, ffmpeg %s",
             startup_ms, main_mb(app_heap), main_mb(mem.heap_dirty_bytes), main_mb(base),
             main_mb(mem.footprint_bytes), main_mb(mem.rss_bytes), main_mb(mem.heap_in_use_bytes),
             ff_lazy_is_loaded() ? "loaded" : "not loaded");
    LOG_INFO("bench-startup: atlas draw_calls=%llu quads=%llu text_glyphs=%llu",
             (unsigned long long)atlas->draw_calls, (unsigned long long)atlas->quads,
             (unsigned long long)atlas->text_glyphs_baked);
}

static void main_bench_memory_tick(MainCtx *m) {
    uint32_t seconds = m->app->config.bench_memory_s;
    if (seconds == 0 || m->bench_memory_logged) {
        return;
    }
    double elapsed_ms = (double)(main_monotonic_ns() - m->startup_start_ns) / 1e6;
    if (elapsed_ms < (double)seconds * 1000.0) {
        return;
    }
    PlatMemStats mem;
    plat_mem_query(&mem);
    uint64_t base = m->baseline_mem.heap_dirty_bytes;
    uint64_t app_heap = (mem.heap_dirty_bytes > base) ? mem.heap_dirty_bytes - base : 0;
    const MessageWindow *window = &m->app->window;
    const DirChannel *active = dir_find_channel(&m->app->dir, m->app->active_channel_id);
    LOG_INFO("bench-memory: open channel #%s, %llu messages stored locally",
             (active != NULL) ? active->name : "-", (unsigned long long)((active != NULL) ? active->last_message_id : 0u));
    LOG_INFO("bench-memory: after %u s: app heap = %.2f MB (heap %.2f MB, SDL baseline %.2f MB), "
             "footprint = %.2f MB, RSS = %.2f MB, malloc in use = %.2f MB, ffmpeg %s; "
             "%zu users, %zu channels, feed window %zu messages",
             (unsigned)seconds, main_mb(app_heap), main_mb(mem.heap_dirty_bytes), main_mb(base),
             main_mb(mem.footprint_bytes), main_mb(mem.rss_bytes), main_mb(mem.heap_in_use_bytes),
             ff_lazy_is_loaded() ? "loaded" : "not loaded", m->app->dir.user_count, m->app->dir.channel_count,
             window->count);
    m->bench_memory_logged = true;
    if (m->app->config.bench_idle_s == 0) {
        m->app->should_quit = true;
    }
}

static uint32_t main_bench_idle_settle_s(const MainCtx *m) {
    return (m->app->config.bench_memory_s > 0) ? m->app->config.bench_memory_s : BENCH_IDLE_SETTLE_S;
}

static void main_bench_idle_tick(MainCtx *m, bool got_event) {
    uint32_t idle_s = m->app->config.bench_idle_s;
    if (idle_s == 0) {
        return;
    }
    int64_t now_ns = main_monotonic_ns();
    uint32_t settle_s = main_bench_idle_settle_s(m);
    if (!m->bench_idle_active) {
        if (now_ns - m->startup_start_ns < (int64_t)settle_s * 1000000000ll) {
            return;
        }
        m->bench_idle_active = true;
        m->bench_idle_start_ns = now_ns;
        (void)plat_proc_cpu_ns(&m->bench_idle_cpu_ns);
        m->bench_idle_wakeups = 0;
        return;
    }
    int64_t wall_ns = now_ns - m->bench_idle_start_ns;
    if (wall_ns < (int64_t)idle_s * 1000000000ll) {
        if (got_event) {
            m->bench_idle_wakeups++;
        }
        return;
    }
    uint64_t cpu_end = 0;
    (void)plat_proc_cpu_ns(&cpu_end);
    uint64_t cpu_ns = (cpu_end > m->bench_idle_cpu_ns) ? (cpu_end - m->bench_idle_cpu_ns) : 0;
    double wall_ms = (double)wall_ns / 1e6;
    double cpu_ms = (double)cpu_ns / 1e6;
    double cpu_pct = (wall_ms > 0.0) ? (cpu_ms * 100.0 / wall_ms) : 0.0;
    PlatMemStats mem;
    plat_mem_query(&mem);
    uint64_t base = m->baseline_mem.heap_dirty_bytes;
    uint64_t app_heap = (mem.heap_dirty_bytes > base) ? mem.heap_dirty_bytes - base : 0;
    LOG_INFO("bench-idle: %u s idle (after %u s settle): cpu = %.2f%% (%.2f ms CPU / %.1f ms wall), "
             "ui_wakeups = %llu, app heap = %.2f MB (heap %.2f MB, SDL baseline %.2f MB), "
             "footprint = %.2f MB, RSS = %.2f MB",
             (unsigned)idle_s, (unsigned)settle_s, cpu_pct, cpu_ms, wall_ms,
             (unsigned long long)m->bench_idle_wakeups, main_mb(app_heap), main_mb(mem.heap_dirty_bytes),
             main_mb(base), main_mb(mem.footprint_bytes), main_mb(mem.rss_bytes));
    m->app->should_quit = true;
}

static void main_bench_tick(MainCtx *m) {
    if (m->app->config.bench_startup && m->frames_rendered == 1) {
        double startup_ms = (double)(main_monotonic_ns() - m->startup_start_ns) / 1e6;
        GlyphAtlasStats atlas = glyph_atlas_stats(ui_text_atlas(m->text));
        main_log_startup(m, startup_ms, &atlas);
        m->app->should_quit = true;
        return;
    }
    uint32_t target = m->app->config.bench_frames;
    if (target == 0) {
        return;
    }
    if (m->frames_rendered == 1) {
        m->bench_start_ns = SDL_GetTicksNS();
    }
    if (m->frames_rendered < target) {
        ui_feed_scroll_by(BENCH_SCROLL_PER_FRAME);
        m->app->needs_redraw = true;
        return;
    }
    Uint64 elapsed_ns = SDL_GetTicksNS() - m->bench_start_ns;
    TextCacheStats stats = ui_text_cache_stats(m->text);
    LOG_INFO("bench: %u frames, %.3f ms/frame avg (vsync off), %.3f ms/frame of layout+draw, "
             "text cache hits=%llu misses=%llu evictions=%llu entries=%zu",
             (unsigned)target, (double)elapsed_ns / 1e6 / (double)(target - 1),
             (double)m->bench_work_ns / 1e6 / (double)(target - 1),
             (unsigned long long)stats.hits, (unsigned long long)stats.misses,
             (unsigned long long)stats.evictions, stats.count);
    GlyphAtlasStats atlas = glyph_atlas_stats(ui_text_atlas(m->text));
    LOG_INFO("bench: glyph atlas rasterized=%llu text_glyphs=%llu cells=%u, %.1f draw calls and %.1f quads per frame",
             (unsigned long long)atlas.rasterized, (unsigned long long)atlas.text_glyphs_baked,
             (unsigned)atlas.cells_used,
             (double)atlas.draw_calls / (double)m->frames_rendered,
             (double)atlas.quads / (double)m->frames_rendered);
    const MessageWindow *window = &m->app->window;
    LOG_INFO("bench: feed window holds %zu messages, ids %llu..%llu", window->count,
             (unsigned long long)mw_first_id(window), (unsigned long long)mw_last_id(window));
    m->app->should_quit = true;
}

static int main_min_wait_ms(int current, int candidate) {
    if (candidate < 0) {
        return current;
    }
    if (current < 0 || candidate < current) {
        return candidate;
    }
    return current;
}

static int main_prod_wait_ms(const MainCtx *m) {
    int64_t due = workspaces_next_deadline_ms(&m->workspaces);
    if (due < 0) {
        return -1;
    }
    int64_t left = due - (int64_t)SDL_GetTicks();
    if (left <= 0) {
        return 0;
    }
    return (left > 60000) ? 60000 : (int)left;
}

static int main_ns_wait_ms(int64_t target_ns, int64_t now_ns) {
    int64_t left_ns = target_ns - now_ns;
    if (left_ns <= 0) {
        return 0;
    }
    int64_t ms = (left_ns + 999999ll) / 1000000ll;
    return (ms > 60000ll) ? 60000 : (int)ms;
}

static int main_timed_wait_ms(const MainCtx *m) {
    int wait_ms = -1;
    if (m->screenshot_at_ms != 0) {
        Uint64 now_ms = SDL_GetTicks();
        int left = (m->screenshot_at_ms <= now_ms) ? 0
                   : (int)SDL_min(m->screenshot_at_ms - now_ms, (Uint64)60000u);
        wait_ms = main_min_wait_ms(wait_ms, left);
    }
    bool need_mem = m->app->config.bench_memory_s > 0 && !m->bench_memory_logged;
    bool need_idle = m->app->config.bench_idle_s > 0;
    if (!need_mem && !need_idle) {
        return wait_ms;
    }
    int64_t now_ns = main_monotonic_ns();
    if (need_mem) {
        int64_t target = m->startup_start_ns + (int64_t)m->app->config.bench_memory_s * 1000000000ll;
        wait_ms = main_min_wait_ms(wait_ms, main_ns_wait_ms(target, now_ns));
    }
    if (need_idle) {
        int64_t target = m->bench_idle_active
                             ? m->bench_idle_start_ns + (int64_t)m->app->config.bench_idle_s * 1000000000ll
                             : m->startup_start_ns + (int64_t)main_bench_idle_settle_s(m) * 1000000000ll;
        wait_ms = main_min_wait_ms(wait_ms, main_ns_wait_ms(target, now_ns));
    }
    return wait_ms;
}

static void main_update_screensaver(const MainCtx *m) {
    if (workspaces_needs_display_on(&m->workspaces)) {
        SDL_DisableScreenSaver();
    } else {
        SDL_EnableScreenSaver();
    }
}

static void main_run_loop(MainCtx *m) {
    m->last_frame_ns = SDL_GetTicksNS();
    if (m->app->needs_redraw) {
        m->app->needs_redraw = false;
        main_render_frame(m);
        m->frames_rendered++;
        main_bench_tick(m);
    }
    while (!workspaces_should_quit(&m->workspaces)) {
        int wait_ms = main_min_wait_ms(IDLE_WAIT_MS, main_timed_wait_ms(m));
        bool has_work = m->app->needs_redraw || workspaces_has_backlog(&m->workspaces);
        if (app_media_is_animating(m->app) || app_call_is_animating(m->app)) {
            wait_ms = main_min_wait_ms(wait_ms, PLAYBACK_WAIT_MS);
        }
        uint32_t emote_wait = m->app->prefs.reduced_motion ? UINT32_MAX : app_emoji_next_frame_ms(m->app);
        Uint64 emote_due_ms = (emote_wait == UINT32_MAX) ? UINT64_MAX : SDL_GetTicks() + emote_wait;
        if (emote_wait != UINT32_MAX) {
            int bounded = (emote_wait > 60000u) ? 60000 : (int)emote_wait;
            wait_ms = main_min_wait_ms(wait_ms, bounded);
        }
        if (m->has_glyph_backlog) {
            wait_ms = main_min_wait_ms(wait_ms, GLYPH_BACKLOG_WAIT_MS);
        }
        wait_ms = main_min_wait_ms(wait_ms, main_prod_wait_ms(m));
        bool is_drag_scrolling = main_update_drag(m);
        if (is_drag_scrolling) {
            wait_ms = main_min_wait_ms(wait_ms, DRAG_SCROLL_WAIT_MS);
        }
        if (m->app->config.bench_frames > 0 || m->app->config.bench_startup || has_work) {
            wait_ms = 0;
        }
        SDL_Event event;
        bool got_event = SDL_WaitEventTimeout(&event, wait_ms);
        if (got_event) {
            main_handle_event(m, &event);
            while (SDL_PollEvent(&event)) {
                main_handle_event(m, &event);
            }
        }
        atomic_store(&g_wake_pending, false);
        a11y_focus_poll_screen_reader(m->focus, m->app);
        workspaces_drain(&m->workspaces);
        workspaces_tick(&m->workspaces, (int64_t)SDL_GetTicks());
        workspaces_update(&m->workspaces, &m->frame);
        m->app = workspaces_active(&m->workspaces);
        main_update_screensaver(m);
        bool is_animation_due = m->has_glyph_backlog || SDL_GetTicks() >= emote_due_ms ||
                                app_call_is_animating(m->app);
        if (is_animation_due || (m->screenshot_at_ms != 0 && SDL_GetTicks() >= m->screenshot_at_ms)) {
            m->app->needs_redraw = true;
        }
        if (m->app->needs_redraw) {
            m->app->needs_redraw = false;
            main_render_frame(m);
            m->frames_rendered++;
            main_bench_tick(m);
        }
        main_bench_memory_tick(m);
        main_bench_idle_tick(m, got_event);
        main_sync_popouts(m);
    }
}

static ErrCode main_init(MainCtx *m, AppConfig *config) {
    bool is_explicit_account = config->user_name[0] != '\0' || config->has_explicit_server || config->has_explicit_db;
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    if (crypto_init() != ERR_OK || !SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        LOG_ERROR("initialisation failed: %s", SDL_GetError());
        return ERR_IO;
    }
    media_init();
    g_wake_event_type = SDL_RegisterEvents(1);
    ErrCode err = cli_resolve_paths(config);
    if (err == ERR_OK) {
        err = main_init_window(m, config);
    }
    if (err == ERR_OK) {
        err = arena_init(&m->frame, FRAME_ARENA_BYTES);
    }
    if (err == ERR_OK) {
        err = main_init_clay(m);
    }
    if (err == ERR_OK) {
        err = a11y_focus_create(m->window, &m->focus);
    }
    if (err != ERR_OK) {
        return err;
    }
    if (config->user_name[0] != '\0') {
        LOG_INFO("local database: %s", config->db_path);
    }
    err = workspaces_open(&m->workspaces, config, is_explicit_account, m->window, m->renderer, main_wake_ui, NULL);
    m->app = workspaces_active(&m->workspaces);
    if (m->app == NULL) {
        return (err != ERR_OK) ? err : ERR_IO;
    }
    workspaces_update(&m->workspaces, &m->frame);
    if (config->open_link[0] != '\0') {
        workspaces_open_link(&m->workspaces, str_from_cstr(config->open_link), &m->frame);
        m->app = workspaces_active(&m->workspaces);
    }
    if (config->screenshot_path != NULL) {
        m->screenshot_at_ms = SDL_GetTicks() + SCREENSHOT_DELAY_MS;
    }
    SDL_StartTextInput(m->window);
    m->text_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    m->default_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    m->pointer_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    m->current_cursor = m->default_cursor;
    return err;
}

static void main_shutdown(MainCtx *m) {
    for (uint32_t i = 0; i < POPOUT_MAX_WINDOWS; i++) {
        if (m->popout_ren[i] != NULL) {
            SDL_DestroyRenderer(m->popout_ren[i]);
            m->popout_ren[i] = NULL;
        }
        if (m->popout_win[i] != NULL) {
            SDL_DestroyWindow(m->popout_win[i]);
            m->popout_win[i] = NULL;
        }
    }
    workspaces_close(&m->workspaces);
    m->app = NULL;
    a11y_focus_destroy(&m->focus);
    SDL_DestroyCursor(m->text_cursor);
    m->text_cursor = NULL;
    SDL_DestroyCursor(m->default_cursor);
    m->default_cursor = NULL;
    SDL_DestroyCursor(m->pointer_cursor);
    m->pointer_cursor = NULL;
    m->current_cursor = NULL;
    ui_text_destroy(&m->text);
    if (m->renderer != NULL) {
        SDL_DestroyRenderer(m->renderer);
        m->renderer = NULL;
    }
    if (m->window != NULL) {
        SDL_DestroyWindow(m->window);
        m->window = NULL;
    }
    arena_destroy(&m->frame);
    arena_destroy(&m->persistent);
    TTF_Quit();
    SDL_Quit();
}

int main(int argc, char **argv) {
    int64_t startup_start_ns = main_monotonic_ns();
    AppConfig config = {0};
    CliResult cli = cli_parse(argc, argv, &config);
    if (cli != CLI_RUN) {
        return (cli == CLI_EXIT_OK) ? EXIT_SUCCESS : 2;
    }
    MainCtx ctx = {0};
    ctx.startup_start_ns = startup_start_ns;
    ErrCode err = main_init(&ctx, &config);
    crypto_wipe(config.stdin_password, sizeof(config.stdin_password));
    config.stdin_password_len = 0;
    if (err == ERR_OK) {
        main_run_loop(&ctx);
    } else {
        LOG_ERROR("startup failed: %s", err_str(err));
    }
    main_shutdown(&ctx);
    return (err == ERR_OK) ? EXIT_SUCCESS : EXIT_FAILURE;
}
