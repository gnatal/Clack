// Entry point: initialise subsystems, run the event loop, shut down.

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
#include "ui/a11y_focus.h"
#include "ui/app.h"
#include "ui/render.h"
#include "ui/text.h"
#include "ui/theme.h"
#include "ui/view.h"
#include "workspaces.h"

// Rich text layouts (runs for every visible message) live in the frame
// arena next to Clay's strings.
#define FRAME_ARENA_BYTES      (4u * 1024u * 1024u)
// The feed is virtualized (only visible rows become elements), the member
// list is capped at 200 rows and the sidebar at 256 channels, so 8192 leaves
// ample headroom. Clay pre-allocates for these limits.
#define CLAY_MAX_ELEMENTS      8192
#define CLAY_MAX_MEASURE_WORDS 32768
#define SCROLL_SPEED           40.0f
// True event-driven sleep: block indefinitely until SDL input or SDL_PushEvent
// from network/storage/media threads arrives (0.0% idle CPU, Part 7).
#define IDLE_WAIT_MS           (-1)
// While a video plays: often enough for 60 fps pictures and a smooth bar.
#define PLAYBACK_WAIT_MS       5
// Emoji still waiting for the per-frame rasterization budget.
#define GLYPH_BACKLOG_WAIT_MS  1
// Dragging a selection past the feed's top or bottom edge scrolls it:
// points per update per point of overshoot, capped, about 60 times a second.
#define DRAG_SCROLL_FACTOR     0.35f
#define DRAG_SCROLL_MAX        40.0f
#define DRAG_SCROLL_WAIT_MS    16
#define SCREENSHOT_DELAY_MS    1500
// --bench-frames scrolls towards older messages this far per frame, so the
// benchmark covers virtualization and history paging, not a still image.
#define BENCH_SCROLL_PER_FRAME 60.0f

// Set from the network and storage threads; tells the UI thread results are
// waiting.
static Uint32 g_wake_event_type = 0;
static atomic_bool g_wake_pending = false;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    UiText *text;
    Arena persistent;  // Lives for the whole run (Clay's memory).
    Arena frame;       // Reset after every rendered frame.
    Workspaces workspaces;  // Part 13: every open workspace of this window.
    AppState *app;          // The active one (workspaces_active), refreshed each event.
    float wheel_x;
    float wheel_y;
    Uint64 last_frame_ns;
    Uint64 screenshot_at_ms;  // 0 = no screenshot requested.
    uint32_t frames_rendered;
    int64_t startup_start_ns;  // Monotonic clock captured at entry of main().
    // Part 22: memory right after SDL created the window and renderer, so
    // --bench-startup can tell Clack's own heap from the OS/GPU driver's.
    PlatMemStats baseline_mem;
    Uint64 bench_start_ns;
    Uint64 bench_work_ns;  // Layout + draw submission, excluding present.
    bool has_glyph_backlog;  // The last frame skipped emoji (raster budget).
    uint32_t applied_zoom_pct;
    SDL_Cursor *text_cursor;     // I-beam over message text.
    SDL_Cursor *default_cursor;
    bool is_text_cursor;
    // Part 18: secondary SDL3 pop-out conversation windows sharing AppState.
    SDL_Window *popout_win[POPOUT_MAX_WINDOWS];
    SDL_Renderer *popout_ren[POPOUT_MAX_WINDOWS];
    A11yFocus *focus;  // Part 22: keyboard focus ring and screen-reader tree.
} MainCtx;

// Runs on the network or storage thread: must stay thread-safe and non-blocking.
static void main_wake_ui(void *userdata) {
    (void)userdata;
    if (atomic_exchange(&g_wake_pending, true)) {
        return;  // A wake-up is already queued; avoid flooding SDL's queue.
    }
    SDL_Event event = {0};
    event.type = g_wake_event_type;
    SDL_PushEvent(&event);
}

// Clay reports from inside every layout pass, so a persistent problem would
// repeat each frame: log each error type once per run.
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

static ErrCode main_init_window(MainCtx *m, const AppConfig *config) {
    char title[96];
    SDL_snprintf(title, sizeof(title), "Clack - %s", config->user_name);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!SDL_CreateWindowAndRenderer(title, 1200, 760, flags, &m->window, &m->renderer)) {
        LOG_ERROR("could not create window: %s", SDL_GetError());
        return ERR_IO;
    }
    if (config->bench_startup || config->bench_memory_s > 0) {
        plat_mem_query(&m->baseline_mem);
    }
    SDL_SetWindowMinimumSize(m->window, 760, 420);
    // The modal backdrop is translucent.
    SDL_SetRenderDrawBlendMode(m->renderer, SDL_BLENDMODE_BLEND);
    // Benchmarks measure render cost, so they must not wait for the display.
    SDL_SetRenderVSync(m->renderer, config->bench_frames > 0 ? 0 : 1);
    float density = SDL_GetWindowPixelDensity(m->window);
    return ui_text_create(m->renderer, config->font_path, density > 0.0f ? density : 1.0f, &m->text);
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
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(m->window, &w, &h);
    Clay_SetLayoutDimensions((Clay_Dimensions){(float)w, (float)h});
    m->app->window_w = (float)w;  // The media viewer fits pictures to it.
    m->app->window_h = (float)h;
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mouse_x, &mouse_y);
    Clay_SetPointerState((Clay_Vector2){mouse_x, mouse_y}, (buttons & SDL_BUTTON_LMASK) != 0);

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
        // Rows above the viewport changed height or a page was prepended:
        // put the message the reader was looking at back in place.
        ui_feed_restore_anchor(app, app->feed_anchor, &m->frame);
    }
    app->feed_anchor.is_set = false;
    Clay_RenderCommandArray commands = ui_build_layout(app, m->text, &m->frame);
    if (app->should_scroll_to_bottom) {
        // Content height is only known after layout: scroll, then lay out again.
        ui_feed_scroll_to_bottom();
        commands = ui_build_layout(app, m->text, &m->frame);
        app->should_scroll_to_bottom = false;
    }
    Clay_Color bg = THEME_BG;
    SDL_SetRenderDrawColor(m->renderer, (Uint8)bg.r, (Uint8)bg.g, (Uint8)bg.b, 255);
    SDL_RenderClear(m->renderer);
    m->has_glyph_backlog = ui_render(m->renderer, m->text, commands, app->prefs.reduced_motion);
    a11y_focus_after_render(m->focus, app, m->renderer, m->text, commands, (float)w, (float)h);
    if (m->screenshot_at_ms != 0 && SDL_GetTicks() >= m->screenshot_at_ms) {
        main_save_screenshot(m);
    }
    if (m->frames_rendered >= 1) {
        m->bench_work_ns += SDL_GetTicksNS() - work_start_ns;
    }
    // macOS presents at the display rate even with vsync off, so the
    // frame interval can be capped (e.g. 8.33 ms at 120 Hz).
    SDL_RenderPresent(m->renderer);
    // Feed the real row heights back (and page in more history near edges).
    FeedLayoutInfo info = ui_feed_layout_info(app, &m->frame);
    app_feed_after_layout(app, &info);
    arena_reset(&m->frame);
}

// A left press: controls first; otherwise it starts a text selection.
static void main_handle_press(MainCtx *m, const SDL_MouseButtonEvent *button) {
    // Resolve the click against the layout the user is looking at.
    Clay_SetPointerState((Clay_Vector2){button->x, button->y}, true);
    UiHit hit = ui_hit_test(button->x, button->y);
    size_t offset = 0;
    if (hit.kind == UI_HIT_MODAL_FIELD) {
        app_handle_click(m->app, &hit);  // Focus it, then place the cursor below.
        hit.kind = UI_HIT_MODAL_PANEL;
    } else if (hit.kind == UI_HIT_COMPOSER_FIELD || hit.kind == UI_HIT_THREAD_FIELD) {
        app_handle_click(m->app, &hit);  // Focus main or thread composer, then place caret.
        hit.kind = UI_HIT_NONE;
    }
    bool is_open_area = hit.kind == UI_HIT_NONE || hit.kind == UI_HIT_MODAL_PANEL;
    if (is_open_area && ui_input_text_hit(m->app, button->x, button->y, false, &m->frame, &offset)) {
        bool is_shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
        app_input_press(m->app, offset, button->clicks, is_shift);
        return;
    }
    if (hit.kind == UI_HIT_NONE && m->app->modal == MODAL_NONE && !m->app->threads_view.is_active) {
        StrSlice link_url = {0};
        StrSlice copy_code = {0};
        if (button->clicks == 1 &&
            ui_feed_rich_click(m->app, button->x, button->y, &m->frame, &link_url, &copy_code)) {
            if (copy_code.len > 0) {
                app_copy_code_block(m->app, copy_code);
                return;
            }
            if (link_url.len > 0) {
                app_open_link(m->app, link_url);
                return;
            }
        }
        FeedTextHit text = ui_feed_text_hit(m->app, button->x, button->y, false, &m->frame);
        if (text.found) {
            app_select_begin(m->app, text.message_id, text.offset, button->clicks);
            return;
        }
    }
    app_handle_click(m->app, &hit);
}

// While selecting in a text field: follow the pointer (the field scrolls
// with its cursor, so dragging past an end keeps revealing text).
static void main_update_input_drag(MainCtx *m, float x, float y) {
    size_t offset = 0;
    if (ui_input_text_hit(m->app, x, y, true, &m->frame, &offset)) {
        app_input_drag(m->app, offset);
    }
}

// While selecting: follow the pointer, scrolling when it is past an edge.
static bool main_update_drag(MainCtx *m) {
    float x = 0.0f;
    float y = 0.0f;
    SDL_GetMouseState(&x, &y);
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
        return false;  // No feed laid out (e.g. a modal replaced it).
    }
    float overshoot = 0.0f;
    if (y < top) {
        overshoot = top - y;
    } else if (y > bottom) {
        overshoot = bottom - y;
    }
    if (overshoot != 0.0f) {
        float step = SDL_clamp(overshoot * DRAG_SCROLL_FACTOR, -DRAG_SCROLL_MAX, DRAG_SCROLL_MAX);
        ui_feed_scroll_by(step);  // Positive = towards older messages (up).
        m->app->needs_redraw = true;
    }
    FeedTextHit text = ui_feed_text_hit(m->app, x, SDL_clamp(y, top, bottom - 1.0f), true, &m->frame);
    if (text.found) {
        app_select_drag(m->app, text.message_id, text.offset);
    }
    return overshoot != 0.0f;
}

static void main_update_cursor(MainCtx *m, float x, float y) {
    Clay_SetPointerState((Clay_Vector2){x, y}, false);
    size_t offset = 0;
    bool is_over_field = ui_input_text_hit(m->app, x, y, false, &m->frame, &offset);
    bool is_over_feed = m->app->modal == MODAL_NONE && !m->app->viewer.is_open && ui_feed_pointer_over_text();
    bool wants_text = is_over_field || is_over_feed || m->app->selection.is_dragging ||
                      m->app->is_input_dragging;
    if (wants_text != m->is_text_cursor && m->text_cursor != NULL && m->default_cursor != NULL) {
        SDL_SetCursor(wants_text ? m->text_cursor : m->default_cursor);
        m->is_text_cursor = wants_text;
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

static void main_handle_event(MainCtx *m, const SDL_Event *event) {
    if (event->type == g_wake_event_type) {
        return;  // Events are drained once per loop iteration anyway.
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
        main_update_cursor(m, event->motion.x, event->motion.y);
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
        main_update_drag(m);
        app_select_release(m->app);
    }
    if (event->type == SDL_EVENT_MOUSE_WHEEL && !m->app->viewer.is_open) {  // Nothing scrolls under it.
        float direction = (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -1.0f : 1.0f;
        m->wheel_x += event->wheel.x * direction;
        m->wheel_y += event->wheel.y * direction;
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        a11y_focus_on_pointer(m->focus);
        main_handle_press(m, &event->button);
    }
    // Part 22: F6 / Tab / Enter / Space / Esc for keyboard focus come first.
    if (event->type == SDL_EVENT_KEY_DOWN && a11y_focus_handle_key(m->focus, m->app, &event->key)) {
        return;
    }
    if (event->type == SDL_EVENT_TEXT_INPUT && a11y_focus_swallows_text(m->focus, &event->text)) {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
        event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        // PIXEL_SIZE_CHANGED also fires on every plain resize. Only a real
        // density change needs new font sizes and fresh text measurements.
        float density = SDL_GetWindowPixelDensity(m->window);
        if (density > 0.0f && density != ui_text_density(m->text)) {
            ui_text_set_density(m->text, density);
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

// Part 22: the cold-start report.
//   app heap   dirty malloc pages now minus right after SDL made the window:
//              Clack's own CPU heap (the < 10 MB target), without what
//              AppKit, Metal and the window server client keep.
//   heap       all dirty malloc pages; footprint: what the OS charges the
//              process (GPU buffers included); RSS: shared pages included.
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

// Part 22: --bench-memory: the workspace has had bench_memory_s seconds to
// sign in, sync and settle; report memory like --bench-startup and quit.
static void main_bench_memory_tick(MainCtx *m) {
    uint32_t seconds = m->app->config.bench_memory_s;
    if (seconds == 0) {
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
    m->app->should_quit = true;
}

// --bench-frames / --bench-startup: report timings and exit.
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
        m->bench_start_ns = SDL_GetTicksNS();  // Skip the first (warm-up) frame.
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

// Part 14A: milliseconds until the soonest typing expiry or read-cursor
// flush in any workspace; -1 (block forever) when there is none, so an idle
// window still costs 0% CPU.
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

static void main_run_loop(MainCtx *m) {
    m->last_frame_ns = SDL_GetTicksNS();
    // Part 22: paint the first frame before pumping any OS events. The
    // first pump runs AppKit's window activation (~20 ms on macOS); the
    // window is already on screen, so it can show content first.
    if (m->app->needs_redraw) {
        m->app->needs_redraw = false;
        main_render_frame(m);
        m->frames_rendered++;
        main_bench_tick(m);
    }
    while (!workspaces_should_quit(&m->workspaces)) {
        // Pure event-driven sleep (Part 7): block indefinitely (-1) when idle
        // so the process sits at 0.0% CPU, waking immediately via SDL_PushEvent
        // when the network/storage/media threads enqueue frames or input occurs.
        bool is_timed_bench = m->screenshot_at_ms != 0 || m->app->config.bench_memory_s > 0;
        int wait_ms = is_timed_bench ? 50 : IDLE_WAIT_MS;
        bool has_work = m->app->needs_redraw || workspaces_has_backlog(&m->workspaces);
        if (app_media_is_animating(m->app) || app_call_is_animating(m->app)) {
            wait_ms = main_min_wait_ms(wait_ms, PLAYBACK_WAIT_MS);
        }
        // Animated emotes on screen: sleep exactly until the next frame of
        // the soonest one changes (still emotes and reduced motion cost nothing).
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
        if (SDL_WaitEventTimeout(&event, wait_ms)) {
            main_handle_event(m, &event);
            while (SDL_PollEvent(&event)) {
                main_handle_event(m, &event);
            }
        }
        // Clear wake coalescing BEFORE draining queues (seq_cst): any frame
        // pushed by the network thread after we inspect the queue is guaranteed
        // to see g_wake_pending == false and push a fresh SDL_PushEvent.
        atomic_store(&g_wake_pending, false);
        a11y_focus_poll_screen_reader(m->focus, m->app);
        workspaces_drain(&m->workspaces);
        workspaces_tick(&m->workspaces, (int64_t)SDL_GetTicks());
        workspaces_update(&m->workspaces, &m->frame);  // Rail clicks, "+", new sign-ins.
        m->app = workspaces_active(&m->workspaces);
        bool is_animation_due = m->has_glyph_backlog || SDL_GetTicks() >= emote_due_ms ||
                                app_call_is_animating(m->app);
        if (is_animation_due || (m->screenshot_at_ms != 0 && SDL_GetTicks() >= m->screenshot_at_ms)) {
            m->app->needs_redraw = true;  // Animation, emoji backlog or screenshot.
        }
        if (m->app->needs_redraw) {
            m->app->needs_redraw = false;
            main_render_frame(m);
            m->frames_rendered++;
            main_bench_tick(m);
        }
        main_bench_memory_tick(m);
        main_sync_popouts(m);
    }
}

static ErrCode main_init(MainCtx *m, AppConfig *config) {
    // Named on the command line: that one account, as before workspaces.
    bool is_explicit_account = config->user_name[0] != '\0' || config->has_explicit_server || config->has_explicit_db;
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
    workspaces_update(&m->workspaces, &m->frame);  // The rail, before the first frame.
    if (config->open_link[0] != '\0') {
        // Part 14A: a clack:// permalink from the command line / URL handler.
        workspaces_open_link(&m->workspaces, str_from_cstr(config->open_link), &m->frame);
        m->app = workspaces_active(&m->workspaces);
    }
    if (config->screenshot_path != NULL) {
        m->screenshot_at_ms = SDL_GetTicks() + SCREENSHOT_DELAY_MS;
    }
    SDL_StartTextInput(m->window);
    m->text_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    m->default_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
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
    // The workspace took its copy of a --password-stdin password (and wipes
    // it once used); drop this one now.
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
