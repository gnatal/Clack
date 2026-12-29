# `src/ui/platform/` Notes

UI-side OS integration: notifications and accessibility.

## `a11y.c`
- `static ClayElementInfo s_elements[A11Y_MAX_ELEMENTS];` — Main thread only: rebuilt each time the tree is.
- `static const A11yPaneRoot PANE_ROOTS[] = {` — Checked in this order: a dialog floats above everything else.
- `static const char *a11y_fallback_label(UiHitKind kind) {` — Icon-only controls draw no text: give the common ones a name.
- `while (take > 0 && ((unsigned char)text.chars[take] & 0xC0u) == 0x80u) {` — Never split a UTF-8 sequence: back up to a lead byte.
- `static A11yNode *a11y_owner(A11yTree *tree, uint32_t control_count, Clay_BoundingBox text) {` — The smallest control drawn around the text's centre.
- `static void a11y_add_text(A11yTree *tree, const A11yPanes *panes, const Clay_RenderCommandArr...` — Text inside a control labels it; other text becomes static-text nodes, with wrapped lines of one paragraph merged.
- `h = (h ^ p[i]) * 1099511628211ull;` — FNV-1a: change detection only.
- `snprintf(n->label, sizeof(n->label), "%s", a11y_fallback_label(n->hit.kind));` — Translations are capped at 512 bytes; the label buffer is smaller.
- `static bool a11y_is_focusable(const A11yTree *tree, const A11yNode *n) {` — Controls only (static text is read, not focused); a dialog traps focus.
- `int32_t count = (int32_t)tree->count;` — Controls are first in the array, in document order.

## `a11y.h`
- **File overview:** Part 22: a semantic tree of the current frame, for keyboard focus navigation and the OS screen-reader bridges (platform/plat_a11y.h).
- `#include <stdbool.h>` — It is derived from the layout, not declared per widget: every element with an id whose hit-test kind is an action becomes a focusable node (button, tab, text field), labelled by the text drawn inside it. Text outside controls becomes static-text nodes so a screen reader can read the channel. Pane membership (sidebar, feed, composer, side panel, dialog) drives F6.
- `A11Y_PANE_SIDE,` — Thread panel or member list.
- `A11Y_PANE_DIALOG,` — An open dialog traps focus.
- `uint32_t id;` — Clay element id hash (0 for static text).
- `uint64_t hash;` — Changes when roles, labels or positions change.
- `UiHit ui_hit_for_element(Clay_ElementId id);` — Classifies an element for the tree (view.c owns the id -> hit mapping).
- `int32_t a11y_tree_find(const A11yTree *tree, uint32_t id);` — -1 when absent.
- `uint32_t a11y_next_focus(const A11yTree *tree, uint32_t current_id, bool is_backwards);` — The next focusable node after current_id (0 = from the start), wrapping, kept inside the dialog when one is open. 0 when nothing is focusable.
- `uint32_t a11y_next_pane(const A11yTree *tree, uint32_t current_id, bool is_backwards);` — The first focusable node of the next pane that has one (F6).

## `a11y_focus.c`
- `#define A11Y_SR_POLL_MS 1000u` — How often to ask whether VoiceOver runs.
- `A11yTree *tree;` — Heap: ~130 KB, only once focus mode or a screen reader needs it.
- `Clay_RenderCommandArray commands;` — Of the last frame; valid until the next layout.
- `f->is_active = false;` — Typing goes to the field now.
- `static bool a11y_focus_tab_starts(const AppState *state) {` — Tab from the composer starts focus mode only when Tab has no other job there: an empty composer has no autocomplete to accept.
- `return;` — VoiceOver only hears about real changes.
- `return;` — The common case costs nothing.
- `f->focus_id = a11y_next_focus(tree, 0, false);` — The control went away (its dialog closed): stay in the pane.

## `a11y_focus.h`
- **File overview:** Part 22: keyboard focus navigation and the screen-reader feed, for one window. Keys: F6 / Shift+F6 next / previous pane (sidebar, feed, composer, side panel); inside a dialog, its first control. Tab / Shift+Tab next / previous control while focus mode is on (Tab from an empty composer turns it on). Enter / Space press the focused control; a text field takes the typing cursor and focus mode ends. Escape leave focus mode (the composer types again). A mouse press also ends focus mode, like :focus-visible on the web.
- `void a11y_focus_after_render(A11yFocus *focus, AppState *state, SDL_Renderer *renderer, UiTex...` — After the frame is drawn, before present: rebuilds the tree when focus mode is on or a screen reader runs, draws the ring, publishes changes.
- `bool a11y_focus_handle_key(A11yFocus *focus, AppState *state, const SDL_KeyboardEvent *key);` — True when the key was consumed.
- `bool a11y_focus_swallows_text(A11yFocus *focus, const SDL_TextInputEvent *text);` — The Space that pressed a control must not also be typed.
- `void a11y_focus_poll_screen_reader(A11yFocus *focus, AppState *state);` — A press VoiceOver made on one of our elements.

## `os_notify.c`
- `#define OS_NOTIFY_WIN_ICON_MS    10000u` — Windows: the banner's notification-area icon is removed this long after the last banner (the toast stays in the Action Center).
- `#define OS_NOTIFY_SOUND_SAMPLES  (OS_NOTIFY_SOUND_RATE / 4)` — 250 ms.
- `PlatChild children[OS_NOTIFY_MAX_CHILDREN];` — macOS / Linux banner helpers.
- `bool has_win_icon;` — Windows banner icon is shown.
- `static void os_notify_reap(OsNotify *n) {` — Helper processes (macOS, Linux)
- `static void os_notify_spawn(OsNotify *n, const char *const argv[]) {` — argv goes to the helper as-is through posix_spawnp: no shell ever parses it, so message text can never become a command.
- `(void)plat_spawn(argv, &n->children[i]);` — Helper missing: no banner.
- `}` — Helpers still running: drop this banner rather than pile up.
- `#if defined(_WIN32)` — Windows banners: a notification-area balloon, shown by Windows 10/11 as a toast. Plain Win32 (Shell_NotifyIconW): no helper process, no COM.
- `static HICON os_notify_win_make_badge_icon(uint32_t count) {` — Draws a 16x16 taskbar overlay badge icon with a red circle and unread dot/number.
- `static void os_notify_widen(const char *utf8, wchar_t *out, int cap) {` — UTF-8 -> UTF-16 into a fixed field, cut to fit without splitting a surrogate pair. The input is already cleaned (valid UTF-8, no controls).
- `len--;` — A lone high surrogate.
- `nid.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));` — The executable's own icon (resource 1) when it has one.
- `nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;` — Clack plays its own chime.
- `const char *argv[] = {"osascript", "-e", "on run argv", "-e",` — The script reads its text from argv: nothing typed by anyone is ever parsed as AppleScript.
- `const char *argv[] = {"notify-send", "--app-name=Clack", "--", title, body, NULL};` — libnotify's helper; "--" ends its options, so text is never a flag.
- `static void os_notify_fill_chime(float *samples, int count) {` — Sound
- `static void os_notify_fill_chime(float *samples, int count) {` — Two short sine tones with a soft attack and decay: a quiet "ding-dong".
- `return;` — Still chiming.
- `#if defined(__APPLE__)` — Badge, attention, tray
- `static void os_notify_dock_badge(const char *label) {` — [[NSApp dockTile] setBadgeLabel:label] through the Objective-C runtime.
- `static void os_notify_post(OsNotify *notify, OsNotifyAction action) {` — Tray callbacks run on the main thread; they only record the action and wake the event loop, which applies it in workspaces_tick().
- `static SDL_Surface *os_notify_tray_icon(void) {` — A 16x16 rounded "C" tile, drawn here so no image file is needed.
- `return;` — No tray on this desktop.
- `SDL_InsertTrayEntryAt(menu, -1, NULL, SDL_TRAYENTRY_BUTTON);` — Separator.

## `os_notify.h`
- `typedef struct OsNotify OsNotify;` — Part 15: the operating system side of notifications. One per window (owned by workspaces.c, borrowed by every AppState): banners: macOS `osascript`, Linux `notify-send`, launched with posix_spawn and an argv array (never a shell, so message text can never become a command); Windows: a notification-area balloon that Windows 10/11 shows as a toast (Shell_NotifyIconW, Part 17); the Dock badge (macOS) and attention request (all: taskbar flash); a tray icon (SDL3) with Show, Do Not Disturb and Quit; a short synthesized alert sound (no audio files to ship or parse); how long the whole system has been idle, where the OS tells us. Everything is best effort: a missing helper or tray just does nothing.
- `OS_NOTIFY_ACTION_SHOW,` — Tray: bring the window forward.
- `OS_NOTIFY_ACTION_TOGGLE_DND,` — Tray: snooze notifications for an hour / resume.
- `OS_NOTIFY_ACTION_OPEN_TARGET,` — Part 20: notification banner clicked -> jump to message.
- `typedef void (*OsNotifyWakeFn)(void *userdata);` — Called from tray callbacks so a sleeping event loop wakes up to poll.
- `void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget target);` — Title and body are UTF-8; control characters are dropped and both are shortened. At most one banner per second (the rest are coalesced away).
- `void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget tar...` — Part 20: banner with click-to-message target routing.
- `void os_notify_on_target_clicked(OsNotify *notify, OsNotifyTarget target);` — Records a clicked notification target and wakes the event loop.
- `bool os_notify_take_target(OsNotify *notify, OsNotifyTarget *out_target);` — Retrieves and clears the clicked target when OS_NOTIFY_ACTION_OPEN_TARGET fires.
- `void os_notify_attention(OsNotify *notify);` — Bounces the Dock icon / flashes the taskbar entry until focused.
- `void os_notify_set_badge(OsNotify *notify, uint32_t count);` — 0 clears the badge. Also updates the tray tooltip.
- `OsNotifyAction os_notify_poll(OsNotify *notify);` — Reaps finished helper processes; returns the next tray action.
- `int64_t os_notify_system_idle_ms(void);` — Milliseconds since the last keyboard/mouse input anywhere; -1 when the platform does not say (see platform/plat_idle.h). May take a D-Bus round trip on Linux: call it rarely. Counts from `os_notify_create` at the earliest on Wayland.
