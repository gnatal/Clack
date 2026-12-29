# `src/` Notes

Extracted code comments for `src/`, anchored by file and nearby symbol.

## `cli.c`
- `static void cli_take_link(const char *text, AppConfig *config) {` — Part 14A: a clack:// permalink to open at startup. A malformed one is ignored with a warning (the OS URL handler may pass anything); it never stops the app from starting and is validated again before use.
- `static bool cli_apply_option(const char *flag, const char *value, AppConfig *config) {` — Applies one "--flag value" pair. Returns false on an invalid value.
- `if (len == 0 || len + 2 > sizeof(config->data_dir)) {` — Stored with a trailing separator, like SDL_GetPrefPath's.
- `static bool cli_apply_switch(const char *flag, AppConfig *config) {` — Flags that take no value. Returns false when `flag` is not one of them.
- `static bool cli_read_stdin_password(AppConfig *config) {` — Part 22: one line from standard input, without its line ending. The buffer is wiped on every failure. Never echoes or logs the password.
- `static CliResult cli_parse_url_handler(int argc, char **argv, AppConfig *config) {` — Part 17: how the OS launches us for a clicked clack:// link. Exactly one argument follows. A link that broke out of the registry's or .desktop file's quotes shows up as extra arguments, and is refused whole rather than letting it set --data-dir, --font, --server or any other option. With no link at all (an app-menu launch, where the .desktop %u expands to nothing) it starts normally with the default options.
- `int i = 1;` — Options come in "--flag value" pairs, except the switches above.
- `cli_take_link(argv[i], &config);` — Linux .desktop "%u" passes the URI bare.
- `static void cli_recall_account(AppConfig *config) {` — No --name: the last account that signed in, unless --server names another hub. A missing or invalid file just means "no account yet".
- `static ErrCode cli_resolve_data_dir(AppConfig *config) {` — The per-user data directory (platform/plat_paths.h: the same place SDL_GetPrefPath("clack", "clack") used, on every OS). It holds the encrypted history databases and the remembered account, so it is made owner-only (0700) on macOS and Linux.
- `if (!SDL_CreateDirectory(config->data_dir)) {` — --data-dir: created (with parents) if missing.

## `cli.h`
- `CLI_RUN,` — Arguments are valid: start the app.
- `CLI_EXIT_OK,` — --help was printed (or --register-url-handler succeeded).
- `CLI_EXIT_ERROR,` — Invalid arguments (usage was printed).
- `CliResult cli_parse(int argc, char **argv, AppConfig *out_config);` — Parses and validates argv into *out_config. Every value is length- and range-checked; nothing from argv is used unvalidated.
- `ErrCode cli_resolve_paths(AppConfig *config);` — Resolves the user data directory, then picks the account: --name, or else the last account that signed in (on --server, if given). With an account and no --db, db_path becomes its file in the data directory. Without one, user_name stays empty (the app starts on its welcome screen). Requires SDL to be initialised.

## `main.c`
- **File overview:** Entry point: initialise subsystems, run the event loop, shut down.
- `#define FRAME_ARENA_BYTES      (512u * 1024u)` — Rich text layouts (runs for every visible message) live in the frame arena next to Clay's strings.
- `#define CLAY_MAX_ELEMENTS      1536` — The feed is virtualized (only visible rows become elements), the member list is capped at 200 rows and the sidebar at 256 channels, so 1536 elements and 4096 measure words leave ample headroom while keeping Clay's persistent arena around 1.2 MiB.
- `#define IDLE_WAIT_MS           (-1)` — True event-driven sleep: block indefinitely until SDL input or SDL_PushEvent from network/storage/media threads arrives (0.0% idle CPU, Part 7).
- `#define PLAYBACK_WAIT_MS       5` — While a video plays: often enough for 60 fps pictures and a smooth bar.
- `#define GLYPH_BACKLOG_WAIT_MS  1` — Emoji still waiting for the per-frame rasterization budget.
- `#define DRAG_SCROLL_FACTOR     0.35f` — Dragging a selection past the feed's top or bottom edge scrolls it: points per update per point of overshoot, capped, about 60 times a second.
- `#define BENCH_SCROLL_PER_FRAME 60.0f` — --bench-frames scrolls towards older messages this far per frame, so the benchmark covers virtualization and history paging, not a still image.
- `static Uint32 g_wake_event_type = 0;` — Set from the network and storage threads; tells the UI thread results are waiting.
- `Arena persistent;` — Lives for the whole run (Clay's memory).
- `Arena frame;` — Reset after every rendered frame.
- `Workspaces workspaces;` — Part 13: every open workspace of this window.
- `AppState *app;` — The active one (workspaces_active), refreshed each event.
- `Uint64 screenshot_at_ms;` — 0 = no screenshot requested.
- `int64_t startup_start_ns;` — Monotonic clock captured at entry of main().
- `PlatMemStats baseline_mem;` — Part 22: memory right after SDL created the window and renderer, so --bench-startup can tell Clack's own heap from the OS/GPU driver's.
- `Uint64 bench_work_ns;` — Layout + draw submission, excluding present.
- `bool has_glyph_backlog;` — The last frame skipped emoji (raster budget).
- `SDL_Cursor *text_cursor;` — I-beam over message text.
- `SDL_Cursor *pointer_cursor;` — Hand over a code block's copy icon. That icon is drawn inside the message's rich-text element and has no Clay_ElementId, so `main_pick_cursor` asks `ui_feed_rich_click` instead; it is checked before message text, which covers the same area.
- `SDL_Cursor *current_cursor;` — The cursor last passed to SDL_SetCursor, so it is set only when it changes.
- `static void main_update_cursor(MainCtx *m, float x, float y) {` — Motion events arrive in window points; scale them by `main_coord_scale` like clicks and drags, so cursor hit tests use layout coordinates.
- `SDL_Window *popout_win[POPOUT_MAX_WINDOWS];` — Part 18: secondary SDL3 pop-out conversation windows sharing AppState.
- `A11yFocus *focus;` — Part 22: keyboard focus ring and screen-reader tree.
- `static void main_wake_ui(void *userdata) {` — Runs on the network or storage thread: must stay thread-safe and non-blocking.
- `return;` — A wake-up is already queued; avoid flooding SDL's queue.
- `static void main_clay_error(Clay_ErrorData error) {` — Clay reports from inside every layout pass, so a persistent problem would repeat each frame: log each error type once per run.
- `SDL_SetRenderDrawBlendMode(m->renderer, SDL_BLENDMODE_BLEND);` — The modal backdrop is translucent.
- `SDL_SetRenderVSync(m->renderer, config->bench_frames > 0 ? 0 : 1);` — Benchmarks measure render cost, so they must not wait for the display.
- `m->app->window_w = w;` — The media viewer fits pictures to it.
- `ui_feed_restore_anchor(app, app->feed_anchor, &m->frame);` — Rows above the viewport changed height or a page was prepended: put the message the reader was looking at back in place.
- `ui_feed_scroll_to_bottom();` — Content height is only known after layout: scroll, then lay out again.
- `SDL_RenderPresent(m->renderer);` — macOS presents at the display rate even with vsync off, so the frame interval can be capped (e.g. 8.33 ms at 120 Hz).
- `FeedLayoutInfo info = ui_feed_layout_info(app, &m->frame);` — Feed the real row heights back (and page in more history near edges).
- `static void main_handle_press(MainCtx *m, const SDL_MouseButtonEvent *button) {` — A left press: controls first; otherwise it starts a text selection.
- `Clay_SetPointerState((Clay_Vector2){px, py}, true);` — Resolve the click against the layout the user is looking at.
- `app_handle_click(m->app, &hit);` — Focus it, then place the cursor below.
- `app_handle_click(m->app, &hit);` — Focus main or thread composer, then place caret.
- `static void main_update_input_drag(MainCtx *m, float x, float y) {` — While selecting in a text field: follow the pointer (the field scrolls with its cursor, so dragging past an end keeps revealing text).
- `static bool main_update_sidebar_drag(MainCtx *m, float x, float y) {` — Auto-scrolls `ChannelList` when dragging a sidebar row near its top/bottom 24 pt edge zone, returning true only when the scroll offset actually moved so idle edges cost 0% CPU.
- `static bool main_update_drag(MainCtx *m) {` — While dragging a sidebar row or selecting text: follows the pointer, scrolling when near/past an edge.
- `static void main_handle_release(MainCtx *m, const SDL_MouseButtonEvent *button) {` — Commits a sidebar drop (without extra edge-scroll on release), finishes feed/input selection drags, and restores the cursor immediately.
- `return false;` — No feed laid out (e.g. a modal replaced it).
- `ui_feed_scroll_by(step);` — Positive = towards older messages (up).
- `return;` — Events are drained once per loop iteration anyway.
- `if (event->type == SDL_EVENT_MOUSE_WHEEL && !m->app->viewer.is_open) {` — Nothing scrolls under it.
- `if (event->type == SDL_EVENT_KEY_DOWN && a11y_focus_handle_key(m->focus, m->app, &event->key)) {` — Part 22: F6 / Tab / Enter / Space / Esc for keyboard focus come first.
- `float scale = main_ui_scale(m->window);` — PIXEL_SIZE_CHANGED also fires on every plain resize. Only a real density change needs new font sizes and fresh text measurements.
- `static void main_log_startup(const MainCtx *m, double startup_ms, const GlyphAtlasStats *atla...` — Part 22: the cold-start report. app heap dirty malloc pages now minus right after SDL made the window: Clack's own CPU heap (the < 10 MB target), without what AppKit, Metal and the window server client keep. heap all dirty malloc pages; footprint: what the OS charges the process (GPU buffers included); RSS: shared pages included.
- `static void main_bench_memory_tick(MainCtx *m) {` — Part 22: --bench-memory: the workspace has had bench_memory_s seconds to sign in, sync and settle; report memory like --bench-startup and quit (unless --bench-idle is also set, in which case idle CPU measurement follows).
- `static void main_bench_idle_tick(MainCtx *m, bool got_event) {` — Measures total process CPU time (`plat_proc_cpu_ns`) and UI loop wakeups over `bench_idle_s` seconds after a settle window (default 20 s, or `bench_memory_s` when combined), sleeping on the exact deadline so the measurement introduces zero polling wakeups.
- `static int main_timed_wait_ms(const MainCtx *m) {` — Returns the exact remaining milliseconds until any active screenshot / `--bench-memory` / `--bench-idle` deadline (or `-1` when none), avoiding 50 ms polling during timed benchmarks.
- `static void main_bench_tick(MainCtx *m) {` — --bench-frames / --bench-startup: report timings and exit.
- `m->bench_start_ns = SDL_GetTicksNS();` — Skip the first (warm-up) frame.
- `static int main_prod_wait_ms(const MainCtx *m) {` — Part 14A: milliseconds until the soonest typing expiry or read-cursor flush in any workspace; -1 (block forever) when there is none, so an idle window still costs 0% CPU.
- `if (m->app->needs_redraw) {` — Part 22: paint the first frame before pumping any OS events. The first pump runs AppKit's window activation (~20 ms on macOS); the window is already on screen, so it can show content first.
- `static void main_update_screensaver(const MainCtx *m) {` — Both SDL calls return at once when nothing changed.
- `int wait_ms = main_min_wait_ms(IDLE_WAIT_MS, main_timed_wait_ms(m));` — Pure event-driven sleep (Part 7): block indefinitely (-1) when idle (or until the exact benchmark/timer deadline) so the process sits at 0.0% CPU, waking immediately via SDL_PushEvent when the network/storage/media threads enqueue frames or input occurs.
- `uint32_t emote_wait = m->app->prefs.reduced_motion ? UINT32_MAX : app_emoji_next_frame_ms(m->...` — Animated emotes on screen: sleep exactly until the next frame of the soonest one changes (still emotes and reduced motion cost nothing).
- `atomic_store(&g_wake_pending, false);` — Clear wake coalescing BEFORE draining queues (seq_cst): any frame pushed by the network thread after we inspect the queue is guaranteed to see g_wake_pending == false and push a fresh SDL_PushEvent.
- `workspaces_update(&m->workspaces, &m->frame);` — Rail clicks, "+", new sign-ins.
- `m->app->needs_redraw = true;` — Animation, emoji backlog or screenshot.
- `SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");` — SDL keeps the screen on by default, which on Wayland also stops the compositor from ever reporting idle. It must be set before SDL_Init: SDL 3.2 cannot take back its Wayland inhibitor (`SDL_DBus_ScreensaverInhibit(false)` reports success when it holds no D-Bus cookie, so `Wayland_SuspendScreenSaver` returns early).
- `bool is_explicit_account = config->user_name[0] != '\0' || config->has_explicit_server || con...` — Named on the command line: that one account, as before workspaces.
- `workspaces_update(&m->workspaces, &m->frame);` — The rail, before the first frame.
- `workspaces_open_link(&m->workspaces, str_from_cstr(config->open_link), &m->frame);` — Part 14A: a clack:// permalink from the command line / URL handler.
- `crypto_wipe(config.stdin_password, sizeof(config.stdin_password));` — The workspace took its copy of a --password-stdin password (and wipes it once used); drop this one now.

## `self_check.c`
- **File overview:** `clack --self-check`, run by `tools/package/verify-*` on clean machines. A missing FFmpeg library or `locales/` folder does not stop the app from starting, so a plain launch test would pass on a broken package.

## `workspaces.c`
- **File overview:** The workspaces of one window (Part 13). See workspaces.h.
- **File overview:** Isolation: every workspace is its own AppState, opened from its own AppConfig, so its database ("clack-<user>@<host>-<port>.db"), media cache ("<db>-media"), search index (inside that database) and keychain items ("<user>@<host:port>") never overlap with another's. Two workspaces may not be the same account: is_account_open_elsewhere() refuses a second session on the same files, and ws_record() refuses a second entry with the same (hub identity, user id) reached through another address.
- `static bool ws_same_account(const AppConfig *a, const AppConfig *b) {` — Sessions
- `title[0] = '\0';` — A long title is just cut short; that is fine.
- `app->notify.os = ws->os;` — Borrowed: workspaces_close() destroys it.
- `return;` — The window always keeps one workspace.
- `static void ws_load_list(Workspaces *ws) {` — Open / close
- `crypto_wipe(ws->base.stdin_password, sizeof(ws->base.stdin_password));` — Part 22: a --password-stdin password belongs to the --name account only; workspaces opened later from `base` never see it.
- `bool is_headless_run = config->bench_frames > 0 || config->bench_startup || config->bench_mem...` — Benchmarks and screenshots measure one workspace, as before Part 13.
- `ws->os = NULL;` — Best effort: the app works without banners or a tray.
- `void workspaces_drain(Workspaces *ws) {` — Events
- `ws->apps[i]->needs_redraw = false;` — Not drawn; its tile may change.
- `static void ws_switch(Workspaces *ws, uint32_t index, Arena *frame) {` — Leaves the feed where it was (Clay's scroll state is per element id, so it is shared by all workspaces): the outgoing feed's anchor is saved, the incoming one restored on the next frame.
- `app_prefs_init(app);` — Picks up a theme or zoom changed in another workspace.
- `static void ws_raise_window(SDL_Window *window) {` — On Windows `SDL_RaiseWindow` leaves a minimized window minimized, so it is restored first. Only then: restoring a maximized window would shrink it.
- `static void ws_apply_tray(Workspaces *ws, OsNotifyAction action) {` — Tray menu actions apply to the whole window (every workspace).
- `static void ws_update_badge(Workspaces *ws) {` — The Dock badge: unread mentions and direct messages across workspaces.
- `ws->apps[i]->needs_redraw = false;` — Not drawn.
- `while (uri.len > 0 && (uri.ptr[uri.len - 1u] == '\n' || uri.ptr[uri.len - 1u] == '\r')) {` — Drops and OS URL events may end with a newline; nothing else is trimmed.
- `bool is_drop = event->type == SDL_EVENT_DROP_TEXT || event->type == SDL_EVENT_DROP_FILE;` — Part 14A: a dropped clack:// link (or, on macOS, the URL handler, which SDL delivers as a dropped file) is a permalink, never a path.
- `static void ws_save_list(Workspaces *ws) {` — Update: rail clicks, "+", closing, recording identities, the rail model
- `static void ws_record(Workspaces *ws, uint32_t index) {` — A signed-in workspace joins the saved list (or updates its name there).
- `return;` — Refused once (a duplicate): not retried.
- `return;` — Nothing new.
- `ws->is_listed[index] = true;` — Decided either way; not retried every frame.
- `if (err == ERR_ALREADY_EXISTS) {` — The same account through a second address: one session is enough.
- `ws_update_title(ws);` — The workspace's name may have arrived.

## `workspaces.h`
- `typedef struct {` — Part 13: the workspaces of one window. Each is a complete AppState (its own transport, store, media cache and worker, directory, message window, E2EE and group state, drafts, outbox and keychain namespace). Only the active one is drawn and receives input; every one keeps its connection and drains its events in the background.
- `typedef struct {` — Wiring layer (like main.c): the only place that holds several AppStates.
- `bool is_listed[APP_MAX_WORKSPACES];` — Its (hub identity, user id) is saved.
- `WorkspaceList list;` — Mirror of the "workspaces" file.
- `AppConfig base;` — The command line, without an account.
- `struct OsNotify *os;` — Part 15: banners, Dock badge, tray. One per window, lent to every workspace (app->notify.os); NULL when headless or unavailable.
- `ErrCode workspaces_open(Workspaces *ws, const AppConfig *config, bool is_explicit_account, SD...` — Opens the saved workspaces, or the one account in `config` when the command line names one (--name, --server, --db) or nothing is saved yet.
- `void workspaces_drain(Workspaces *ws);` — Drains every workspace's queues. Background traffic that changes the Activity Bar (unread, status) asks the active one to redraw.
- `bool workspaces_needs_display_on(const Workspaces *ws);` — A call, a huddle or a playing video in any workspace: the screen must not turn off.
- `void workspaces_handle_event(Workspaces *ws, const SDL_Event *event, Arena *frame);` — Routes an SDL event: Cmd/Ctrl+1..9 switches; file dialog results go to the workspace that asked; everything else to the active one.
- `void workspaces_update(Workspaces *ws, Arena *frame);` — After input and events: applies rail clicks, "+", closes, records newly signed-in workspaces, and fills the active workspace's rail model.
- `int64_t workspaces_next_deadline_ms(const Workspaces *ws);` — Part 14A: monotonic deadline (SDL_GetTicks ms) of the soonest typing expiry or coalesced read cursor in any workspace; -1 when idle.
- `void workspaces_open_link(Workspaces *ws, StrSlice uri, Arena *frame);` — Opens a clack:// permalink in the workspace whose pinned hub fingerprint it names, switching to it. Malformed links and unknown hubs are ignored: nothing connects, joins or sends because of a link.

