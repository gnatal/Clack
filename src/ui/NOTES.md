# `src/ui/` Notes

Extracted code comments for `src/ui/`, anchored by file and nearby symbol.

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

## `account_file.c`
- `static bool account_ipv6_is_valid(StrSlice host) {` — An IPv6 literal (without brackets): hex digits, ':' and at most one "::" shape is left to getaddrinfo; we only bound the alphabet and length. An embedded IPv4 tail ("::ffff:1.2.3.4") is allowed. No zone ids ('%').
- `static bool account_host_is_valid(StrSlice host) {` — Hostnames and IPv4 literals (letters, digits, '.' and '-'), or an IPv6 literal. Neither can contain '/' or form a path.
- `static bool account_port_parse(StrSlice text, uint16_t *out_port) {` — 1-65535, digits only (no sign, no spaces, at most 5 digits).
- `const char *close = memchr(text.ptr, ']', text.len);` — "[v6]:port": the brackets are mandatory around an IPv6 literal.
- `return false;` — "[name]:port" is not an IPv6 literal.
- `return false;` — A bare IPv6 literal is ambiguous: use brackets.
- `static StrSlice account_next_line(StrSlice *rest) {` — The next line of `*rest` (without its '\n'), advancing past it.
- `return false;` — Anything after the second line: not our file.
- `memcpy(ref.user_name, name.ptr, name.len);` — proto_user_name_is_valid bounds it.
- `return ERR_INVALID_ARG;` — Checked before reading: never load a huge file.
- `char host[NET_MAX_HOST_BYTES + 1];` — One cache per (account, server): ids from different hubs must never mix. Behind the "clack-" prefix, the validated parts cannot form "..". IPv6 colons become '_' (':' is not allowed in Windows file names).

## `account_file.h`
- `#define ACCOUNT_FILE_NAME      "last-account"` — Which account Clack opens when it starts: the last one that signed in. The file ("last-account" in the user data directory) holds two lines,
- `#define ACCOUNT_FILE_NAME      "last-account"` — alice chat.example.org:7200
- `#define ACCOUNT_FILE_NAME      "last-account"` — and nothing else. A user name and a server address are not secrets (both show in the app to everyone on that server); the session token stays in the OS keychain. The file is treated as untrusted input on load: every field is validated exactly like the command line's --name and --server.
- `bool account_endpoint_parse(StrSlice text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *out_p...` — "host:port" (a hostname or IPv4 literal: letters, digits, '.', '-') or "[v6]:port" (an IPv6 literal in brackets), with a port 1-65535. Whitespace around it is ignored. The host is stored without brackets. False leaves outputs alone.
- `#define ACCOUNT_ENDPOINT_MAX_BYTES (NET_MAX_HOST_BYTES + 9u)` — The canonical text of an endpoint: "host:port" or "[v6]:port".
- `bool account_file_parse(StrSlice contents, AccountRef *out_ref);` — The file's contents. Parse is strict: exactly two valid lines (a final newline is optional). Format writes the canonical form.
- `ErrCode account_file_load(const char *path, AccountRef *out_ref);` — ERR_NOT_FOUND when there is no file; ERR_INVALID_ARG when it is not valid.
- `ErrCode account_file_save(const char *path, const AccountRef *ref);` — Writes a temporary file, then renames it over `path`: a crash never leaves a half-written file.
- `ErrCode account_db_path(const char *data_dir, const AccountRef *ref, char *out, size_t cap);` — The local history file of an account on a server, inside data_dir (which ends with a path separator, as SDL_GetPrefPath returns it). Name and host are validated, so neither can contain '/' or form "..".

## `app.c`
- `#define APP_HEIGHT_EPSILON 0.5f` — Heights within this many points count as unchanged (sub-pixel jitter).
- `void app_notice(AppState *state, const char *fmt, ...) {` — Small helpers
- `return str_make(buf, unicode_sanitize(text, buf, cap));` — Never longer than the input, so a PROTO_MAX_TEXT_BYTES buffer fits.
- `void app_mark_read(AppState *state, DirChannel *channel) {` — Marks everything in the active channel as read, in memory and on disk.
- `return;` — "Mark unread from here" keeps it unread while it stays open.
- `app_notify_on_channel_open(state, channel);` — Part 15: its mentions are read now.
- `mw_reset(&state->window, channel_id);` — The "View / Channel arena" reset.
- `app_prod_on_channel_switch(state, channel);` — Divider watermark, before reading.
- `app_channels_on_channel_switch(state);` — Part 16: that channel's documents.
- `app_switch_channel(state, channel_id);` — Its LATEST request is superseded below.
- `state->window.has_newer = channel->last_message_id > message_id;` — The page that ends with the message; newer ones load as the feed scrolls.
- `static uint64_t app_dm_peer(const AppState *state, const NetEvent *evt) {` — Network events -> state (the reducer)
- `static uint64_t app_dm_peer(const AppState *state, const NetEvent *evt) {` — A DM names its two users; the peer is whichever one is not us (both are us in notes to self). 0 when we are not one of them: never shown.
- `static DirChannel *app_store_channel(AppState *state, const NetEvent *evt, bool *out_is_pendi...` — Files the channel (or DM) in the directory and the local database.
- `if (dir_upsert_group_dm(&state->dir, id, &channel) != ERR_OK) {` — Part 20: persist Group DMs in encrypted local SQLite so they appear immediately on launch before hub sync.
- `channel->is_group_dm = false;` — A converted group DM is a private #channel now.
- `static void app_copy_channel_meta(DirChannel *channel, const NetEvent *evt) {` — Part 16 fields of CHANNEL: what the header, browser and documents show.
- `if (channel->sync != CHANNEL_SYNC_IN_FLIGHT) {` — One backfill at a time per channel: two overlapping syncs could interleave pages with live messages and break id ordering.
- `if (is_pending) {` — Part 22 fix: a channel shown only because nothing was open yet (#general arriving first) keeps --channel pending, so the wanted one still opens when its CHANNEL arrives on a first launch.
- `NetCommand cmd = {0};` — The hub creates it (or re-announces it); app_on_channel switches.
- `static void app_show_message(AppState *state, const NetEvent *evt, bool was_at_bottom) {` — Adds a message to the loaded window if it belongs there.
- `return;` — The window is scrolled into history; the DB has it.
- `window->has_newer = true;` — Trimming the top would move what the reader is looking at; leave the newest messages in the database until they scroll down.
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.
- `if (channel == NULL || id <= channel->last_message_id) {` — Per channel the hub delivers strictly increasing ids, so anything at or below the watermark is a duplicate (e.g. a resent backfill page).
- `return;` — Shown in the "Add emote" dialog.
- `return;` — Sign-in refusals reopen the sign-in dialog.
- `for (size_t i = 0; i < state->dir.channel_count; i++) {` — A new connection starts unsynced everywhere, and presence is unknown.
- `app_account_on_welcome(state, evt);` — Before publishing: may defer it.
- `if (!app_emoji_on_blob(state, evt) && !app_profile_on_blob(state, evt)) {` — Emotes, avatars and attachments share blob downloads; each claims its own.
- `app_media_on_net_event(state, evt);` — May take ownership of fetched bytes.
- `static void app_merge_page(AppState *state, const StorePage *page, MwTrimSide side) {` — Database pages -> message window
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.
- `state->should_scroll_to_bottom = true;` — A search jump: the hit is the last row.
- `window->has_older = false;` — Allow rows below the current first id.
- `static Arena scratch = {0};` — Anchor capture needs a little scratch memory; reuse a static arena so this never allocates per call.
- `static bool app_store_heights(AppState *state, const FeedLayoutInfo *info) {` — Feed: measured heights and paging
- `return;` — The welcome screen: no feed, no media, no store.
- `state->needs_redraw = true;` — Estimates were replaced by real heights: lay out again, keeping either the bottom or the first visible message in place.
- `static void app_on_stored_user(const DbUser *user, void *userdata) {` — Lifecycle
- `static void app_take_session(AppState *state, const DbSession *session) {` — What the session record says about the account (secrets included).
- `static ErrCode app_forget_hub_key(AppState *state, DbContext *db, DbSession *session) {` — --forget-hub-key: the operator confirmed a new hub identity; trust the next one seen (it is pinned again on first contact).
- `static ErrCode app_check_session(AppState *state, DbContext *db, DbSession *out_session) {` — A history file belongs to one account on one server: ids from another hub would collide.
- `static ErrCode app_open_storage(AppState *state, DbSession *out_session, AppWakeFn wake_fn,` — Synchronous: runs once at startup, before the window loop (like Part 1's history load). Afterwards the DbContext belongs to the store thread.
- `ErrCode err = app_storage_open(state, &db);` — Encrypted at rest (Part 10).
- `err = db_load_pins(db, app_prod_on_stored_pin, state);` — Part 14A: offline pin badge.
- `err = db_load_channel_prefs(db, app_notify_on_stored_prefs, state);` — Part 15.
- `db_close(&db);` — No-op once the store owns it.
- `static void app_open_first_channel(AppState *state) {` — --channel if cached (else open it once the hub announces it), then #general, then whatever comes first.
- `static ErrCode app_init_base(AppState *state, const AppConfig *config, SDL_Renderer *renderer...` — Everything that does not depend on an account: the welcome screen needs only this.
- `state->unfurl_cache = calloc(APP_UNFURL_CACHE_CAP, sizeof(AppUnfurlEntry));` — Drafts and the offline outbox grow on first use (Part 22).
- `state->next_client_nonce = clack_read_u64_le(seed) & ((1ull << 48) - 1ull);` — Keep top bits clear so increments never wrap to 0 in practice.
- `static ErrCode app_open_account(AppState *state, NetCredentials *creds) {` — The account in state->config: its history, media cache and network.
- `app_open_first_channel(state);` — Cached history shows before the hub answers.
- `app_auth_open_welcome(state, "");` — Nobody has signed in on this computer yet.
- `app_draft_save_active(state);` — Save active drafts before stopping storage; stop network first so no new messages arrive.
- `app_profile_shutdown(state);` — Before the media worker its jobs use.
- `crypto_wipe(&state->db_key, sizeof(state->db_key));` — The store no longer reads pages.
- `uint32_t app_media_user_event_type(void) {` — One SDL event type for every workspace's file dialogs (registered once).
- `typedef struct {` — What ties an AppState to main.c's workspace list survives an account switch inside the same workspace (the state itself is reset).
- `OsNotify *os;` — Part 15: the window's banners, badge and tray (borrowed).
- `static void app_remove_if_present(const char *path, const char *suffix) {` — Removes `path` if it exists (an empty directory, or a file).
- `SDL_RemovePath(full);` — Fails harmlessly when absent (or a non-empty directory).
- `if (!state->has_account || state->self_user_id != 0 || state->config.has_explicit_db) {` — Only files this run created for an account that never signed in: a user id on file means it did, and its history is never touched.
- `app_shutdown(state);` — Closes the database first.
- `app_remove_if_present(db_path, "-media");` — Empty: nothing was ever downloaded.
- `AppConfig next = *config;` — Copies first: `config` may point into the state about to be reset.
- `uint32_t media_event_type = state->media_event_type;` — SDL event types are never freed.

## `app.h`
- `#define APP_MAX_EVENTS_PER_DRAIN 2048u` — AppState is owned by the main thread. Other threads never touch it: the network and storage threads only exchange messages through queues, which app_drain_events() folds into this state once per loop iteration.
- `#define APP_MAX_EVENTS_PER_DRAIN 2048u` — app.c / the app_*.c files are the wiring layer (CLAUDE.md §2): the only UI files allowed to talk to the transport and the store. Components only read AppState.
- `#define APP_MAX_EVENTS_PER_DRAIN 2048u` — Bounds the work done per frame when a burst of events arrives; the rest is handled on the next iteration without waiting for input.
- `char user_name[PROTO_MAX_NAME_BYTES + 1];` — The account and server. An empty user_name means none is chosen yet: the app opens on the welcome screen (sign in / create an account).
- `bool has_explicit_server;` — --server was given.
- `1];` — Optional: open this channel first.
- `bool has_explicit_db;` — --db: this window is bound to one account.
- `char data_dir[APP_MAX_PATH_BYTES];` — The user data directory (ends with a separator) and the file naming the last account that signed in (ui/account_file.h).
- `const char *font_path;` — Borrowed from argv; may be NULL.
- `const char *screenshot_path;` — Borrowed from argv; may be NULL.
- `bench_frames;` — > 0: render this many frames back to back, report, exit.
- `uint32_t cache_max_mb;` — Part 18: --cache-max-mb (0 = default 1024 MiB).
- `bool bench_startup;` — Render first frame, log cold-start latency, exit (Part
- `uint32_t bench_memory_s;` — 7). Part 22: --bench-memory <s>: log memory s seconds after start, exit.
- `bool has_password_stdin_flag;` — Part 22: --password-stdin (benchmarks and scripted smoke tests): the password read from standard input, used once to sign in as --name when there is no saved session, then wiped. SECRET: never logged.
- `bool use_keychain;` — Part 5. Without the keychain, session tokens live in memory only and every start asks for the password again.
- `should_forget_hub_key;` — --forget-hub-key: trust a new hub identity once.
- `bool use_tls;` — Part 13: native TLS 1.3 under the pinned-identity handshake. The CA file is optional (system roots otherwise); never a secret.
- `char open_link[PERMALINK_MAX_URI_BYTES + 1];` — Part 14A: a clack:// permalink to open once the window is up (--open or a bare clack:// argument). Validated again before use; never causes a connection to a hub that is not already configured.
- `typedef enum {` — A workspace tile's status dot (the Activity Bar).
- `CONN_STATUS_CONNECTING,` — Dialling (or waiting to retry).
- `CONN_STATUS_AUTHENTICATING,` — Encrypted; AUTH sent, waiting for WELCOME.
- `CONN_STATUS_REFUSED,` — The hub rejected our name or token; no retries.
- `CONN_STATUS_SIGNED_OUT,` — No session: waiting for a password (not connected).
- `#define APP_MAX_WORKSPACES 9u` — Part 13: what the hub says about itself (WORKSPACE_INFO), and the Activity Bar model main.c fills in for the window's active workspace.
- `uint32_t features;` — ProtoFeature bits.
- `uint8_t profile_field_count;` — Part 15: admin-defined profile fields (labels, in order).
- `uint8_t compliance_flags;` — Part 21 (v19). Any compliance flag, or a policy whose signature did not verify, shows the permanent shield badge in every channel header.
- `char initials[8];` — One or two characters (UTF-8) for the tile.
- `bool can_add;` — Fewer than APP_MAX_WORKSPACES open.
- `MODAL_NEW_DM,` — Type a user name to open direct messages with them.
- `MODAL_ADD_EMOTE,` — Name a custom emote, then pick its image file.
- `MODAL_SIGN_IN,` — The full-window welcome screen: sign in, create an account,
- `MODAL_PROFILE,` — reset.
- `MODAL_PROFILE,` — Our display name, status, bio and avatar.
- `MODAL_CALL_DEVICES,` — Microphone, speaker, webcam & Relay-Only privacy
- `MODAL_SEARCH,` — settings (Part 6).
- `MODAL_SEARCH,` — Local full-text search over every stored message (Part 10).
- `MODAL_MEMBERS,` — Channel members: leave, or remove someone (creator).
- `MODAL_REMIND,` — Part 14B: remind me presets + custom time.
- `MODAL_SCHEDULE_CUSTOM,` — Part 14B: custom "Send Later" delivery time.
- `MODAL_FORWARD,` — Part 14B: forward message to channel / DM.
- `MODAL_CREATE_SNIPPET,` — Part 14B: syntax-highlighted code/text snippet.
- `MODAL_TRANSLATE_NOTICE,` — Part 14B: opt-in privacy notice & LibreTranslate
- `MODAL_STATUS,` — config.
- `MODAL_STATUS,` — Part 15: emoji status, text and when it clears.
- `MODAL_DEVICE_LINK,` — Part 15: link this device / approve a new one (SAS).
- `MODAL_CHANNEL_NOTIFY,` — Part 15: this channel's notification level and mute.
- `MODAL_CHANNELS,` — Part 16: AppChannels.view says which (browser, details,
- `MODAL_QUICK_SWITCHER,` — docs...).
- `MODAL_QUICK_SWITCHER,` — Part 18: VS Code Command Palette-style Quick Switcher
- `MODAL_SHORTCUTS,` — (Cmd+K).
- `MODAL_SHORTCUTS,` — Part 18: Keyboard Shortcut Cheat Sheet (Cmd+/).
- `MODAL_FILES_BROWSER,` — Part 18: Shared Files Browser filterable by kind.
- `MODAL_ADMIN,` — Part 21: the Admin Console (AppAdmin.tab says which page).
- `MODAL_REPORT,` — Part 21: report a message to the workspace admins.
- `typedef enum {` — Tabs inside the Preferences / Settings dialog (Part 11, MODAL_PROFILE).
- `SETTINGS_TAB_NOTIFICATIONS = 5,` — Part 15.
- `SETTINGS_TAB_SECURITY = 6,` — Part 15: password, 2FA, key backup, devices.
- `SETTINGS_TAB_ABOUT = 7,` — Part 22: language, version, signed updates.
- `uint64_t self_user_id;` — 0 until known (session file or WELCOME).
- `uint64_t active_channel_id;` — 0 = none yet.
- `MessageWindow window;` — Loaded slice of the active channel.
- `uint64_t next_client_nonce;` — Monotonic non-zero nonce for optimistic sends
- `uint32_t page_request_id;` — (Part 7).
- `InputEdit input;` — Message composer.
- `uint32_t modal_focus;` — Which of modal_inputs the keyboard edits.
- `char add_emote_name[EMOJI_MAX_NAME_BYTES + 1];` — The name being added.
- `uint8_t add_emote_sha256[ATTACH_SHA256_BYTES];` — Its image, once uploading.
- `1];` — Open it once the hub confirms.
- `uint64_t pending_dm_user_id;` — Open the DM with this user once the hub
- `bool pending_group_dm;` — announces it.
- `bool pending_group_dm;` — Part 16: open the next group DM the hub announces.
- `has_backlog;` — Events left undrained; run the loop again without waiting.
- `SDL_Renderer` — Media (Part 3, app_media.c).
- `*renderer;` — Borrowed from main: textures for thumbnails and video.
- `uint32_t preparing_uploads;` — Files being read and hashed by the worker.
- `uint32_t media_event_type;` — SDL user event carrying file dialog results.
- `float window_w;` — Layout size in points, set by main before each layout.
- `EmoteTable emotes;` — Emoji (Part 4, app_emoji.c).
- `bool picker_in_thread;` — True when picker was opened from the thread panel.
- `uint32_t picker_category;` — EmojiCategory, or EMOJI_CAT_COUNT for custom.
- `uint64_t picker_message_id;` — != 0: the picker adds a reaction to it.
- `uint32_t autocomplete_index;` — Highlighted suggestion.
- `size_t autocomplete_dismissed_at;` — ':' offset Esc closed (SIZE_MAX = none).
- `bool needs_reaction_refresh;` — Re-read reactions of the loaded window.
- `bool needs_thread_reaction_refresh;` — Re-read reactions of the open thread
- `AppAccount account;` — window.
- `AppAccount account;` — Accounts and profiles (Part 5, app_auth.c and app_profile.c).
- `bool has_account;` — An account's local history, media cache and network are open. False only on the welcome screen before anyone has signed in.
- `AuthMode auth_mode;` — The welcome screen's form.
- `AppCall call;` — Calls (Part 6, app_call.c) & Group Huddles (Part 19, app_huddle.c).
- `AppE2ee e2ee;` — E2EE identity & 1:1 DM encryption (Part 9, app_e2ee.c).
- `AppGroup group;` — Group E2EE (Part 10, app_group.c) and local search (app_search.c).
- `uint64_t jump_to_message_id;` — Ask the hub to re-send a page around this message once it is loaded.
- `FeedSelection selection;` — Text selected in the feed (app_text_input.c).
- `bool is_input_dragging;` — Mouse held after pressing in the focused field.
- `UiPrefs prefs;` — Part 11: VS Code theme engine & Preferences.
- `bool show_format_toolbar;` — Part 12: Threads, Edit/Delete, Formatting Toolbar, Drafts, Outbox, Unfurling.
- `AppDraft *drafts;` — Part 22: both grow on demand (core/grow.h) up to their APP_MAX_* cap; NULL until the first draft / queued message.
- `AppUnfurlEntry *unfurl_cache;` — Heap array of APP_UNFURL_CACHE_CAP.
- `AppWorkspaceInfo workspace;` — Part 13: multi-workspace. Each AppState is one workspace session; main.c owns the list, the rail model and switching.
- `AppProductivity prod;` — Part 14A: pins, unreads, typing, receipts.
- `AppNotify notify;` — Part 15: notifications, presence, groups, Activity; account security.
- `AppChannels *chan;` — Part 16: channels, group DMs, guests, sidebar layout, documents.
- `AppAdmin *admin;` — Part 21: Admin Console, report dialog (heap, app_admin.c).
- `AppPolish *polish;` — Part 22: updater, languages, keyboard focus (heap, app_polish.c).
- `QsResults quick_switcher;` — Part 18: Quick Switcher, Back/Forward nav history, Pop-Out windows, Files Browser, Clips & GIF.
- `int8_t files_kind_filter;` — -1 = all; 0..3 = AttachKind.
- `gif_picker_enabled;` — Opt-in GIF picker tab (off by default for privacy).
- `ActivityRail rail;` — Filled by main before every layout.
- `uint32_t requested_workspace;` — 1-based tile index clicked; 0 = none.
- `bool wants_add_workspace;` — The rail's "+".
- `bool wants_close_workspace;` — Esc on an added workspace's welcome screen.
- `bool is_added_workspace;` — Opened with "+" (closing it is allowed).
- `FeedAnchor saved_feed_anchor;` — Where the feed was when switched away.
- `bool (*is_account_open_elsewhere)(const struct AppState *self,` — Set by main.c: true when another open workspace already uses this account (same user and server), so two sessions never share files.
- `PageCipherKey db_key;` — Part 10: seals every page of the local database (app_storage.c). SECRET. Must outlive the store thread, which uses it until store_stop.
- `void (*wake_fn)(void *userdata);` — Kept for restarting the network after a sign-in (app_auth.c).
- `void app_server_label(const AppConfig *config, char *out, size_t cap);` — Part 13: "host:port" or "[v6]:port" for display and records.
- `StrSlice app_account_namespace(const AppConfig *config, char *buf, size_t cap);` — The keychain namespace of an account: "user@host:port" ("user@[v6]:port"). Every secret of one workspace is stored under it, so workspaces never share tokens or keys.
- `uint32_t app_unread_total(const AppState *state);` — Total unread messages over every channel (the rail's badge).
- `bool app_workspace_can_invite(const AppState *state);` — Members may create invite links here (WORKSPACE_INFO features, online).
- `void app_workspace_create_invite(AppState *state);` — Asks the hub for a 7-day, 10-use invite; the link is copied when it arrives.
- `ErrCode app_init(AppState *state, const AppConfig *config,` — With an account in config: opens its local database (directory + unread counts), then starts the storage, media and network threads. Without one: only the welcome screen. wake_fn is called from those threads when results are waiting. `renderer` is borrowed for creating media textures; it must outlive the app.
- `void app_shutdown(AppState *state);` — Stops threads (flushing pending writes) and frees everything.
- `void app_switch_account(AppState *state, const AppConfig *config,` — Signs in as another account (or the first one): closes the current one entirely, then opens `config`'s and connects with `creds` (wiped here). If its history cannot be opened, the welcome screen says so.
- `bool app_discard_unused_account(AppState *state);` — After a first sign-in that failed or was cancelled: if the open account never signed in on this computer, closes it and deletes the local files opening it created (a mistyped name leaves nothing behind). The state is then the welcome screen's, without an account. False when nothing was done.
- `void app_drain_events(AppState *state);` — Folds network events and database pages into the state.
- `void app_feed_after_layout(AppState *state, const FeedLayoutInfo *info);` — After each rendered frame: stores row heights and requests pages near edges.
- `void app_handle_sdl_event(AppState *state, const SDL_Event *event);` — Input (app_input.c).
- `void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset,` — Feed text selection: a press on message text (clicks = 1, 2 or 3 for position, word, message), drags, and the release.
- `void app_select_release(AppState *state);` — Ends a feed or input-field drag.
- `void app_input_press(AppState *state, size_t offset, uint32_t clicks,` — Mouse in the focused text field: a press at byte `offset` (1 click places the cursor, 2 select a word, 3 everything; Shift extends), then drags.
- `InputEdit *app_focused_input(AppState *state);` — The text field the keyboard edits: the focused dialog field, else the composer. app_focus_field is its InputFieldIndex (input_bar.h).
- `bool app_modal_field_is_secret(const AppState *state, uint32_t field);` — Dialog fields whose text is drawn masked (passwords).
- `CLACK_PRINTF(2, 3)` — Shared by app.c and the input files.
- `void app_jump_to_message(AppState *state, uint64_t channel_id,` — Opens a channel scrolled to one message (a search result, Part 10).
- `void app_open_dm(AppState *state, uint64_t user_id);` — Shows the direct messages with a user, asking the hub to create them the first time (our own id opens notes to self).
- `const char *app_status_label(const AppState *state);` — "Online", "Connecting to host:port...", ...

## `app_account.c`
- **File overview:** Part 15: presence (away / do not disturb, automatic idle), @groups, and the routing of v14 account events. Account security (password, 2FA, key backup, device linking) lives in app_security.c; notifications and the Activity feed in app_notify.c.
- `ErrCode app_account_init(AppState *state) {` — Lifetime
- `ProtoPresence app_presence_effective(const AppState *state) {` — Presence
- `return;` — Only the hub says OFFLINE.
- `static int64_t app_presence_idle_for_ms(const AppState *state, int64_t now_ms) {` — The system's idle clock is better than ours where the OS offers one: a person typing in another app is not away.
- `state->notify.last_input_ms = now_ms - idle_for;` — Busy elsewhere: check again later.
- `const AppUserGroup *app_group_by_name(const AppState *state, StrSlice name) {` — @groups
- `while (lo < hi) {` — member_ids is ascending (the hub sends it so).
- `group->member_ids = evt->data.user_group.member_ids;` — Ownership moves here.
- `bool app_group_parse_members(const AppState *state, StrSlice csv, uint64_t *out, size_t cap,` — "ana, bo, @cy" -> ascending, de-duplicated ids of known users.
- `bool app_group_save(AppState *state, uint64_t group_id, StrSlice name, StrSlice members_csv,...` — Creates (group_id 0) or replaces a group. The hub answers with USER_GROUP.
- `void app_account_on_welcome(AppState *state, const NetEvent *evt) {` — Connection lifecycle and events
- `state->sec.is_identity_deferred = (state->sec.account_flags & PROTO_ACCOUNT_HAS_IDENTITY) != 0;` — Another device already published this account's identity: do not replace it until we know whether ours is the same one.
- `app_groups_clear(state);` — The bootstrap sends every group again.
- `state->notify.sent = PROTO_PRESENCE_ONLINE;` — The hub counts a new connection as online.

## `app_account_actions.c`
- **File overview:** Part 15: what the Part 15 buttons do (components/account_views.c draws them), the Notifications tab's Save, and @name / #channel autocomplete.
- `void app_settings_notify_submit(AppState *state) {` — Settings: Notifications tab
- `void app_settings_notify_fill(AppState *state) {` — Opening the Notifications tab shows what is saved.
- `id = existing->id;` — Same name: replace its members.
- `char members[PROTO_MAX_GROUP_MEMBERS * 8u] = {0};` — Names are filled until it is full.
- `static void app_security_action(AppState *state, AccountAction action) {` — Security tab
- `app_wipe_security_fields(state);` — Passwords never outlive the click.
- `static void app_channel_action(AppState *state, AccountAction action, uint32_t param) {` — Dispatch
- `typedef struct {` — @name / #channel autocomplete
- `c.score -= (c.score >= 0) ? 500 : 0;` — People first.

## `app_admin.c`
- **File overview:** Part 21 on the wiring layer: the Admin Console's state and the hub's answers to it, moderation notices, and the Report Message dialog.
- **File overview:** Nothing here is trusted by the hub: it re-reads the caller's role from its database for every admin request. The client only hides what would be refused, and shows the compliance badge from the signed policy.
- `#include <stdio.h>` — Secrets: a RESET_CODE answer goes to the clipboard and is wiped; decrypted report copies live only in AppAdmin and are wiped with it.
- `ErrCode app_admin_init(AppState *state) {` — Lifecycle and queries
- `crypto_wipe(state->admin, sizeof(*state->admin));` — Report copies are plaintext.
- `return info->compliance_flags != 0 || (is_v19 && !info->is_policy_verified);` — A v19 hub always signs its policy: an unverified one may be hiding a compliance mode, so it is shown as one.
- `bool app_may_post(const AppState *state, const DirChannel *channel, bool is_thread_reply) {` — Mirrors the hub's rbac_can_post (server/rbac.c).
- `static void app_admin_result(AppState *state, bool is_error, const char *text) {` — Results
- `static void app_admin_on_reset_code(AppState *state, NetEvent *evt) {` — One-time reset code: to the clipboard, never into the state or a log.
- `return;` — A row; LIST_DONE ends it.
- `static void app_admin_on_user(AppState *state, const NetEvent *evt) {` — List rows
- `static void app_admin_open_copy(AppState *state, AdminReportRow *row, const NetEvent *evt) {` — Opens the copy sealed to us. Missing when the report was sealed before we became an admin, or when the reporter had no admin keys.
- `static uint8_t plain[APP_REPORT_PLAIN_MAX];` — UI thread only; wiped below.
- `static void app_admin_on_removed(AppState *state, uint64_t channel_id, uint64_t message_id) {` — Moderation of our own view
- `void app_report_open(AppState *state, uint32_t row) {` — Report Message
- `static size_t app_report_recipients(const AppState *state, ReportRecipient *out, size_t cap) {` — The workspace's admins with a published identity key, owners first.
- `static size_t app_report_plain(const AppState *state, const ChatMessage *msg, char *out, size...` — "@author: text" as we see it. Only what we could read is sealed.
- `return ERR_OK;` — The hub still queues it; admins see it without a copy.
- `static char plain[REPORT_SEAL_MAX_PLAIN];` — UI thread only; wiped below.

## `app_admin.h`
- **File overview:** Part 21 client state: the in-app Admin Console (MODAL_ADMIN), the Report Message dialog (MODAL_REPORT) and the workspace's compliance mode.
- `#include <stdbool.h>` — Owned by AppState (AppState.admin, heap) on the main thread. Only pure modules are included here, so components may read it. Every action here is only a request: the hub re-checks the caller's role for each one.
- `ADMIN_TAB_INVITES,` — Sign-up mode and invite links.
- `ADMIN_TAB_STORAGE,` — Usage, quotas, retention, export.
- `ADMIN_TAB_MODERATION,` — The report queue.
- `ADMIN_TAB_COMPLIANCE,` — Compliance mode and information barriers.
- `typedef enum {` — Buttons of the console: one hit kind carries the action and its parameter (admin_action_index), as Parts 15 and 16 do.
- `ADM_ACT_OPEN = 1,` — The sidebar's Admin Console tool.
- `ADM_ACT_TAB,` — param = AdminTab.
- `ADM_ACT_MORE,` — Next page of the current list.
- `ADM_ACT_USER_SELECT,` — param = users index.
- `ADM_ACT_USER_ROLE,` — param = ProtoRole (selected user).
- `ADM_ACT_USER_QUOTA,` — MiB from field 1.
- `ADM_ACT_CHANNEL_SELECT,` — param = AppChannels.directory index.
- `ADM_ACT_CHANNEL_POSTING,` — param = ProtoPostingPolicy.
- `ADM_ACT_CHANNEL_ARCHIVE,` — param = 1 archive / 0 unarchive.
- `ADM_ACT_CHANNEL_MANAGER,` — param = 1 add / 0 remove; user name in field 1.
- `ADM_ACT_CHANNEL_RETENTION,` — Days from field 2 (empty = follow workspace).
- `ADM_ACT_EMOTE_SELECT,` — param = emote table index.
- `ADM_ACT_EMOTE_RENAME,` — New name from field 0.
- `ADM_ACT_EMOJI_POLICY,` — param = ProtoEmojiPolicy.
- `ADM_ACT_RETENTION_SAVE,` — Workspace days from field 0.
- `ADM_ACT_DEFAULT_QUOTA,` — MiB from field 1.
- `ADM_ACT_REPORT_SELECT,` — param = reports index.
- `ADM_ACT_REPORT_RESOLVE,` — param = ProtoReportAction; note from field 0.
- `ADM_ACT_BARRIER_SET,` — param = 1 set / 0 clear; groups from fields 0 and 1.
- `ADM_ACT_REPORT_REASON,` — MODAL_REPORT.
- `ADM_ACT_REPORT_REASON,` — param = ProtoReportReason.
- `#define APP_ADMIN_REPORT_TEXT  1024u` — Decrypted copy shown in the queue (cut).
- `uint8_t flags;` — ProtoAdminUserFlags.
- `char hash_prefix[17];` — First 8 bytes of the chain hash, hex.
- `bool has_copy;` — The sealed copy opened with our identity key.
- `bool is_copy_missing;` — Sealed before we were an admin, or none sent.
- `AdminUserRow users[APP_ADMIN_MAX_USERS];` — Users.
- `uint64_t selected_channel_id;` — Channels (rows live in AppChannels.directory, listed with LIST_CHANNELS).
- `uint64_t selected_emote_id;` — Emotes.
- `bool has_stats;` — Storage.
- `AdminReportRow reports[APP_ADMIN_MAX_REPORTS];` — Moderation.
- `AdminAuditRow audit[APP_ADMIN_MAX_AUDIT];` — Audit (newest first).
- `uint64_t barriers[APP_ADMIN_MAX_BARRIERS][2];` — Information barriers (pairs of user group ids).
- `bool is_busy;` — The last answer, for the status line.
- `uint64_t report_channel_id;` — MODAL_REPORT: the message being reported.
- `ErrCode app_admin_init(AppState *state);` — Part 21 (app_admin.c, app_admin_actions.c).
- `ProtoRole app_self_role(const AppState *state);` — Our role on this workspace (MEMBER until the hub says otherwise).
- `bool app_compliance_badge_shown(const AppState *state);` — Shown in every channel header: the workspace can recover content, or its policy announcement did not verify. Never dismissible.
- `bool app_may_post(const AppState *state, const DirChannel *channel,` — May we post a top-level message (or a thread reply) here? Mirrors the hub's check so the composer can say why before the hub refuses.
- `void app_report_open(AppState *state, uint32_t row);` — "Report" on a feed row: opens MODAL_REPORT for that message.

## `app_admin_actions.c`
- **File overview:** Part 21: Admin Console requests. Each button becomes one PACKET_ADMIN; the hub answers with ADMIN_RESULT (and list rows), handled in app_admin.c.
- `static bool app_admin_online(AppState *state) {` — Sending
- `static bool app_admin_field_u32(AppState *state, uint32_t slot, uint32_t max, bool allow_empt...` — A whole number from a field; false (with a message) when it is not one.
- `static void app_admin_load_users(AppState *state, uint64_t after_id) {` — Tabs
- `return 1;` — Note.
- `case ADMIN_TAB_USERS:      return 2;` — Search, quota MiB.
- `case ADMIN_TAB_CHANNELS:   return 3;` — Filter, manager name, retention days.
- `case ADMIN_TAB_EMOTES:     return 1;` — New name.
- `case ADMIN_TAB_STORAGE:    return 2;` — Retention days, default quota MiB.
- `case ADMIN_TAB_MODERATION: return 1;` — Note to the author (warn).
- `case ADMIN_TAB_COMPLIANCE: return 2;` — Two user group names.
- `app_admin_load_users(state, 0);` — Enter in the search field.
- `static void app_admin_format_done(AppState *state, ProtoAdminOp op, const NetEvent *evt) {` — After a change
- `}` — A refresh started above keeps the "Done." line until its answer.
- `static void app_admin_user_action(AppState *state, AdminAction action, uint32_t param) {` — Buttons
- `app_admin_simple(state, PROTO_ADMIN_SET_RETENTION, channel, days);` — Empty: follow workspace.
- `app_admin_simple(state, PROTO_ADMIN_SET_RETENTION, 0, value);` — 0: keep forever.

## `app_auth.c`
- **File overview:** Accounts (Part 5, welcome screen in v6), on the wiring layer: signing in, where the session token lives, and which hub we trust.
- **File overview:** Life of a session: start: an account (--name, or the last one that signed in) with a token in the keychain -> connect with it (AUTH method TOKEN) and show the chats right away. No account, or no token -> the welcome screen (no connection yet). welcome screen: server + name + password -> connect with LOGIN, REGISTER or RESET (another account than the open one is opened first: app_switch_account) -> WELCOME carries a new signed token -> saved in the OS keychain (never in the database or a config file) -> reconnects use the token. refresh: a token in the second half of its life comes back replaced in WELCOME; the new one is saved over the old one. refusal: AUTH_FAILED / SESSION_EXPIRED -> the token is deleted and the welcome screen asks for the password again. sign out: the hub revokes the session; the token is deleted locally.
- `#include <stdio.h>` — The hub's identity key is pinned the first time we see it (stored with the local database). A different key later stops the connection before any credential is sent: see transport.c and documentation/auth_and_profiles.md.
- `static StrSlice app_auth_account_key(const AppState *state, char *buf, size_t cap) {` — Token storage: the OS keychain, or memory only
- `static StrSlice app_auth_account_key(const AppState *state, char *buf, size_t cap) {` — One keychain item per account and server: "alice@chat.example:7200".
- `static void app_auth_save_token(AppState *state, const uint8_t token[PROTO_TOKEN_BYTES]) {` — Without a keychain the token is kept for this run only: writing it to a file would leave a credential in plaintext (CLAUDE.md §1). A refreshed token replaces the old item (keychain_save overwrites).
- `static void app_auth_save_session(AppState *state) {` — Session record (database), the remembered account, and connecting
- `static void app_auth_remember_account(const AppState *state) {` — The next start opens this account (not a secret: see account_file.h). A tiny synchronous write, once per sign-in, like the keychain save.
- `static ErrCode app_auth_connect(AppState *state, NetCredentials *creds) {` — Starts a fresh transport with `creds` (wiped here) and dials the hub.
- `transport_stop(&state->transport);` — A previous attempt, if any.
- `static const AuthField AUTH_FIELDS_SIGN_IN[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIEL...` — The welcome screen's form
- `static const AuthField AUTH_FIELDS_TOTP[] = {AUTH_FIELD_SERVER, AUTH_FIELD_NAME, AUTH_FIELD_T...` — Server and name stay in slots 0 and 1 (kept, not shown) like every form.
- `static InputEdit *app_auth_field(AppState *state, AuthField kind) {` — The field of this kind in the current form, or NULL.
- `static void app_auth_wipe_fields(AppState *state, bool should_keep_invite) {` — Passwords and codes never outlive the form: wiped on every mode change and submit. Server and name stay (fields 0 and 1 in every mode), and so does an invite code across a failed sign-up (it is typed once, from a link).
- `static void app_auth_prefill(AppState *state) {` — Server and name from the account in config; focus where typing starts.
- `static ErrCode app_auth_start_stdin(AppState *state) {` — Part 22: --password-stdin signs in once with the password read at start, exactly as if it had been typed on the welcome screen. Both copies of the password are wiped whatever happens.
- `memcpy(creds.user_name, state->config.user_name, name_len + 1u);` — Both PROTO_MAX_NAME_BYTES + 1.
- `state->modal = MODAL_SIGN_IN;` — Typed on the welcome screen, which stays up until WELCOME.
- `input_edit_insert(invite, str_make(creds->invite_code, RESET_CODE_CHARS));` — Kept visible in the form, so a refused sign-up can be retried.
- `state->auth_mode = AUTH_MODE_SIGN_IN;` — "Cancel" on the 2FA prompt: drop the half-signed-in connection.
- `static bool app_auth_fail(AppState *state, const char *message) {` — Submitting the form
- `static bool app_auth_read_server(StrSlice server, AppConfig *next, WorkspaceInvite *out_invit...` — The server field: "host:port", "[v6]:port", "tls://host:port", or a clack://invite link (its code is used when creating an account).
- `static bool app_auth_read_invite(AppState *state, const WorkspaceInvite *link, bool has_link,` — The invite for a new account: the field, else the link's code. Optional.
- `static bool app_auth_read_account(AppState *state, AppConfig *next, NetCredentials *creds) {` — Server and name into `next` (a copy of the config for that account).
- `memcpy(next->user_name, name.ptr, name.len);` — proto_user_name_is_valid bounds it.
- `memcpy(creds->password, text.ptr, text.len);` — password_is_valid bounds len.
- `static bool app_auth_read_form(AppState *state, AppConfig *next, NetCredentials *creds) {` — Fills creds and next from the form; false with modal_error set.
- `return false;` — Answered by app_auth_submit, never read as a form.
- `creds->has_legacy_token = true;` — Claims a pre-v5 account (auth_and_profiles.md §3).
- `static void app_auth_open_other(AppState *state, AppConfig *next, NetCredentials *creds) {` — Another account (or the first): its own history file in the data dir.
- `next->initial_channel[0] = '\0';` — --channel was meant for the first account.
- `static void app_auth_back_to_form(AppState *state, const char *message) {` — Back to the idle form after a failed or cancelled attempt, keeping what was typed (server, name) and the form in use. An account opened just for this attempt that never signed in is closed and its files removed.
- `InputEdit *code = app_auth_field(state, AUTH_FIELD_TOTP_CODE);` — The connection is waiting for the second factor: answer it.
- `app_auth_back_to_form(state, "");` — The button reads "Cancel" while connecting (e.g. a wrong server).
- `void app_auth_sign_out(AppState *state) {` — Revokes this device's session on the hub (it closes our connections), forgets the token, and goes back to the welcome screen.
- `cmd.type = NET_CMD_SIGN_OUT;` — The hub revokes the session, then we disconnect.
- `void app_auth_on_secured(AppState *state, const NetEvent *evt) {` — Network events
- `state->account.has_hub_identity = true;` — Trust on first use: every later connection must show this key.
- `app_auth_save_token(state, evt->data.welcome.token);` — After a password, or a refreshed session: replaces the old token.
- `crypto_wipe(state->account.legacy_token, sizeof(state->account.legacy_token));` — Signed in with v5 credentials: a pre-v5 token has nothing left to do.
- `state->account.last_method = NET_AUTH_TOKEN;` — Reconnects use the token.
- `bool app_auth_on_server_error(AppState *state, ErrCode code) {` — Refusals of the sign-in itself (never of a later request, which only happen once ONLINE).
- `app_auth_forget_token(state);` — A refused token is useless now: forget it so the next start asks.
- `void app_auth_store_token(AppState *state, const uint8_t token[PROTO_TOKEN_BYTES]) {` — Part 15: used by the account security flows (app_security.c)
- `state->modal_focus = 2;` — AUTH_FIELDS_TOTP: the code.

## `app_auth_state.h`
- **File overview:** Authentication, account session, profile avatar editing, and account security (2FA, key backup, device linking) state owned by AppState on the main thread.
- `#define APP_MODAL_MAX_FIELDS 16u` — Text fields a dialog can hold (the welcome screen's reset form has the most).
- `typedef enum {` — Part 15: the Profile tab's fields, then one per admin-defined field.
- `PROFILE_FIELD_CUSTOM = 6,` — + i for workspace.profile_fields[i].
- `typedef enum {` — Part 15: the Notifications tab's fields.
- `typedef enum {` — Part 15: the Security tab's fields (each button uses the ones it needs).
- `SECURITY_FIELD_PASSWORD = 0,` — Current password.
- `SECURITY_FIELD_CODE = 3,` — 2FA code, or the user name to delete.
- `typedef enum {` — Part 15: when an emoji status clears itself.
- `typedef enum {` — What the welcome screen's form does.
- `AUTH_MODE_REGISTER,` — Create an account.
- `AUTH_MODE_RESET,` — New password with a reset code from the server's operator.
- `AUTH_MODE_TOTP,` — Part 15: the hub asked for a 2FA code (or a recovery code).
- `typedef enum {` — The welcome screen's fields, in order: sign in: server, name, password register: server, name, password, confirm reset: server, name, reset code, new password, confirm
- `AUTH_FIELD_INVITE,` — Part 13: optional invite code when creating an account.
- `AUTH_FIELD_TOTP_CODE,` — Part 15: 6 digits, or a recovery code.
- `typedef enum {` — Our avatar in the profile dialog, before "Save" sends it.
- `AVATAR_EDIT_KEEP,` — Unchanged.
- `AVATAR_EDIT_CHOOSING,` — The file dialog is open.
- `AVATAR_EDIT_PREPARING,` — A worker is cropping the picked photo.
- `AVATAR_EDIT_NEW,` — Cropped and ready to upload.
- `AVATAR_EDIT_REMOVE,` — "Remove" was pressed.
- `SDL_Texture *preview;` — Circle-masked crop (AVATAR_EDIT_NEW); owned.
- `Attachment attachment;` — The PNG to upload (AVATAR_EDIT_NEW).
- `uint8_t *bytes;` — Owned (bigbuf), attachment.size bytes.
- `typedef struct {` — The account this client signs in as, mirrored from the local database (the database itself belongs to the store thread).
- `bool has_legacy_token;` — A pre-v5 hub's random token, kept only until it has been traded for the account's first password. SECRET.
- `bool has_hub_identity;` — The hub's identity key, pinned on first contact (trust on first use).
- `bool has_memory_token;` — A session token kept in memory when there is no keychain. SECRET.
- `NetAuthMethod last_method;` — How the current connection signs in.
- `TOTP_SETUP_WAITING,` — BEGIN or CONFIRM or DISABLE sent.
- `TOTP_SETUP_SCAN,` — QR shown; waiting for the first code.
- `TOTP_SETUP_CODES,` — Enabled: recovery codes shown once.
- `LINK_STAGE_REQUESTED,` — New device: REQUEST sent, waiting for an OFFER.
- `LINK_STAGE_PROMPT,` — Existing device: a new device asks; Approve or Decline.
- `LINK_STAGE_OFFERED,` — Existing device: OFFER sent, waiting for REVEAL.
- `LINK_STAGE_COMPARE,` — Both: compare the 6 digits (the existing device
- `LINK_STAGE_SENT,` — confirms).
- `LINK_STAGE_SENT,` — Existing device: PAYLOAD sent.
- `uint8_t account_flags;` — ProtoAccountFlags from WELCOME (kept current).
- `bool needs_link;` — The account's identity on the hub is another device's: ours is not published until this device is linked, restored, or reset.
- `bool is_identity_deferred;` — WELCOME said HAS_IDENTITY; waiting for our
- `AppSecPending pending;` — IDENTITY_KEY.
- `char result[APP_MAX_NOTICE_BYTES];` — The Security tab's last outcome.
- `uint8_t totp_secret[PROTO_TOTP_SECRET_BYTES];` — SECRET (SCAN only).
- `char totp_secret_b32[40];` — SECRET (SCAN only).
- `QrCode *qr;` — Heap (SCAN only).
- `[RESET_CODE_CHARS + 1];` — SECRET, shown once.
- `bool is_totp_retry;` — The sign-in code was wrong.
- `char new_recovery_key[DLINK_RECOVERY_KEY_CHARS];` — SECRET: shown once after a
- `char restore_key[DLINK_RECOVERY_CANON_CHARS +` — backup.
- `1];` — SECRET: typed, until the GET answers.
- `DeviceLink link;` — SECRET.
- `int64_t link_deadline_ms;` — Monotonic.
- `typedef enum {` — Part 15 buttons (components/account_views.c): one hit kind carries the action and its parameter (account_action_index).
- `ACCT_ACT_STATUS_CLEAR_CHOICE,` — param = StatusClearChoice.
- `ACCT_ACT_PRESENCE,` — param = ProtoPresence.
- `ACCT_ACT_SNOOZE,` — param = minutes; 0 resumes.
- `ACCT_ACT_CHANNEL_LEVEL,` — param = NotifyLevel.
- `ACCT_ACT_ACTIVITY_ITEM,` — param = activity index.
- `ACCT_ACT_NOTIFY_TOGGLE,` — param = AppNotifyToggle.
- `ACCT_ACT_GROUP_EDIT,` — param = group index.
- `ACCT_ACT_GROUP_DELETE,` — param = group index.
- `ACCT_ACT_MENTION_PICK,` — param = suggestion index.
- `ACCT_ACT_PROFILE_COPY_FIELD,` — param = custom field index (a contact row in the profile panel).
- `ACCT_ACT_PROFILE_MENU_FIELD,` — The same copy from the profile panel's ⋮ menu. A separate action because a Clay id may be declared once per layout, and the row and the menu item are both on screen.
- `ACCT_ACT_PROFILE_CHANNEL,` — param = Directory channel index (a Recent DMs row).
- `ErrCode app_auth_start(AppState *state, NetCredentials *creds);` — Accounts (app_auth.c): sign-in, the keychain and the hub's identity. Connects with `creds` (wiped here) when given, else with the stored session token; without either, opens the welcome screen.
- `void app_auth_open_welcome(AppState *state, const char *message);` — The welcome screen (no network), with `message` under the form.
- `bool app_auth_on_server_error(AppState *state, ErrCode code);` — AUTH_FAILED / SESSION_EXPIRED / NAME_TAKEN; true when it was one.
- `void app_auth_submit(AppState *state);` — The welcome screen's main button: sign in / create / reset, possibly as another account (app_switch_account), or cancel while connecting.
- `void app_auth_store_token(AppState *state,` — Session token & TOTP helpers used by the security flows.
- `void app_auth_enter_totp(AppState *state, bool is_retry);` — The hub asked this sign-in for a second factor.
- `ErrCode app_profile_init(AppState *state);` — Profiles (app_profile.c): profile events, avatars and the profile dialog.
- `bool app_profile_on_blob(AppState *state, NetEvent *evt);` — A fetched blob that belongs to an avatar; returns true if it took it.
- `void app_profile_after_layout(AppState *state, const FeedLayoutInfo *info);` — After each frame: loads the avatars that were drawn.
- `void app_profile_open(AppState *state);` — Fills the dialog with our profile.
- `void app_profile_submit(AppState *state);` — "Save".
- `void app_profile_discard_edit(AppState *state);` — Drops an unsaved avatar when the dialog closes.
- `void app_sec_shutdown(AppState *state);` — Account security (app_security.c, Part 15).
- `bool app_sec_on_server_error(AppState *state, ErrCode code);` — Refusals of a Security-tab request (password, 2FA, backup, linking).
- `void app_sec_on_self_identity(AppState *state, const E2eePublicBundle *bundle);` — Our own IDENTITY_KEY from the hub: decides whether this device must link.
- `AppState *state);` — Wipes the shown secret / recovery codes.
- `void app_sec_totp_submit_challenge(AppState *state, StrSlice typed);` — The sign-in 2FA prompt: 6 digits, or a recovery code.
- `void app_sec_backup_done(AppState *state);` — Wipes the shown recovery key.
- `void app_sec_link_request(AppState *state);` — New device.
- `void app_sec_link_approve(AppState *state);` — Existing device: start pairing.
- `void app_sec_link_confirm(AppState *state);` — Existing device: the codes match.
- `void app_sec_identity_reset(AppState *state);` — Gives up on linking: publishes this device's own new identity (messages encrypted to the old one stay unreadable here).
- `bool app_sec_totp_qr(const AppState *state, const QrCode **out_qr);` — The pending 2FA secret as a QR code (TOTP_SETUP_SCAN only).
- `void app_account_on_action(AppState *state, AccountAction action,` — Runs a Part 15 button (app_click_nav.c dispatches here).

## `app_call.c`
- **File overview:** Voice & video call controller (Part 6). Bridges hub signaling, the real-time CallEngine, hardware hot-plug events, and UI video textures.
- `return ERR_OK;` — Part 22: devices are listed when a device picker opens (every one calls app_call_refresh_devices), not here: listing initializes SDL's audio and camera subsystems, which took 100-500 ms of every cold start. Calls open the system default devices until one is picked.
- `void app_call_start(AppState *state, bool want_video) {` — User actions
- `c->peer_user_id = ch->dm_peer_id;` — 0 for named channel until someone accepts.
- `static void app_call_on_ring(AppState *state, const NetEvent *evt) {` — Network signaling events
- `if (c->state == CALL_STATE_OUTGOING) {` — Hub confirmation of our outgoing call with its call_id.
- `NetCommand cmd = {0};` — Already busy on another call; decline politely.
- `state->notice[0] = '\0';` — Clears the call-setup notice.
- `static void app_call_upload_video(AppState *state, bool is_local) {` — Per-frame drain, video texture upload & hot-plug events
- `if (c->call_id != 0 &&` — Sync mute / camera / speaking badge to peer over signaling when changed.

## `app_call_state.h`
- **File overview:** Voice/video 1:1 calls (Part 6, app_call.c) and Group Huddles, screen sharing, annotations, recording, captions & calendar state (Part 19, app_huddle.c), owned by AppState on the main thread.
- `typedef struct {` — Voice & video call state (Part 6, app_call.c).
- `bool relay_only_pref;` — Privacy mode: hide IP; relay encrypted UDP via hub.
- `#define APP_MAX_HUDDLE_ROOMS 32u` — Part 19: Group Huddles, Screen Sharing, Annotations, Recording, Captions & Calendar.
- `ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);` — Calls (app_call.c, Part 6): voice/video state, signaling, devices, hot-plug.
- `void app_huddle_init(AppState *state);` — Group Huddles, Screen Sharing & Call Polish (app_huddle.c, Part 19).

## `app_channels.c`
- **File overview:** Part 16: channels on the client: the channel browser, details (topic, description, rename, visibility, archive, delete), group DMs, guest invites, the personal sidebar layout (SIDEBAR_SYNC) and the buttons of MODAL_CHANNELS. Documents live in app_docs.c.
- `#include <stdio.h>` — Everything here only asks: the hub authorizes every change and answers with CHANNEL / CHANNEL_REMOVED / ERROR, which is what updates the UI.
- `ErrCode app_channels_init(AppState *state) {` — Lifecycle
- `state->chan->docs.is_sync_in_flight = false;` — Re-asked on the next CHANNEL.
- `static void app_channels_open(AppState *state, ChannelView view) {` — Views
- `static uint32_t app_channels_details_fields(const AppState *state) {` — Topic and description for a #channel; its creator also gets the new name and the delete confirmation. DMs and group DMs have none.
- `case CHV_BOOKMARK_ADD:  return 2;` — Title, link.
- `static void app_channels_browse(AppState *state) {` — Channel browser
- `snprintf(state->pending_channel, sizeof(state->pending_channel), "%s", entry->name);` — Opens on CHANNEL.
- `static void app_channels_update(AppState *state, ProtoChannelUpdateOp op, StrSlice text, Prot...` — Details: topic, description, rename, visibility, archive, delete
- `static void app_channels_group_dm_create(AppState *state) {` — Group DMs and conversion
- `state->pending_group_dm = true;` — Opened when the hub announces it.
- `static void app_channels_guest_toggle(AppState *state, uint32_t dir_index) {` — Guest invites
- `chan->guest_channel_count = 0;` — Exactly one: a click replaces it.
- `app_send_command(state, &cmd);` — INVITE_LINK copies the link (app_workspace.c).
- `static void app_channels_push_layout(AppState *state) {` — Sidebar layout (sealed for ourselves, SIDEBAR_SYNC)
- `return;` — Kept locally; the next change after reconnecting carries it.
- `static uint8_t plain[SIDEBAR_MAX_PLAIN_BYTES];` — UI thread only.
- `static uint8_t plain[PROTO_MAX_SIDEBAR_BLOB_BYTES];` — UI thread only.
- `static void app_channels_group_toggle(AppState *state, uint32_t encoded) {` — A sidebar group header click: Starred, a section, Channels or Direct messages.
- `void app_channels_on_net_event(AppState *state, NetEvent *evt) {` — Network events
- `#define APP_CANVAS_AUTOSAVE_MS 1500` — Documents: list, canvas and bookmarks bar edits
- `static void app_channels_list_commit(AppState *state, const uint8_t *op, size_t len) {` — Applies a locally built list op, then sends it (the echo is a no-op).
- `static uint8_t op[LIST_MAX_OP_BYTES];` — UI thread only.
- `const char *now = list_cell_value(list, list->rows[row].id, list->columns[column].id);` — A checkbox toggles in place: no editor.
- `static void app_channels_list_sort(AppState *state, uint32_t column) {` — Clicking a header cycles ascending -> descending -> off.
- `static uint8_t op[BAR_MAX_OP_BYTES];` — UI thread only.
- `err = app_docs_send(state, 1u, PROTO_DOC_BOOKMARKS, bytes_make(op, len));` — The bar is doc 1.
- `int64_t app_channels_next_deadline_ms(const AppState *state) {` — Canvas autosave
- `if (chan->canvas_edited_ms == 0) {` — Typing makes the editor differ from the document; a pause of APP_CANVAS_AUTOSAVE_MS after that saves (commit sends only the diff).
- `static char current[INPUT_EDIT_MAX_BYTES + 1];` — UI thread only.
- `static void app_channels_open_details(AppState *state) {` — Dispatch
- `void app_channels_submit(AppState *state) {` — Enter in a view's field: its main button.
- `case CHV_CANVAS:        break;` — Enter is a newline there.

## `app_channels.h`
- **File overview:** Part 16 client state: the channel browser, channel details, group DMs, guest invites, the personal sidebar layout and the active channel's end-to-end encrypted documents (canvases, lists, the bookmarks bar).
- `#include <stdbool.h>` — Owned by AppState (AppState.chan, heap) on the main thread. Only pure modules are included here, so components may read it.
- `typedef enum {` — What MODAL_CHANNELS shows.
- `CHV_BROWSER,` — Public channels: join or open.
- `CHV_DETAILS,` — Topic, description, rename, visibility, archive, delete, section.
- `CHV_NEW_GROUP_DM,` — Names of 2..8 people.
- `CHV_CONVERT,` — Group DM -> private channel: its name.
- `CHV_GUEST_INVITE,` — Kind and channels of a guest invite.
- `CHV_SECTIONS,` — Manage sidebar sections and sort.
- `CHV_BOOKMARK_ADD,` — Title and link for the bookmarks bar.
- `CHV_DOCS,` — The channel's canvases and lists.
- `CHV_NEW_DOC,` — Name a new canvas or list.
- `CHV_CANVAS,` — The canvas editor.
- `CHV_LIST,` — The list grid.
- `CHV_LIST_COLUMN,` — Add a column (name + type).
- `CHV_LIST_CELL,` — Edit one cell.
- `CHV_LIST_COMMENTS,` — A row's comments.
- `typedef enum {` — Buttons of the Part 16 views: one hit kind carries the action and its parameter (channel_action_index), as Part 15 does.
- `CH_ACT_BROWSE_JOIN,` — param = directory index.
- `CH_ACT_BROWSE_SORT,` — Part 20: param = BrowserSort (0=A-Z, 1=members, 2=newest).
- `CH_ACT_DELETE,` — Needs the typed name.
- `CH_ACT_MOVE_TO_SECTION,` — param = section index + 1 (0: default group).
- `CH_ACT_GUEST_KIND,` — param = ProtoGuestKind.
- `CH_ACT_GUEST_CHANNEL,` — param = Directory channel index: toggles it.
- `CH_ACT_SECTION_RENAME,` — param = section index.
- `CH_ACT_SECTION_DELETE,` — param = section index.
- `CH_ACT_SECTION_UP,` — param = section index.
- `CH_ACT_SECTION_DOWN,` — param = section index.
- `CH_ACT_GROUP_TOGGLE,` — param = sidebar group index: collapse / expand.
- `CH_ACT_BOOKMARK_OPEN,` — param = bar item index.
- `CH_ACT_BOOKMARK_REMOVE,` — param = bar item index.
- `CH_ACT_DOC_OPEN,` — param = AppDocState.docs index.
- `CH_ACT_LIST_DELETE_ROW,` — param = row index (ListTable.rows).
- `CH_ACT_LIST_COLUMN_TYPE,` — param = ListColumnType.
- `CH_ACT_LIST_SORT,` — param = column index: asc, desc, off.
- `CH_ACT_LIST_FILTER_COLUMN,` — param = column index + 1 (0: none).
- `CH_ACT_LIST_CELL,` — param = row index * LIST_MAX_COLUMNS + column index.
- `CH_ACT_LIST_COMMENTS,` — param = row index.
- `#define APP_DOC_MAX         64u` — Matches the hub's per-channel cap.
- `ProtoDocKind kind;` — CANVAS or LIST.
- `CanvasDoc *canvas;` — CANVAS: owned.
- `ListTable *list;` — LIST: owned.
- `typedef struct {` — An op we could not apply yet (no key, or its document is waiting for an earlier op). Retried in log order whenever a key arrives.
- `uint8_t *ciphertext;` — Owned.
- `typedef struct {` — The open channel's documents (only one channel's at a time).
- `uint64_t channel_id;` — 0 = none loaded.
- `uint64_t applied_seq;` — Every op up to here was processed.
- `uint64_t replica;` — This session's CRDT replica id.
- `DocKey keys[APP_DOC_MAX_KEYS];` — SECRET.
- `AppDocShare *shares;` — Heap: APP_DOC_MAX_SHARES.
- `char result[160];` — A view's last outcome (shown in it).
- `AppDirEntry directory[APP_DIRECTORY_MAX];` — Browser.
- `CrdtId open_bookmark_folder;` — Part 20: active folder in bookmarks bar (zero = root).
- `ProtoGuestKind guest_kind;` — Guest invite being prepared.
- `SidebarLayout layout;` — Personal sidebar layout (SIDEBAR_SYNC).
- `AppDocState docs;` — Documents of the active channel.
- `uint32_t open_doc;` — docs.docs index while a doc view is open.
- `ProtoDocKind new_doc_kind;` — CHV_NEW_DOC.
- `uint32_t edit_row;` — ListTable.rows index (cell / comments).
- `uint32_t edit_column;` — ListTable.columns index.
- `int64_t canvas_edited_ms;` — Monotonic: last local keystroke (0 = clean).
- `ErrCode app_channels_init(AppState *state);` — Part 16 (app_channels.c, app_docs.c).
- `void app_channels_on_channel(AppState *state, uint64_t channel_id);` — A CHANNEL arrived (after the directory was updated): docs bookkeeping.
- `void app_channels_on_modal_close(AppState *state);` — Leaving MODAL_CHANNELS (saves a canvas being edited).
- `bool app_is_guest(const AppState *state);` — Our account is a guest (WELCOME flag): member-only actions are hidden.
- `bool app_active_is_archived(const AppState *state);` — The open channel is read-only.
- `void app_docs_open_channel(AppState *state, uint64_t channel_id);` — Document helpers used by app_channels.c (app_docs.c).
- `ErrCode app_docs_send(AppState *state, uint64_t doc_id, ProtoDocKind kind,` — Seals and sends one op for document doc_id (key rotation as needed).
- `void app_docs_canvas_commit(AppState *state);` — Canvas editor: pushes the editor's text as ops / refreshes it from the doc.

## `app_click.c`
- **File overview:** Click routing. Hit kinds are grouped by area; each area has an `app_click_*` handler in app_click_nav.c, app_click_chat.c or app_click_tools.c.
- `selection_clear(&state->selection);` — Clicking anything else deselects.
- `app_emoji_close_picker(state);` — A click anywhere else dismisses it.
- `if (state->prod.b != NULL && state->prod.b->msg_menu_message_id != 0 && hit->kind != UI_HIT_M...` — The "•••" message menu is one-shot: any click (including picking one of its items, which acts on hit->index, not on the menu) dismisses it.
- `static bool app_click_route(AppState *state, const UiHit *hit) {` — Has no `default`, so -Wswitch fails the build when a new UiHitKind is not routed. An area handler returns false for a kind it does not know, which app_handle_click logs.

## `app_click_chat.c`
- **File overview:** Clicks on the composer, the emoji picker, messages, media and the thread panel.
- `static void app_click_open_media(AppState *state, uint32_t row) {` — A click on a picture opens it full size; on a video or audio control it plays or pauses.

## `app_click_nav.c`
- **File overview:** Clicks on navigation, side panels, dialogs and Preferences.
- `static void app_click_remove_member(AppState *state, uint32_t position) {` — The Members dialog lists the active channel's members in Directory order.
- `state->requested_workspace = hit->index + 1u;` — main.c switches.
- `if (hit->index < state->dir.user_count) {` — Part 15: a person opens their profile card ("Message" opens the DM).
- `static void app_click_settings_tab(AppState *state, uint32_t index) {` — Tabs share the dialog's fields, which are cleared here: never carry text (or a password) from one tab into another.

## `app_click_tools.c`
- **File overview:** Clicks on calls, huddles, and the productivity panels (pins, Later, reminders, scheduled).

## `app_composer.c`
- **File overview:** Sends the composer: a new message, an edit, staged files, or an offline queue entry.
- `app_notice(state, "This channel is archived: it is read-only.");` — The draft stays.
- `app_notice(state, "Only this channel's managers can post here.");` — Part 21; the draft stays.
- `app_prod_on_own_send(state);` — Part 14A: the next keystroke may announce typing again.
- `ErrCode err = (channel->dm_peer_id != 0) ? app_e2ee_send_dm_text(state, channel, nonce, text)` — Optimistic local send (Part 7). Everything is end-to-end encrypted before it reaches the hub: direct messages pairwise (Part 9), #channels with Sender Keys (Part 10). The hub only ever stores ciphertext.
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.

## `app_docs.c`
- **File overview:** Part 16: the open channel's end-to-end encrypted documents (canvases, lists, the bookmarks bar) on the client.
- **File overview:** The hub keeps one ordered log per channel (DOC_OP seq 1, 2, 3, ...). We process it strictly in order: a gap means we missed something, so we DOC_SYNC from the last op we processed. Every op is opened with the channel's document keyring (doc_keys.c); key shares addressed to us add keys, and ops we cannot open yet wait in a small pending queue that is retried, in log order, whenever a key arrives.
- `#include <stdio.h>` — Before writing, we make sure the newest key was made for the channel's current member_epoch (bumped whenever someone leaves): if not, we make a fresh key and share it with every member first, so people who left never read new edits. Members who joined later get every key we hold (they need the old ones to read the documents' history); one member per key (the lowest-id online holder) fills such gaps after a sync.
- `#define APP_DOC_FILL_MAX_SHARES 32u` — Per pass: bounded work and traffic.
- `static void app_doc_free(AppDoc *doc) {` — State
- `crypto_wipe(docs, sizeof(*docs));` — Keys are secrets.
- `docs->is_synced = true;` — Nothing written yet.
- `crypto_wipe(&docs->keys[0], sizeof(DocKey));` — Forget the oldest: documents sealed with it stop opening for us.
- `static AppDoc *app_docs_add(AppDocState *docs, uint64_t doc_id, ProtoDocKind kind) {` — A document seen for the first time (its first op, ours or anyone's).
- `typedef enum {` — Applying ops
- `APP_DOC_WAIT,` — No key yet, or the document waits for an earlier op.
- `APP_DOC_DROPPED,` — Forged, malformed or over a cap: never retried.
- `static void app_doc_refresh_title(AppDoc *doc) {` — Canvas title: its first non-empty line without the leading '#'s.
- `return APP_DOC_WAIT;` — A causality gap: an earlier op of this document is still pending.
- `static uint8_t plain[APP_DOC_PLAIN_CAP];` — UI thread only.
- `app_docs_drop_pending(docs, 0);` — Oldest first: bounded memory.
- `return;` — Another member re-shares it once they see the gap.
- `bool is_doc_waiting = false;` — Ops of a document already waiting keep their order behind it.
- `return;` — Another channel's: read when it is opened.
- `return;` — Already processed (a sync overlapping live ops).
- `app_docs_request_sync(state);` — We missed something: catch up in order.
- `app_docs_canvas_commit(state);` — Our unsent typing first, so it merges (no-op when clean).
- `static void app_docs_send_raw(AppState *state, uint64_t doc_id, ProtoDocKind kind, uint64_t r...` — Writing
- `static const DocKey *app_docs_rotate(AppState *state, uint32_t epoch) {` — A fresh key, shared with every member we can seal for (ourselves too: our other devices).
- `static const DocKey *app_docs_write_key(AppState *state) {` — The key to write with: the newest one, unless the members changed since.
- `return ERR_UNAVAILABLE;` — Writing before we know the keys would fork them.
- `static uint8_t sealed[PROTO_MAX_DOC_OP_BYTES];` — UI thread only.
- `static bool app_docs_should_fill(const AppState *state, uint32_t key_id) {` — One member per key fills the gaps: the lowest-id online holder.
- `return false;` — Someone before us will do it.
- `static uint64_t app_docs_new_id(const AppDocState *docs) {` — Creating documents and the canvas editor
- `id = crdt_new_replica() & 0x7FFFFFFFFFFFFFFFull;` — 1 is the bookmarks bar.
- `static uint8_t op[CANVAS_MAX_OP_BYTES];` — UI thread only.
- `static uint8_t op[CANVAS_MAX_OP_BYTES];` — UI thread only.
- `for (uint32_t guard = 0; guard < 64u; guard++) {` — A long paste takes a few ops.
- `static char text[INPUT_EDIT_MAX_BYTES + 1];` — UI thread only.
- `void app_channels_on_channel(AppState *state, uint64_t channel_id) {` — Hooks from the rest of the app
- `app_docs_request_sync(state);` — Reconnected, or we missed live ops.
- `app_docs_fill_gaps(state);` — Someone joined: they need the keys.

## `app_e2ee.c`
- **File overview:** End-to-End Encryption lifecycle & 1:1 DM sealing/opening (Part 9).
- **File overview:** Responsibilities: Generate or load our long-term Ed25519 + X25519 device identity on account open; encrypt private keys at rest using Argon2id + XChaCha20-Poly1305 and store in the OS keychain (with an encrypted backup in local SQLite `session.e2ee_sealed_identity`). Publish our signed public key bundle on WELCOME. Verify incoming peer bundles, apply TOFU pinning, persist to local DB, and alert the user if a peer's Ed25519 identity key ever changes. Encrypt/decrypt 1:1 DM text messages and encrypted attachment payloads using X25519 + BLAKE2b pairwise keys, XChaCha20-Poly1305 (192-bit CSPRNG nonces) with AAD binding (channel_id || sender_id || msg_id || ts_ms), and Ed25519 sender signatures.
- `static bool app_e2ee_try_unlock_keychain(AppState *state, const DbSession *session) {` — Device Identity Lifecycle (Argon2id + OS Keychain)
- `if (state->sec.is_identity_deferred || state->sec.needs_link) {` — Part 15: never replace the identity another of our devices published (that would lock every device out of past messages). Linking, a recovery key, or an explicit reset lifts this.
- `void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt) {` — Key Directory Events & TOFU Pinning
- `user->e2ee_key_changed = false;` — Our own account's key: only our signed-in sessions can publish it, so it is trusted as is (and decides whether this device links).
- `static ErrCode app_e2ee_derive_for_dm(const AppState *state, const DirChannel *channel,` — 1:1 DM Sealing & Opening
- `static bool app_e2ee_blob_ref_matches(const NetEvent *evt, const E2eeDmPayload *payload) {` — The hub's blob reference must be the one the sender authenticated, or a hostile hub could swap the file under a genuine message.
- `const char *group_fallback = NULL;` — Part 10/12: #channels are Sender Keys groups with AAD-bound kind + target_id.
- `app_prod_on_message(state, channel->id, evt->data.e2ee_message.author_id);` — Stopped typing.
- `if (msg_kind == PROTO_MSG_EDIT || msg_kind == PROTO_MSG_DELETE) {` — Part 12: MSG_EDIT & MSG_DELETE require verified AEAD + matching inner target & author.
- `if (store_delete_message(state->store, target_id,` — PROTO_MSG_DELETE
- `parent_id = payload.parent_id;` — Inner authenticated fields override wire hints if present.
- `if (decrypted && msg_kind == PROTO_MSG_POST) {` — Part 15: mentions and keywords can only be found after decryption, so notifications are decided here, on this device, never by the hub.
- `void app_e2ee_adopt_identity(AppState *state, const E2eeIdentity *id) {` — Part 15: this device takes the account's identity (from a linked device or a recovery-key backup). It replaces ours in memory, in the keychain and in the session record; then the (identical) key is published.

## `app_e2ee_state.h`
- **File overview:** End-to-end encryption state (Parts 9–10): 1:1 DM identity and group channel Sender Keys chains, owned by AppState on the main thread.
- `typedef struct {` — 1:1 DM E2EE identity & sealed backup (Part 9, app_e2ee.c).
- `E2eeIdentity identity;` — SECRET: wiped on shutdown.
- `#define APP_GROUP_MAX_RECEIVERS                                                \` — Group channel E2EE (Part 10, app_group.c): Sender Keys.
- `4096u` — Peer chains held in memory (~3 KiB each).
- `#define APP_GROUP_KEEP_EPOCHS 32u` — Per (channel, sender). Equal to the hub's mailbox depth (HUB_SENDER_KEY_KEEP_EPOCHS) and DB_SENDER_KEEP_EPOCHS: the hub re-sends its stored keys at every bootstrap, so a smaller client window would evict and re-install the same epochs over and over.
- `typedef struct {` — Our outgoing chain in one channel and who already holds it. Not persisted: every launch starts a new epoch (and so does any member leaving).
- `uint64_t channel_id;` — 0: free slot.
- `SkChain chain;` — SECRET. epoch 0: none yet (generate on next send).
- `uint64_t *recipients;` — Heap; user ids that were sent this epoch.
- `SkReceiver rx;` — SECRET.
- `uint64_t installed_seq;` — Lower = older; the oldest epoch is evicted first.
- `AppGroupReceiver *receivers;` — Heap.
- `void app_e2ee_shutdown(AppState *state);` — E2EE (app_e2ee.c, Part 9): device identity, key directory, 1:1 DM AEAD & Safety Numbers.
- `void app_group_shutdown(AppState *state);` — Group E2EE (app_group.c, Part 10): Sender Keys distribution, ratchet, rotation.
- `void app_group_leave_active(AppState *state);` — Leave the active channel / remove a member from it (creator only; the hub decides).

## `app_emoji.c`
- **File overview:** Emoji (Part 4), on the wiring layer: custom emotes, reactions, the picker and `:shortcode:` autocomplete.
- **File overview:** Life of a custom emote on screen: drawn -> LOAD_EMOTE job (disk cache, decode) -> texture strip \-> not cached: FETCH_BLOB -> STORE_EMOTE job (digest check, cache, decode) -> texture strip Adding one: modal (name) -> file dialog -> PREPARE_EMOTE job (read, check limits, cache) -> upload + EMOTE_ADD -> the hub broadcasts it. The modal stays open throughout (AddEmoteStage) and shows any refusal: which limit the image broke, a taken name, a failed upload. It closes when the hub announces the emote.
- `#include <SDL3/SDL.h>` — Reactions are never counted from live events. Every change is written to the database (idempotent by its hub-wide seq), then the loaded window's reactions are re-read from it, so live, backfilled and reloaded views can never disagree.
- `static bool app_emoji_is_adding(const AppState *state, AddEmoteStage stage);` — Adding an emote (defined below, used by the network handlers).
- `static void app_emoji_free_texture(void *texture, void *userdata) {` — Lifecycle
- `static bool app_emoji_on_emote_change(AppState *state, const NetEvent *evt, StrSlice name) {` — Network events
- `static bool app_emoji_on_emote_change(AppState *state, const NetEvent *evt, StrSlice name) {` — Part 21: an admin removed or renamed a known emote.
- `return false;` — A repeat: nothing changed.
- `return false;` — Unknown id: a new emote.
- `state->needs_redraw = true;` — Messages already on screen may mention it: draw them again.
- `store_apply_reaction(state->store, channel->id, evt->data.reaction.message_id, evt->data.reac...` — The database ignores a change older than the one it holds, so a copy that arrives twice (live and in a backfill) is harmless.
- `bool is_live = channel->sync == CHANNEL_SYNC_DONE;` — During a sync, SYNC_DONE moves the watermark: reactions of a backfill arrive in seq order but may be split across pages.
- `e->state = EMOTE_STATE_NONE;` — Asked for again when next drawn.
- `static void app_emoji_apply_to_window(MessageWindow *win, const StorePage *page, uint64_t fir...` — Reactions
- `return;` — A newer refresh is on its way.
- `NetCommand cmd = {0};` — Not applied locally: the hub's echo goes through the database like everyone else's, so counts never drift.
- `static void app_emoji_react_with(AppState *state, uint64_t message_id, StrSlice name) {` — Adds our reaction `name` unless it is already there (then removes it, like clicking the chip).
- `static bool app_emoji_sha_is_fetching(const EmoteTable *table, const uint8_t sha256[ATTACH_SH...` — Emote textures
- `static bool app_emoji_sha_is_fetching(const EmoteTable *table, const uint8_t sha256[ATTACH_SH...` — Several emotes may share one image (same digest, different names): every download and decode result applies to all of them.
- `emote->state = EMOTE_STATE_FETCHING;` — One download serves every name.
- `emote->state = EMOTE_STATE_FAILED;` — Retried on reconnect.
- `evt->data.blob.bytes = NULL;` — Moves into the job (released by submit on failure).
- `static void app_emoji_upload_strip(AppState *state, Emote *emote, const MediaResult *result) {` — UI thread (SDL rendering): uploads the decoded strip for one emote.
- `app_emoji_upload_strip(state, emote, result);` — Each name gets its own small texture, so eviction stays per emote.
- `static bool app_emoji_is_adding(const AppState *state, AddEmoteStage stage) {` — Adding an emote: every outcome is reported inside the dialog
- `static void app_emoji_add_failed(AppState *state, const char *fmt, ...) {` — Back to naming with the reason shown in red; the typed name is kept so another file can be picked straight away.
- `if (!app_emoji_is_adding(state, ADD_EMOTE_CHECKING) ||` — A dialog cancelled (or restarted) meanwhile: drop it, upload nothing.
- `static void app_emoji_on_announced(AppState *state, const NetEvent *evt) {` — The hub announced an emote: if it is ours, the dialog is done.
- `return false;` — Not about the emote.
- `return;` — Already choosing, checking or uploading.
- `state->modal_error[0] = '\0';` — The dialog stays open: the image check and the upload report here.
- `memcpy(state->add_emote_name, name.ptr, name.len);` — name.len <= EMOJI_MAX_NAME_BYTES (validated).
- `static void app_emoji_use(AppState *state, StrSlice name) {` — Per frame
- `static void app_emoji_use_text(AppState *state, StrSlice text) {` — Marks every ":name:" of a custom emote in `text` as drawn.
- `open = SIZE_MAX;` — "a:b:c" shares no colon between two names.
- `state->needs_reaction_refresh = false;` — One refresh per frame however many reactions arrived meanwhile.
- `void app_emoji_open_picker_in(AppState *state, uint64_t react_message_id, bool in_thread) {` — Picker and autocomplete
- `static StrSlice app_emoji_item_text(const AppState *state, bool is_custom, uint32_t index, ch...` — The text an item puts in the composer: the emoji itself, or ":name:" for a custom emote. Followed by a space so typing can go on.
- `InputEdit *edit = app_emoji_active_composer(state);` — Replaces the ":partial" typed so far in whichever composer has focus.

## `app_forward.c`
- **File overview:** Part 14B: quote and forward.
- `void app_prod_quote_message(AppState *state, uint32_t row) {` — Quote & Forward
- `b->forward_pending_target_channel_id = target->id;` — Re-read the cached plaintext attachment off-thread and re-encrypt for target channel.

## `app_group.c`
- **File overview:** Group channel End-to-End Encryption with Sender Keys (Part 10).
- **File overview:** Protocol and state machine: documentation/sender_keys.md. In short: Sending in a #channel uses OUR chain for it. Before each message: - no chain yet (new launch, or after a member left): generate a new epoch; - any member that left since this epoch was distributed: rotate; - any current member that does not hold the epoch yet: seal the chain to them pairwise (PACKET_SEND_SENDER_KEY). The hub delivers stored keys before history and relays them in order with messages on one TCP stream, so a key always precedes its messages. We keep a receiver copy of our own chain: the hub echoes our messages back, and they are decrypted (and stored) like anyone else's. MEMBER_LEFT: our chain in that channel is wiped at once (the leaver holds it) and the leaver's receiver chains are dropped. Receiver chains persist in the encrypted local database; skipped (out-of-order) message keys live in memory only, 64 per chain, 24 h. Peers whose identity key changed (TOFU warning) get nothing and are not trusted for signatures until the person accepts the new key.
- `static uint64_t app_group_bind_channel(const DirChannel *channel) {` — Part 16: what E2EE binds. Shared (federated) channels exist on two hubs under different local ids, so their ciphertext binds the channel's crypto_id and everyone's global id instead; storage and lookups keep the local ids.
- `static uint64_t app_group_bind_user(const AppState *state, const DirChannel *channel, uint64_...` — 0 when a shared channel's member has no global id yet (refused upstream).
- `static AppGroupReceiver *app_group_find_receiver(AppState *state, uint64_t channel_id, uint64...` — Receiver chains
- `static void app_group_drop_receivers(AppState *state, uint64_t channel_id, uint64_t sender_id) {` — Drops every receiver chain matching (channel, sender); sender 0 = anyone.
- `static void app_group_evict_old_epochs(AppState *state, uint64_t channel_id, uint64_t sender_...` — Keeps at most APP_GROUP_KEEP_EPOCHS per (channel, sender), dropping the oldest installed: messages of a long-retired epoch stay undecryptable.
- `static bool app_group_install(AppState *state, uint64_t channel_id, uint64_t sender_id, const...` — Installs a chain unless that epoch is already known (a replayed key distribution can never rewind a chain). Returns false when refused.
- `static void app_group_own_reset(AppOwnSenderKey *own) {` — Our own chains
- `static bool app_group_own_is_stale(const AppState *state, const AppOwnSenderKey *own) {` — Someone who holds this epoch is no longer a member: it must not be used again.
- `return own->chain.iteration == UINT32_MAX;` — Exhausted: start a new epoch.
- `static ErrCode app_group_own_rotate(AppState *state, AppOwnSenderKey *own) {` — A new epoch, and the receiver copy that decrypts our own echoes.
- `static ErrCode app_group_send_key_to(AppState *state, const AppOwnSenderKey *own, uint64_t re...` — Distribution
- `static ErrCode app_group_send_key_to_self(AppState *state, AppOwnSenderKey *own) {` — Part 15: our other devices share our identity but not this device's chain, so the epoch is also sealed to ourselves; the hub hands it to every session of the account (and keeps it for a device linked later).
- `static ErrCode app_group_distribute(AppState *state, AppOwnSenderKey *own) {` — Hands the current epoch to every member who lacks it. Members without a published key, or whose key changed, are skipped (and told about once).
- `static ErrCode app_group_prepare_send(AppState *state, const DirChannel *channel, AppOwnSende...` — Our chain for `channel`, rotated and distributed as needed, ready to seal.
- `app_group_own_reset(own);` — Never send under a half-distributed epoch.
- `static ErrCode app_group_seal_payload_v2(AppState *state, const DirChannel *channel, uint64_t...` — Sending
- `static ErrCode app_group_author_bundle(const AppState *state, uint64_t author_id, const E2eeP...` — Receiving
- `static ErrCode app_group_author_bundle(const AppState *state, uint64_t author_id, const E2eeP...` — Whose signature a group envelope must carry. Our own echoes are checked against the identity we hold, not the directory's copy of it.
- `static ErrCode app_group_open_bound(const AppState *state, const DirChannel *channel, AppGrou...` — Opens with the receiver rebound to the ids the ciphertext binds; the advanced chain is kept under the local ids.
- `const E2eePublicBundle *sender_key = NULL;` — Part 15: a key from ourselves comes from another of our devices; it is verified against the identity this device holds (the same one).
- `return;` — Already installed (re-sent at bootstrap).
- `static void app_group_forget_channel(AppState *state, uint64_t channel_id) {` — Membership changes
- `static void app_group_on_peer_removed(AppState *state, uint64_t channel_id, uint64_t user_id) {` — Another member left: our chain there is retired at once (the leaver holds it) and the next message starts a new epoch that they never receive.
- `void app_group_on_connection_change(AppState *state, bool is_online) {` — Keys queued just before a disconnect may never have reached the hub, so after one nobody is assumed to hold our chains: the next message re-sends them (members that already have an epoch ignore the copy). The epoch itself stays: rotating on every reconnect would only pile up epochs.

## `app_huddle.c`
- **File overview:** Group Huddles, Screen Sharing, Live Annotations, Local Recording, On-Device Captions & Calendar Integration controller (Part 19).
- `if (huddle_id_assigned && h->crypto != NULL) {` — Recreate crypto bound to authoritative huddle_id if we started it with temp id.
- `for (uint8_t i = 0; i < prev_count; i++) {` — Remove departed peers and rotate Group Media Key on membership change.

## `app_input.c`
- **File overview:** SDL event dispatch. Entry point of the input layer, which is split by job: app_keyboard.c (keys), app_shortcuts.c (Ctrl/Cmd), app_text_input.c (text fields, clipboard, selection), app_composer.c (sending), app_modal.c and app_modal_submit.c (dialogs), app_click*.c (clicks). All of them are part of the wiring layer and turn user actions into NetCommands and AppState changes.
- `app_media_attach_path(state, event->drop.data);` — The path the user dropped is only ever read; the upload is named by its digest, and its display name is sanitised by the worker.
- `app_presence_note_input(state);` — Part 15: back from away.
- `app_search_on_query_changed(state);` — Search as you type; unchanged text is a no-op.
- `if (!state->viewer.is_open) {` — The viewer's keys (Space, F) are commands, not typing.

## `app_input_internal.h`
- **File overview:** Declarations shared only by the input files (see app_input.c).
- `bool app_click_nav(AppState *state, const UiHit *hit);` — Every `app_click_*` handler returns false when the hit kind is not one of its own.

## `app_internal.h`
- **File overview:** Declarations shared only by the wiring layer (app.c and the app_*.c files). Components never include this header, which is what keeps the database headers out of them (CLAUDE.md §2).
- `void app_emoji_apply_reactions(AppState *state, const StorePage *page);` — Reactions carried by a message page or a reactions-only refresh.
- `StrSlice app_display_text(StrSlice text, char *buf, size_t cap);` — Text as it is shown: bidi controls removed, combining marks capped.
- `ErrCode app_e2ee_init(AppState *state, const DbSession *session);` — Part 9: initialize/unlock device E2EE identity from OS keychain or DB backup.
- `void app_group_on_stored_key(const DbSenderKey *key, void *userdata);` — Part 10: visitor for db_load_sender_keys at startup (app_group.c).
- `ErrCode app_storage_open(AppState *state, DbContext **out_db);` — Part 10 (app_storage.c): opens the account's database encrypted at rest, with its master key from the OS keychain (an in-memory key without one).
- `void app_search_on_page(AppState *state, StorePage *page);` — Part 10 / Part 18: search, tabs, sort, and full-history backfill (app_search.c).
- `void app_quick_switcher_open(AppState *state);` — Part 18: Quick Switcher, Back/Forward history, Pop-Out, Files Browser, Clipboard paste.
- `void app_draft_on_loaded(const DbDraft *draft, void *userdata);` — Part 12 (app_messaging.c): drafts, offline outbox, threads, unfurl worker.
- `void app_mark_read(AppState *state, DirChannel *channel);` — Part 14A (app_productivity.c). Marks everything in a channel read (unless "Mark unread" holds the open channel), in memory and on disk, and syncs the cursor to the hub.
- `void app_admin_after_success(AppState *state, ProtoAdminOp op, const NetEvent *evt);` — Part 21 (app_admin.c, app_admin_actions.c).
- `void app_notify_on_stored_prefs(const DbChannelPrefs *prefs, void *userdata);` — Part 15 (app_notify.c): DB visitors at startup.
- `bool app_group_parse_members(const AppState *state, StrSlice csv, uint64_t *out, size_t cap,...` — Part 15 (app_account.c): "ana, bo, @cy" -> ascending, de-duplicated ids of known users; on an unknown name, false and the name in `bad`.
- `ErrCode app_prod_b_init(AppState *state);` — Part 14B (app_productivity_b.c).

## `app_keyboard.c`
- **File overview:** Key presses. app_handle_key offers a key to each layer in turn: media viewer, shortcuts, Alt+arrows, popups, dialog Tab, newline, Shift selection, then plain editing.
- `static void app_step_channel(AppState *state, int32_t step) {` — Alt+Up / Alt+Down: previous / next channel in sidebar order.
- `static bool app_handle_shift_key(InputEdit *input, SDL_Keycode key, bool *needs_redraw) {` — Shift + a cursor key extends the field's selection.
- `static void app_viewer_handle_key(AppState *state, SDL_Keycode key) {` — While the media viewer is open it takes the keyboard: Esc closes it, Space plays or pauses, F toggles full screen, arrows seek a video.
- `bool is_primary_mod = (key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;` — Cmd on macOS, Ctrl elsewhere.
- `app_prod_cycle_unread(state, key->key == SDLK_DOWN);` — Part 14A: unread channels only.
- `return;` — Part 15: the @/# suggestions took it.
- `return;` — The autocomplete popup took it.
- `bool is_dialog_text = state->modal == MODAL_CHANNELS;` — Part 16: a multi-line dialog field (canvas, description) takes Enter as a newline; its buttons save.

## `app_later.c`
- **File overview:** Part 14B: saved items ("Later").
- `void app_prod_save_later(AppState *state, uint32_t row) {` — Later (Saved Items / Bookmarks)

## `app_media.c`
- **File overview:** Attachments (Part 3), on the wiring layer: connects the media worker pool, the transport's blob transfers, file dialogs and the player to AppState.
- **File overview:** Life of an attachment on screen: row drawn -> LOAD job (disk cache) -> thumbnail texture \-> not cached: FETCH_BLOB -> STORE job (digest check, cache) -> thumbnail texture Sending: dialog / drop -> PREPARE_UPLOAD job (read, hash, classify, cache) -> NET_CMD_UPLOAD -> progress -> the hub echoes the message.
- `#define APP_MEDIA_IDLE_MS 30000u` — Textures not drawn for this long are released (memory back to baseline).
- `APP_PICK_UPLOAD = 1,` — SDL_Event.user.code values.
- `typedef struct {` — Travels from a dialog callback (any thread) to the UI thread in an SDL user event. Heap-owned; freed by app_media_on_user_event.
- `const AppState *owner;` — The workspace that opened the dialog (Part 13).
- `uint64_t channel_id;` — Upload target.
- `uint64_t thread_root_id;` — Non-zero when picking for a thread reply.
- `uint8_t sha256[ATTACH_SHA256_BYTES];` — Blob to save.
- `char emote_name[EMOJI_MAX_NAME_BYTES + 1];` — APP_PICK_EMOTE.
- `static void app_media_free_texture(void *texture, void *userdata) {` — Helpers
- `static uint32_t app_media_box_max_side(const AppState *state) {` — Pixels of the largest chat box media can fill on this display.
- `entry->state = MEDIA_ENTRY_FAILED;` — Retried on reconnect.
- `AppUpload *app_media_track_upload(AppState *state, const Attachment *att) {` — Worker results
- `return;` — Tray was cleared or item removed while worker was preparing.
- `static void app_media_on_full_size(AppState *state, const MediaResult *result) {` — The viewer's full-size picture. Dropped if the viewer closed or moved on.
- `return;` — The thumbnail stays up: still better than nothing.
- `static void app_media_on_loaded(AppState *state, MediaResult *result) {` — Turns a decoded thumbnail into a texture (UI thread: SDL rendering).
- `return;` — Recycled meanwhile; it will be requested again if shown.
- `return;` — The user picked something else meanwhile.
- `static void app_media_stop_playback(AppState *state) {` — Playback
- `media_player_close(&pb->player);` — The decoder, file bytes and picture slots are tens of MB; nothing needs them until Play is pressed again.
- `void app_media_on_channel_switch(AppState *state) {` — Playback and the viewer belong to the chat they were opened from: leaving it must silence them, since their feed row is no longer on screen.
- `static void app_media_toggle_attachment(AppState *state, const Attachment *att) {` — Plays or pauses an audio or video attachment, starting it if needed.
- `media_player_toggle_pause(pb->player);` — NULL-safe while loading.
- `pb->max_side = state->viewer.is_open ? MEDIA_PLAYER_MAX_SIDE : app_media_box_max_side(state);` — Full screen shows the video big; the chat box only needs its size.
- `app_media_toggle_attachment(state, att);` — Not playing yet: start it.
- `static void app_media_open_viewer_attachment(AppState *state, const Attachment *att) {` — Full-window viewer
- `app_media_toggle_attachment(state, &v->attachment);` — Opening a video plays it.
- `v->did_set_fullscreen = !is_fullscreen;` — Only undo on close what we did: a window the user made fullscreen stays so.
- `static void SDLCALL app_media_dialog_done(void *userdata, const char *const *filelist, int fi...` — File dialogs and drops
- `static void SDLCALL app_media_dialog_done(void *userdata, const char *const *filelist, int fi...` — Runs on whatever thread SDL calls it from: only builds and posts an event.
- `job.encrypt_e2ee = true;` — Every file is end-to-end encrypted (Part 9 DMs, Part 10 groups).
- `SDL_ShowSaveFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), NUL...` — Only a default the user sees and can change: the sanitized display name.
- `free(event->user.data1);` — The workspace that asked is gone.
- `static void app_media_on_progress(AppState *state, const NetEvent *evt) {` — Network events
- `return;` — net_event_release frees the bytes.
- `evt->data.blob.bytes = NULL;` — Moves into the job (freed by submit on failure).
- `entry->state = MEDIA_ENTRY_NONE;` — Asked for again when next drawn.
- `memset(state->uploads, 0, sizeof(state->uploads));` — In-flight uploads die with the connection.
- `static void app_media_touch_attachment(AppState *state, const Attachment *att, uint64_t now_m...` — Per frame
- `if (state->viewer.is_open) {` — The viewer shows this thumbnail until its full-size picture arrives (and for a video, until playback starts), even if its row scrolled away.
- `ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata) {` — Lifecycle
- `if (state->media_event_type == 0) {` — Kept across account switches.
- `media_worker_stop(&state->media_worker);` — Before the cache it borrows.

## `app_media_state.h`
- **File overview:** Media uploads, staged composer attachments, audio/video playback, full-screen media viewer, and custom emote upload state owned by AppState.
- `#define APP_MEDIA_BOX_MAX_POINTS 400u` — Largest side of a feed thumbnail texture, in pixels (2x a 400-point box on HiDPI, rounded up). Bounds texture memory per image to 4 MiB. Pictures and videos show in a chat box at most this many points wide or tall (chat_feed.c's ATT_MAX_W). They are decoded at that size times the display density, never larger: extra pixels would only cost memory.
- `#define APP_EMOJI_MAX_SUGGESTIONS 8u` — Rows in the `:shortcode` autocomplete popup.
- `typedef enum {` — Progress of the "Add a custom emote" dialog. It stays open until the hub confirms the emote, so every refusal (bad image, taken name, failed upload) is shown in the dialog, where the person is looking.
- `ADD_EMOTE_NAMING,` — Typing a name; "Choose image..." starts the rest.
- `ADD_EMOTE_CHOOSING,` — The file dialog is open.
- `ADD_EMOTE_CHECKING,` — A worker is reading and decoding the file.
- `ADD_EMOTE_UPLOADING,` — Sent; waiting for the hub to announce it.
- `typedef struct {` — An attachment being sent: shown in the composer with its progress.
- `typedef struct {` — A file staged in a composer tray before sending (may be paired with text or batched with other files).
- `uint8_t *bytes;` — Owned (bigbuf); ready once is_ready.
- `SDL_Texture *preview;` — Owned; NULL while loading or for non-visual files.
- `typedef struct {` — The one audio or video attachment currently playing (or paused).
- `bool is_loading;` — Waiting for the worker to read the file.
- `MediaPlayer *player;` — Freed as soon as playback ends (status keeps ENDED, texture keeps the last picture); pressing Play again reads the file back in.
- `SDL_Texture *texture;` — Streaming I420 texture for video pictures.
- `uint32_t max_side;` — Picture size the player decodes to (pixels).
- `typedef struct {` — A picture or video shown over the whole window (Esc or X closes it).
- `Attachment attachment;` — A copy: its feed row may page out meanwhile.
- `SDL_Texture *texture;` — Pictures are decoded again at full size (the feed's thumbnail is only as big as a chat box); until then the thumbnail is shown.
- `SDL_Texture *texture;` — Owned. NULL while loading or for videos.
- `uint32_t tex_width;` — Pixels of `texture`.
- `bool did_set_fullscreen;` — We made the window fullscreen: undo on close.
- `ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);` — Media (app_media.c): attachments, the worker pool and playback.
- `void app_media_drain(AppState *state);` — Worker results, playback clock and texture trimming; once per loop.
- `void app_media_on_net_event(AppState *state, NetEvent *evt);` — Transfer events. Takes ownership of BLOB_FETCHED bytes.
- `void app_media_after_layout(AppState *state, const FeedLayoutInfo *info);` — Requests thumbnails for the rows just drawn; protects their textures.
- `bool app_media_event_is_for(const AppState *state, const SDL_Event *event);` — Part 13: file dialog results belong to the workspace that opened the dialog; main.c routes them (or drops them when it was closed).
- `void app_media_open_viewer(AppState *state, uint32_t row);` — The full-window viewer for a feed row's picture or video.
- `void app_media_on_channel_switch(AppState *state);` — Stops audio/video playback and closes the viewer when leaving a chat.
- `void app_media_viewer_toggle_fullscreen(AppState *state);` — Makes the window itself fullscreen (or back) while the viewer is open.
- `bool app_media_is_animating(const AppState *state);` — True while something on screen animates (playback, progress).
- `AppUpload *app_media_track_upload(AppState *state, const Attachment *att);` — Registers an upload in the composer's progress list (NULL when full).
- `ErrCode app_emoji_init(AppState *state);` — Emoji (app_emoji.c): emotes, reactions, picker and autocomplete.
- `void app_emoji_on_media_result(AppState *state, MediaResult *result);` — Worker results for emote jobs.
- `bool app_emoji_on_blob(AppState *state, NetEvent *evt);` — A fetched blob that belongs to an emote; returns true if it took it.
- `void app_emoji_after_layout(AppState *state, const FeedLayoutInfo *info);` — After each frame: loads emotes that were drawn, refreshes reactions.
- `uint32_t app_emoji_next_frame_ms(const AppState *state);` — Milliseconds until an animated emote on screen changes (UINT32_MAX: none).
- `size_t app_emoji_suggestions(const AppState *state, EmojiMatch *out, size_t cap,` — Autocomplete suggestions for the `:partial` before the composer's cursor (0 when none should show). *out_start (may be NULL): offset of the ':'.
- `bool app_emoji_handle_key(AppState *state, SDL_Keycode key);` — Keyboard for the autocomplete popup; true when the key was used.
- `void app_emoji_on_emote_file(AppState *state, bool has_path);` — The emote file dialog closed (has_path false: cancelled).
- `bool app_emoji_on_server_error(AppState *state, ErrCode code);` — Refusals that belong to an emote being added; true when it was one.

## `app_messaging.c`
- **File overview:** Part 12 wiring: Threads, Threads View, Edit/Delete, Persistent Drafts, Offline Compose Queue, Clickable Links, and Opt-In Client-Side Unfurling.
- `static AppDraft *app_draft_append(AppState *state) {` — Persistent Drafts
- `static AppDraft *app_draft_append(AppState *state) {` — One more slot at the end of the drafts array, or NULL at the cap / out of memory.
- `void app_outbox_on_loaded(const DbOutboxItem *entry, void *userdata) {` — Offline Compose Queue (pending_outbox)
- `i++;` — Keep in outbox (deterministic order: stop flushing this channel or retry later).
- `if (it->channel_id == state->active_channel_id) {` — Mark in-window queued entry as pending so MESSAGE_ACK reconciles it cleanly.
- `void app_thread_open(AppState *state, uint64_t channel_id, uint64_t root_id) {` — Threads & Threads View
- `void app_edit_begin(AppState *state, uint64_t message_id) {` — Message Editing & Deletion
- `void app_open_link(AppState *state, StrSlice url) {` — Clickable Links, Code Copy & Opt-In Client-Side Unfurling
- `if (url.len > 1u && url.ptr[0] == '#') {` — Part 20: clickable #channel links jump straight to the referenced channel.
- `return;` — Already cached or in flight.

## `app_messaging_state.h`
- **File overview:** Messaging, feed layout anchoring, local search, threads, drafts, offline outbox, and opt-in link unfurling state owned by AppState on the main thread.
- `#define APP_PAGE_SIZE 200u` — Messages per database page while scrolling, and how close (in rows) to an edge of the loaded window the user gets before the next page is requested.
- `typedef struct {` — Keeps the feed visually still when rows above the viewport change height or a page is inserted above: after the change, the message `message_id` is put back `offset` points below the top of the viewport.
- `typedef struct FeedLayoutInfo {` — What the last layout of the feed showed, reported back after each frame.
- `size_t first;` — Window rows [first, end) were laid out.
- `const float *measured;` — Heights of those rows (end - first values).
- `float width;` — Feed width they were measured at.
- `FeedAnchor anchor;` — Captured before any height changed.
- `#define APP_SEARCH_MAX_HITS 50u` — Local search (Part 10, app_search.c): Ctrl/Cmd+F.
- `char snippet[APP_SEARCH_SNIPPET_BYTES];` — UTF-8, cut on a character boundary.
- `uint32_t request_id;` — Newest request; older answers are dropped.
- `AppSearchTab tab;` — Part 18: Messages / Files / Channels / People.
- `AppSearchSort sort;` — Part 18: Relevance vs. Most Recent.
- `uint32_t selected;` — Keyboard highlight.
- `char last_query[256 + 1];` — DB_SEARCH_MAX_QUERY: what the hits answer.
- `bool backfill_active;` — Part 18: "Index All History" background backfill state.
- `uint64_t quota_used_bytes;` — Part 18: server-reported storage quota from BLOB_PUT_READY.
- `#define APP_THREADS_MAX_ITEMS 128u` — Part 12: Threads, Drafts, Offline Outbox, Opt-In Link Unfurling.
- `bool has_focus;` — When true (and modal == MODAL_NONE), keyboard edits
- `uint64_t channel_id;` — thread.input.
- `bool is_active;` — True when viewing the sidebar "Threads" inbox.
- `void app_search_open(AppState *state);` — Search (app_search.c, Part 10).
- `void app_search_on_query_changed(AppState *state);` — The query field changed: asks the store thread (never the network).
- `void app_prefs_init(AppState *state);` — Preferences & VS Code themes (app_prefs.c, Part 11).
- `void app_prefs_save(const AppState *state);` — Part 22.
- `void app_thread_open(AppState *state, uint64_t channel_id, uint64_t root_id);` — Part 12: Threads, Edit/Delete, Drafts, Offline Outbox, Links & Unfurling.

## `app_modal.c`
- **File overview:** Dialog lifecycle: field counts, opening, closing and focus.
- `uint32_t app_modal_field_count(const AppState *state) {` — Dialog fields and focus
- `case MODAL_STATUS:    return 2;` — Emoji, text.
- `case MODAL_DEVICE_LINK:` — A recovery key, only while this device still needs its keys.
- `case MODAL_SIGN_IN:   return app_auth_field_count(state);` — The welcome screen's form.
- `case MODAL_CHANNELS:  return app_channels_field_count(state);` — Part 16: per view.
- `case MODAL_REPORT:    return app_admin_field_count(state);` — Part 21: per tab.
- `case AUTH_FIELD_TOTP_CODE:    return false;` — One-time: seeing what was typed helps.
- `void app_modal_clear_fields(AppState *state) {` — Passwords typed into the sign-in dialog never outlive it.
- `return;` — Nothing else works until the account is signed in.
- `app_profile_open(state);` — Only this tab shows our profile in the fields.
- `void app_modal_close(AppState *state) {` — Closing the emote dialog abandons an add in progress: a pending check is dropped, and an upload already sent may still complete (and be announced). The sign-in dialog cannot be dismissed: without it the app has no account.
- `if (state->is_added_workspace && !state->has_account) {` — A workspace added with "+" that never signed in can be dropped (main.c closes it); the first one cannot: the app needs an account.
- `app_channels_on_modal_close(state);` — Saves a canvas being edited.
- `void app_modal_cycle_focus(AppState *state, bool is_backwards) {` — Tab / Shift+Tab move between a dialog's fields.

## `app_modal_submit.c`
- **File overview:** What Enter or the confirm button of each dialog does.
- `static size_t app_normalize_name(StrSlice in, bool is_channel, char *out, size_t cap) {` — Typed names are normalised before validation: "#My Team" -> "my-team", "@Alice" -> "Alice". The result is written into out (cap > 32 bytes).
- `memcpy(state->pending_channel, name.ptr, name.len);` — Switch to it as soon as the hub announces it.
- `const DirUser *user = NULL;` — Every user on the hub is in the directory (bootstrap sends them all).
- `void app_search_open_selected(AppState *state, uint32_t hit) {` — Enter on a search result opens it where it was said.
- `app_emoji_submit_emote_name(state, input_edit_trimmed(&state->modal_inputs[0]));` — Emote names are case-sensitive shortcodes: validated as typed.
- `char buf[PROTO_MAX_NAME_BYTES + 2];` — One spare byte detects "too long".

## `app_notify.c`
- **File overview:** Part 15: who hears about a new message, and how. Decided here, after decryption, so the hub never learns who was mentioned or what anyone muted (ui/notify_rules.h holds the pure rules, unit tested). Also the Activity feed (mentions and keyword alerts) and the Dock badge count.
- `#define APP_NOTIFY_FRESH_MS (2 * 60 * 1000)` — Older messages are history being synced.
- `void app_notify_on_stored_prefs(const DbChannelPrefs *prefs, void *userdata) {` — Startup (DB visitors) and settings
- `AppActivityItem *item = &state->notify.activity[state->notify.activity_count++];` — Newest first already.
- `static uint32_t app_notify_hits(const AppState *state, StrSlice body) {` — Mentions
- `static void app_activity_push(AppState *state, const AppActivityItem *item) {` — Activity
- `return;` — Already listed (a re-delivered message).
- `static bool app_notify_is_viewing(const AppState *state, const DirChannel *channel) {` — A new message
- `bool is_read = msg->message_id <= msg->channel->last_read_id || in.is_viewing;` — Read elsewhere already (another device moved the cursor past it).
- `bool is_own_msg = false;` — Only record reactions directed at our own messages.

## `app_notify_state.h`
- **File overview:** Part 15 presence, @groups, desktop notifications, Activity feed, and @/# mention autocomplete state owned by AppState on the main thread.
- `uint64_t *member_ids;` — Owned (malloc), ascending; NULL when empty.
- `typedef enum {` — Values match DbActivityKind (db.h), which the UI may not include.
- `int64_t at_ms;` — Wall clock.
- `typedef struct OsNotify OsNotify;` — ui/os_notify.h
- `ProtoPresence chosen;` — ONLINE, AWAY or DND as the person set it.
- `ProtoPresence sent;` — Last sent this connection (OFFLINE = nothing yet).
- `int64_t last_input_ms;` — Monotonic: last key or mouse activity.
- `bool is_idle;` — Away automatically after prefs.notify_idle_minutes.
- `AppUserGroup *groups;` — Heap array of APP_MAX_USER_GROUPS.
- `AppActivityItem *activity;` — Heap array of APP_ACTIVITY_MAX, newest first.
- `bool is_activity_open;` — The Activity view replaces the feed.
- `KeywordList keywords;` — Parsed from prefs.notify_keywords.
- `OsNotify *os;` — Banners, badge, tray, sound. NULL headless.
- `int64_t last_alert_ms;` — Monotonic: banners are rate limited.
- `uint64_t card_user_id;` — Whose profile the side panel shows.
- `bool is_profile_open;` — The profile side panel is open. It takes the right pane before the thread and pins panels; opening either closes it, and opening it closes pins and takes keyboard focus off the thread composer (the thread stays open underneath and shows again on close).
- `bool is_profile_menu_open;` — The profile panel's ⋮ menu. Any click except the ⋮ button closes it (app_handle_click), before the clicked action runs.
- `uint64_t notify_channel_id;` — MODAL_CHANNEL_NOTIFY.
- `StatusClearChoice status_clear;` — MODAL_STATUS.
- `uint32_t mention_index;` — Highlighted @/# suggestion.
- `size_t mention_dismissed_at;` — Sigil offset Esc closed (SIZE_MAX = none).
- `typedef struct {` — A new message as the notification rules see it (after decryption).
- `StrSlice body;` — Plain text; empty when it could not be decrypted.
- `uint64_t parent_id;` — Thread reply: its root.
- `typedef enum {` — Notification preferences toggles (app_prefs.c), saved at once.
- `typedef struct {` — @name / #channel autocomplete in the composer (app_notify.c).
- `char sigil;` — '@' or '#'.
- `size_t start;` — Byte offset of the sigil in the composer.
- `[PROTO_MAX_NAME_BYTES + 2];` — Inserted text, without sigil.
- `ErrCode app_account_init(AppState *state);` — Part 15: presence and @groups (app_account.c).
- `int64_t app_account_next_deadline_ms(const AppState *state);` — Monotonic deadline of the next idle check or device-link expiry; -1 = none.
- `ProtoPresence app_presence_effective(const AppState *state);` — What others see: AWAY while idle unless DND was chosen.
- `bool app_group_save(AppState *state, uint64_t group_id, StrSlice name,` — Creates (group_id 0) or replaces a group from "ana, bo"; false with a reason in `error` when a member is unknown or the name is invalid.
- `void app_notify_reload_keywords(AppState *state);` — Part 15: notifications and the Activity feed (app_notify.c).
- `uint32_t app_settings_field_count(const AppState *state);` — Fields of the Settings tab in view (app_modal.c).
- `void app_settings_notify_submit(AppState *state);` — Notifications tab "Save": keywords and quiet hours (app_notify.c).
- `void app_status_open(AppState *state);` — MODAL_STATUS (app_profile.c): emoji status, text and when it clears.
- `void app_user_card_open(AppState *state, uint64_t user_id);` — Opens someone's profile in the right side panel (app_profile.c). Closes an open dialog first, since the panel is not one.
- `void app_profile_action(AppState *state, AccountAction action, uint32_t param);` — Profile panel buttons, menu items and rows. Copies go through SDL's clipboard and report by app_notice; the member ID copied is the local directory id.
- `void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which);` — Notification preferences (app_prefs.c), saved at once.
- `bool app_prefs_set_quiet_hours(AppState *state, StrSlice start, StrSlice end);` — "HH:MM" each; false (nothing changed) when either does not parse.
- `bool app_prefs_set_keywords(AppState *state, StrSlice csv);` — Comma-separated; false when a keyword is too long or there are too many.
- `void app_prefs_cycle_idle_minutes(AppState *state);` — 5, 10, 15, 30, 60, never.
- `void app_notify_on_reaction(AppState *state, uint64_t channel_id,` — Part 20: record a live reaction on our own message in the Activity view.
- `void app_notify_on_channel_open(AppState *state, DirChannel *channel);` — Opening a channel reads its mentions (badge and Activity entries).
- `void app_notify_snooze(AppState *state, uint32_t minutes);` — Snooze banners and sounds for `minutes` (0 resumes).
- `uint32_t app_notify_badge_count(const AppState *state);` — Unread mentions plus unread direct messages (the Dock badge).
- `bool app_mention_suggestions(const AppState *state, AppMentionSuggestions *out);` — @name / #channel autocomplete in the composer (app_notify.c). False when the cursor is not in an @ or # token (or it was dismissed).
- `void app_mention_accept(AppState *state, uint32_t index);` — Replaces the token with the chosen suggestion and a trailing space.
- `bool app_mention_handle_key(AppState *state, SDL_Keycode key);` — Up/Down/Tab/Enter/Esc while suggestions show; false otherwise.
- `void app_settings_notify_fill(AppState *state);` — Fills the Notifications tab's fields from the saved preferences.

## `app_part18.c`
- **File overview:** Part 18 UI controllers: Quick Switcher (Cmd/Ctrl+K), Back/Forward history, Pop-Out conversations, Files Browser, and Clipboard Image Paste.
- `void app_quick_switcher_open(AppState *state) {` — Quick Switcher (Cmd/Ctrl+K)
- `for (size_t i = 0; i < state->dir.channel_count; i++) {` — Channels, DMs, Group DMs.
- `for (size_t i = 0; i < state->dir.user_count; i++) {` — People (for starting a DM).
- `void app_nav_back(AppState *state) {` — Back / Forward Navigation History
- `void app_popout_current(AppState *state) {` — Multi-Window Pop-Out Conversations
- `void app_files_browser_open(AppState *state, int8_t kind_filter) {` — Files Browser
- `bool app_media_paste_clipboard(AppState *state) {` — Clipboard Image Paste (SDL_GetClipboardData)

## `app_personal_sync.c`
- **File overview:** Part 14B: end-to-end encrypted sync of Later and Reminders between the devices of one account.
- `void app_prod_b_persist_bookmark(AppState *state, const BookmarkItem *item) {` — Personal Encrypted Sync (Later + Reminders)

## `app_polish.c`
- **File overview:** Part 22: the app side of the signed auto-updater and of UI languages.
- `static uint64_t g_last_auto_check_ms;` — One automatic check a day for the whole process, however many workspaces have update checks on (main thread only).
- `static bool polish_try_locales_dir(AppPolish *p, const char *dir) {` — Languages
- `static void polish_find_locales_dir(AppPolish *p) {` — Installed layouts first; the source tree last, for development builds.
- `const char *base = SDL_GetBasePath();` — Ends with a separator.
- `return ERR_TOO_LARGE;` — Checked before reading it into memory.
- `static void polish_scan_locales(AppPolish *p) {` — Fills p->locales from the folder's *.json (en.json is the msgid list).
- `static const PolishLocale *polish_system_locale(const AppPolish *p) {` — "pt-BR" from SDL's preferred locales, falling back to "pt".
- `i18n_set_active(cat);` — NULL = English.
- `static void polish_start_check(AppState *state) {` — Updates
- `char url[UPDATER_PATH_MAX + 16u];` — The OS opens it and checks the publisher signature again (Gatekeeper / SmartScreen); Clack never executes it directly.
- `ErrCode app_polish_init(AppState *state) {` — Lifecycle and actions

## `app_polish.h`
- **File overview:** Part 22 app-layer state: the opt-in signed auto-updater, UI languages and keyboard focus navigation. Owned by AppState (state->polish), main thread.
- `#define POLISH_CHECK_DELAY_MS  (30u * 1000u)` — First check after start.
- `typedef enum {` — Settings > About & Language controls: CLAY_IDI(POLISH_ACTION_ID, polish_action_index(...)).
- `POLISH_ACT_LANGUAGE_SET,` — param: 0 system language, 1 English, else locales[param - 2].
- `POLISH_UPDATE_NO_KEY,` — This build pins no release key: updates are off.
- `POLISH_UPDATE_AVAILABLE,` — Installer we can fetch.
- `POLISH_UPDATE_EXTERNAL,` — Newer, but the package manager updates this install.
- `POLISH_UPDATE_READY,` — Verified installer on disk.
- `POLISH_UPDATE_REFUSED,` — Rollback / expired / bad signature: an attack or a broken mirror.
- `POLISH_UPDATE_FAILED,` — Network or disk error.
- `UpdaterConfig update_cfg;` — Updates.
- `char locales_dir[UPDATER_PATH_MAX];` — Languages found in the locales folder.
- `ErrCode app_polish_init(AppState *state);` — Part 22 (app_polish.c).

## `app_prefs.c`
- **File overview:** User preferences, VS Code theme presets, and custom JSONC theme import (Part 11).
- `static StrSlice app_prefs_file_stem(const char *path) {` — Extracts the filename stem (without directory or .json suffix) as a fallback id.
- `StrSlice bare = id;` — Check custom themes by "custom:<id>" or bare "<id>".
- `static void app_prefs_set_custom_id(AppState *state, const char *id) {` — Saves "custom:<id>"; a long id that would not fit with the prefix is saved bare, which the loader also accepts, instead of a truncated id that would match nothing.
- `if (state->themes_dir[0] != '\0') {` — Persist the validated JSON into <data-dir>/themes/<safe_id>.json.
- `size_t slot = state->custom_theme_count;` — Replace existing custom slot with same id, or append if space remains.
- `void app_prefs_save(const AppState *state) {` — Part 14A: turning receipts on shares our cursor from the next read on; turning them off stops sharing at once (the hub keeps our cursor private from then on) and hides other people's. Part 22: app_polish.c changes the update and language fields itself.
- `void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which) {` — Part 15: notification preferences

## `app_productivity.c`
- **File overview:** Part 14A: pinned messages, unreads ("Mark unread", the "New messages" divider, All Unreads, unread cycling), typing indicators, opt-in read receipts and clack:// permalinks. Wiring layer: talks to the transport and the store; the pure logic lives in ui/pins, ui/unread, ui/typing, ui/receipts and ui/permalink.
- `return NULL;` — Only messages the hub has numbered can be pinned or linked.
- `static void app_prod_flush_cursor(AppState *state) {` — Read cursors (coalesced; the hub drops floods silently)
- `return;` — WELCOME re-sends the active channel's cursor.
- `app_prod_flush_cursor(state);` — One pending channel at a time.
- `static void app_prod_set_cursor(AppState *state, DirChannel *channel, uint64_t last_read_id) {` — Sets our cursor exactly (it may move backward) and recounts the unread messages on the store thread (answered through app_prod_on_page).
- `static void app_prod_on_own_cursor(AppState *state, const NetEvent *evt) {` — Our cursor, set on another of our devices (or replayed at bootstrap).
- `if (is_backward && evt->data.read_cursor.read_at_ms < state->prod.connected_wall_ms) {` — A backward move older than this connection is the hub's stale copy of a cursor we advanced while offline: ours wins (and was just re-sent).
- `static void app_prod_request_pins(AppState *state) {` — Network events
- `if (state->prod.is_pins_loading) {` — The store answers in queue order, so the panel sees this write.
- `pins_clear(&state->prod.pins);` — The bootstrap re-sends every pin and cursor: start from the hub's view.
- `void app_prod_on_composer_edit(AppState *state) {` — Typing (ours)
- `int64_t app_prod_next_deadline_ms(const AppState *state) {` — Deadlines (event-driven: -1 when idle)
- `void app_prod_on_channel_switch(AppState *state, const DirChannel *channel) {` — Channel switches and unreads
- `state->prod.is_holding_unread = true;` — Until the channel is left.
- `state->feed_anchor.offset = 48.0f;` — Leave the divider itself in view.
- `app_jump_to_message(state, state->active_channel_id, state->prod.divider_read_id);` — Not loaded: open the page that ends with the last read message.
- `static uint32_t counts[DIR_MAX_CHANNELS];` — UI thread only.
- `static void app_prod_send_pin(AppState *state, uint64_t message_id, bool is_pinned) {` — Pins
- `app_thread_close(state);` — One side panel at a time.
- `static void app_prod_preview(StrSlice body, char *out, size_t cap) {` — One line of the body: control characters and newlines become spaces, cut on a UTF-8 boundary.
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.
- `if (channel == NULL || page->has_failed || channel->last_read_id != page->last_read_id) {` — A later local mark-read moved the cursor again: this count is stale.
- `void app_prod_copy_link(AppState *state, uint32_t row) {` — Permalinks
- `if (dir_find_channel(&state->dir, link->channel_id) == NULL) {` — Local only: the link selects a channel we already belong to. It never joins, connects or sends a message.

## `app_productivity_b.c`
- **File overview:** Part 14B controller core: lifecycle, event and media-result dispatch, and helpers shared by app_personal_sync.c, app_later.c, app_reminders.c, app_scheduled.c, app_forward.c, app_snippets.c and app_translate.c.
- `ErrCode app_prod_b_init(AppState *state) {` — Lifecycle & DB restore
- `return app_prod_b_forward_on_read(state, result) || app_prod_b_snippet_on_read(state, result);` — A pending forward is checked before the snippet cache.

## `app_productivity_internal.h`
- **File overview:** Declarations shared only by the Part 14B files (see app_productivity_b.c).
- `#define APP_FORWARD_STAGE_TOKEN 0xFFFFFFFFu` — Marks a prepared upload as a forwarded attachment rather than a staged file or snippet.
- `bool app_prod_b_forward_on_read(AppState *state, const MediaResult *result);` — The `*_on_read` functions return false when the result is not theirs.

## `app_productivity_state.h`
- **File overview:** Part 14 productivity state: pins, unreads, typing, read receipts, Later bookmarks, reminders, scheduled messages, forwarding, snippets, and opt-in translation, owned by AppState on the main thread.
- `#define APP_CURSOR_SEND_INTERVAL_MS 1000` — Read cursors we send are coalesced to one per APP_CURSOR_SEND_INTERVAL_MS (the hub drops floods silently).
- `char preview[APP_PIN_PREVIEW_BYTES];` — Sanitized, single line.
- `bool is_pins_open;` — The Pinned Messages side panel for the active channel.
- `bool is_unreads_filter;` — "All Unreads": the sidebar lists only channels with unread messages.
- `bool has_divider;` — The red "New messages" divider: the read watermark captured when the channel was opened (before it was marked read).
- `bool is_holding_unread;` — After "Mark unread from here" the channel stays unread while it is open; switching away and back reads it again.
- `uint64_t cursor_pending_channel_id;` — Coalesced READ_CURSOR send (0 = nothing pending).
- `int64_t cursor_last_sent_ms;` — Monotonic.
- `int64_t cursor_deadline_ms;` — Monotonic; 0 = none.
- `int64_t connected_wall_ms;` — Wall clock at WELCOME (stale bootstrap cursors).
- `AppProdB *b;` — Part 14B state (heap-owned; NULL after shutdown).
- `void app_prod_on_net_event(AppState *state, const NetEvent *evt);` — Part 14A (app_productivity.c): pins, unreads, typing, receipts, permalinks.
- `void app_prod_on_message(AppState *state, uint64_t channel_id,` — A message from `author_id` arrived in a channel: they stopped typing.
- `void app_prod_on_composer_edit(AppState *state);` — The composer changed in the active channel (throttled TYPING send).
- `void app_prod_on_channel_switch(AppState *state, const DirChannel *channel);` — Channel switch: capture the divider watermark (before marking read).
- `void app_prod_queue_cursor(AppState *state, uint64_t channel_id);` — Our read cursor for a channel moved forward (mark read): sync it.
- `int64_t app_prod_next_deadline_ms(const AppState *state);` — Monotonic deadline for the next app_prod_tick, or -1 when none (idle).
- `void app_prod_tick(AppState *state, int64_t now_ms);` — Expires typing indicators and flushes a coalesced read cursor.
- `void app_prod_cycle_unread(AppState *state, bool is_forward);` — Alt+Shift+Up/Down: the next / previous channel with unread messages.
- `bool app_open_permalink(AppState *state, const Permalink *link);` — Opens a clack:// permalink if it names this workspace's pinned hub and a channel we already know. True when it was handled (opened or refused with a notice); false when the hub is not this workspace's.
- `bool app_permalink_is_ours(const AppState *state, const Permalink *link);` — True when this workspace's pinned hub is the one the permalink names.
- `void app_prod_save_later(AppState *state, uint32_t row);` — Part 14B (app_productivity_b.c and the files it lists): Later, Reminders, Scheduled, Forward/Quote, Snippets, and Opt-in Message Translation.

## `app_profile.c`
- **File overview:** Profiles (Part 5), on the wiring layer: profile announcements, avatar pictures and the profile settings dialog.
- **File overview:** Life of an avatar on screen (keyed by the rendition's SHA-256): drawn -> LOAD_AVATAR job (disk cache, decode, circle mask) -> texture \-> not cached: FETCH_BLOB -> STORE_AVATAR job (digest check, cache, decode) -> texture A profile change announces new digests. Entries for the old digests are simply no longer drawn and age out; digests that did not change keep their texture and file, so nothing is downloaded twice.
- `#include <SDL3/SDL.h>` — Changing ours: dialog -> file dialog -> PREPARE_AVATAR job (crop square, shrink, re-encode as PNG: EXIF and every other metadata dropped) -> preview -> "Save" uploads it -> the hub re-encodes it into the 64 and 256 px renditions and announces our new profile to everyone, us included.
- `#define APP_PROFILE_MAX_MEMBER_AVATARS 200u` — Members whose avatars are loaded per frame (the member list draws at most this many rows).
- `static void app_profile_free_texture(void *texture, void *userdata) {` — Lifecycle
- `static void app_profile_store(AppState *state, const NetEvent *evt) {` — Profile announcements
- `ErrCode err = store_set_profile(state->store, row);` — Copies it; keeps revisions monotonic.
- `static void app_profile_request_fetch(AppState *state, AvatarEntry *entry) {` — Avatar textures
- `entry->state = AVATAR_STATE_FAILED;` — Retried on reconnect.
- `static void app_profile_use(AppState *state, const AvatarPair *avatar, bool is_large) {` — Marks an avatar as drawn this frame and loads it if needed.
- `app_profile_use_user(state, state->self_user_id, false);` — Sidebar.
- `evt->data.blob.bytes = NULL;` — Moves into the job (released by submit on failure).
- `static SDL_Texture *app_profile_texture(AppState *state, const MediaImage *image) {` — UI thread (SDL rendering). NULL when the image cannot become a texture.
- `SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);` — The circle mask is alpha.
- `return;` — Recycled meanwhile.
- `entry->state = AVATAR_STATE_NONE;` — Asked for again when next drawn.
- `void app_profile_discard_edit(AppState *state) {` — The profile dialog
- `memset(edit, 0, sizeof(*edit));` — stage = AVATAR_EDIT_KEEP.
- `static int16_t app_profile_local_offset_min(void) {` — This computer's offset from UTC now, in minutes (shown as the person's local time on their profile card).
- `static bool app_profile_read_extras(AppState *state, const DirUser *self, ProfileExtrasText *...` — Our extras as the Profile tab has them (status emoji and expiry kept).
- `static bool app_profile_send(AppState *state, StrSlice name, StrSlice status, StrSlice bio,` — Sends the whole profile: v14 SET_PROFILE replaces the extras too, so they always travel together.
- `return;` — The dialog closed meanwhile.
- `return;` — Cancelled (or an unusable path): keep the current avatar.
- `return;` — Abandoned; media_result_release frees the bytes.
- `result->data.avatar_prepared.bytes = NULL;` — Ours now.
- `static bool app_profile_check_texts(AppState *state, StrSlice name, StrSlice status, StrSlice...` — The three texts as typed, checked; false with modal_error set.
- `app_send_command(state, &cmd);` — Took the bytes; released on failure.
- `return;` — Wait for the picture.
- `static const char *const STATUS_DEFAULT_EMOJI = "speech_balloon";` — Part 15: emoji status (MODAL_STATUS) and profile cards
- `static int64_t app_status_expiry_ms(StatusClearChoice choice) {` — Wall-clock time a status set now clears at (0 = never).
- `local.tm_mday += (7 - local.tm_wday) % 7;` — Through Sunday night.
- `if (emoji.len >= 2 && emoji.ptr[0] == ':' && emoji.ptr[emoji.len - 1] == ':') {` — ":palm_tree:" and "palm_tree" mean the same shortcode.

## `app_reminders.c`
- **File overview:** Part 14B: reminders.
- `static void app_prod_b_add_reminder(AppState *state, uint64_t channel_id, uint64_t message_id,` — Reminders (/remind, presets, low-power timer, due banner)
- `delta = 60000ll;` — Re-evaluate minute boundary smoothly without busy-waiting.

## `app_scheduled.c`
- **File overview:** Part 14B: scheduled messages.
- `void app_prod_toggle_send_later_menu(AppState *state) {` — Scheduled Messages ("Send Later")

## `app_search.c`
- **File overview:** Local full-text & structured Power Search, Ctrl/Cmd+F (Part 10 + Part 18).
- **File overview:** Queries go to the store thread, which runs them against the FTS5 index inside the encrypted local database: the hub never sees what is searched (it could not anyway: it only holds ciphertext). Each keystroke sends a new request; answers to older ones are dropped by request id.
- `state->search.request_id = request_id;` — Late answers to a previous search stay stale.
- `static void app_search_snippet(StrSlice body, char *out, size_t cap) {` — The start of a body, cut on a character boundary, newlines flattened.
- `return;` — Superseded by a newer keystroke, or the dialog closed.

## `app_security.c`
- **File overview:** Part 15: account security from the Security settings tab and the sign-in screen: change password, delete account, two-factor authentication (TOTP), the recovery-key backup of the E2EE identity, and SAS pairing of a new device. Every secret here is wiped as soon as it was shown or sent.
- `#define APP_LINK_TIMEOUT_MS (5 * 60 * 1000)` — Matches the hub's HUB_DEVICE_LINK_TTL_MS.
- `void app_sec_change_password(AppState *state, StrSlice old_password, StrSlice new_password, S...` — Password and account
- `if (!str_equals(typed_name, str_from_cstr(state->config.user_name))) {` — Typing the name is the "are you sure": nothing about it is secret.
- `app_auth_store_token(state, evt->data.password_changed.token);` — This device stays signed in with the new token; the hub closed the others.
- `void app_sec_totp_begin(AppState *state, StrSlice password) {` — Two-factor authentication
- `static void app_sec_show_secret(AppState *state, const uint8_t secret[PROTO_TOTP_SECRET_BYTES...` — The authenticator app scans otpauth://totp/<workspace>:<name>?secret=...
- `err = net_command_make_totp_verify(0, typed, &cmd);` — Normalized as a recovery code.
- `void app_sec_backup_create(AppState *state) {` — Recovery-key backup of the E2EE identity
- `void app_sec_link_reset(AppState *state) {` — Device linking (documentation/protocol_v14.md section 6)
- `void app_sec_link_confirm(AppState *state) {` — Existing device, after comparing the six digits on both screens.
- `state->sec.link_deadline_ms = (int64_t)SDL_GetTicks() + 5000;` — Shows "Done" briefly.
- `return;` — Busy with another pairing: the hub times this one out.
- `app_sec_link_fail(state, "Linking stopped: the new device's key did not match. Nothing was se...` — A key that does not match its commitment: someone in the middle.
- `return;` — Another pairing, or one we already gave up.
- `void app_sec_on_self_identity(AppState *state, const E2eePublicBundle *bundle) {` — Our account's published key. Equal to ours: nothing to do. Different: another device published first, so this one must link (or restore).
- `void app_sec_on_net_event(AppState *state, NetEvent *evt) {` — Events, errors, timers

## `app_shortcuts.c`
- **File overview:** Ctrl/Cmd shortcuts: text formatting (no dialog open), zoom, and commands.
- `case SDLK_F: app_modal_open(state, MODAL_SEARCH); return true;` — Part 10: local search.

## `app_snippets.c`
- **File overview:** Part 14B: code and text snippets.
- `void app_prod_open_snippet_modal(AppState *state) {` — Snippets (Create, Upload, Cached Load, Syntax Card, Copy)

## `app_storage.c`
- **File overview:** The local database's key (Part 10).
- **File overview:** Every page of the account's SQLite file is sealed with a key derived from a random 32-byte master secret held in the OS keychain ("app.clack.db", account "user@host:port"). Without a keychain (--no-keychain or an unsupported platform) the master is random per launch and lives only in memory, so the cache is rebuilt from the hub on every start, the same trade-off as session tokens there (Part 5).
- `static ErrCode app_storage_keychain_master(const AppState *state, uint8_t master[PAGE_CIPHER_...` — Loads the master secret, creating it on first use. A keychain error other than "no such item" is returned as is: generating a new key then would make the existing history unreadable.
- `return (err == ERR_OK) ? ERR_CRYPTO : err;` — A malformed item is not silently replaced.
- `LOG_WARN("the local history cannot be decrypted with this %s key; starting a new cache",` — The file was sealed with a key we no longer have (per-launch key, or a keychain item that was deleted). It is only a cache of what the hub holds: start a fresh one rather than lock the account out.

## `app_text_input.c`
- **File overview:** The focused text field: typing, clipboard and selection, plus text selected in the feed.
- `if (state->modal != MODAL_NONE) {` — INPUT_FIELD_COMPOSER = 0, INPUT_FIELD_THREAD = 1, dialog field i = INPUT_FIELD_MODAL + i.
- `InputEdit *input = app_focused_input(state);` — input_edit_insert validates UTF-8 and preserves newlines in multi-line composers.
- `static bool app_copy_feed_selection(AppState *state) {` — Text selected in the feed (read only, so cut just copies it). A press in the input field clears it, so at most one of the two selections is live.
- `RichStyle style = rich_view_style(state, true);` — How message bodies are drawn.
- `return;` — A masked password is never put on the clipboard.
- `return;` — Nothing selected: nothing to copy.
- `memcpy(text, &input->text[start], end - start);` — end <= len <= INPUT_EDIT_MAX_BYTES.
- `return;` — Never cut what was not copied.
- `void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset, uint32_t clicks) {` — Feed text selection
- `input_edit_select_range(input, input->cursor, input->cursor);` — One selection at a time.
- `selection_clear(&state->selection);` — A plain click selects nothing.
- `void app_input_press(AppState *state, size_t offset, uint32_t clicks, bool is_shift) {` — Input field selection (mouse)
- `selection_clear(&state->selection);` — One selection at a time.

## `app_translate.c`
- **File overview:** Part 14B: opt-in message translation.
- `static AppTranslationEntry *app_prod_b_find_translation(AppProdB *b, uint64_t message_id, boo...` — Opt-in Message Translation
- `res.text = NULL;` — Ownership moved into cache entry.

## `app_workspace.c`
- **File overview:** Part 13 on the wiring layer: what the hub says about its workspace, and invite links created from inside the app.
- **File overview:** An invite code arrives exactly once (INVITE_LINK with has_code). It goes to the clipboard as a clack://invite link and is wiped; it is never logged, stored or shown in a notice.
- `uint8_t field_count = evt->data.workspace_info.profile_field_count;` — Part 15: the admin's custom profile field labels (validated by transport).
- `info.compliance_flags = evt->data.workspace_info.compliance_flags;` — Part 21: compliance mode (signed by the pinned hub identity) and SSO.
- `return;` — A list row: the settings dialog does not list them (yet).

## `atlas_cache.c`
- `uint32_t next;` — Next cell in the same hash bucket.
- `uint32_t *buckets;` — Head cell per bucket.
- `uint32_t bucket_count;` — Power of two.
- `uint32_t next_free;` — Cells below this have been handed out at least once.
- `static uint32_t atlas_hash(StrSlice key) {` — FNV-1a: fast and plenty for short keys we compare in full anyway.
- `static uint32_t atlas_pick_victim(const AtlasCache *cache) {` — Least recently used cell not drawn this frame, or ATLAS_NO_CELL.

## `atlas_cache.h`
- `#define ATLAS_KEY_MAX_BYTES 64u` — Bookkeeping for the color-emoji glyph atlas (Part 4): which emoji cluster lives in which fixed-size cell of the atlas textures.
- `#define ATLAS_KEY_MAX_BYTES 64u` — Pure logic (no SDL), unit-tested in tests/unit/test_atlas_cache.c. The renderer owns the textures and maps a cell index to a page and position.
- `#define ATLAS_KEY_MAX_BYTES 64u` — Keys are the cluster's exact bytes (compared in full, so hash collisions are harmless). A miss takes a free cell, else the least recently used cell not drawn in the current frame; when every cell is in use this frame the insert fails and the caller draws a fallback instead of thrashing.
- `#define ATLAS_KEY_MAX_BYTES 64u` — One cluster is at most UNICODE_MAX_CLUSTER_CODEPOINTS (16) code points of up to 4 bytes after sanitizing.
- `void atlas_cache_begin_frame(AtlasCache *cache);` — Starts a frame: cells used from now on are protected from eviction.
- `bool atlas_cache_lookup(AtlasCache *cache, StrSlice key, uint32_t *out_cell);` — Cell holding `key`, marked as used this frame; false on a miss.
- `ErrCode atlas_cache_insert(AtlasCache *cache, StrSlice key, uint32_t *out_cell, bool *out_evi...` — Claims a cell for a key that is not cached (the caller then rasterizes into it). *out_evicted tells whether the cell held another glyph. ERR_LIMIT_REACHED when every cell is in use this frame; ERR_INVALID_ARG for an empty or over-long key.
- `void atlas_cache_clear(AtlasCache *cache);` — Forgets every glyph (e.g. after a pixel-density change).

## `avatar_table.c`
- `static AvatarEntry *avatar_table_victim(AvatarTable *table) {` — A free slot, else the least recently drawn one not drawn this frame. Loads in flight are recycled too: their result simply finds no entry.

## `avatar_table.h`
- `#define AVATAR_TABLE_CAPACITY 512u` — Avatar textures the UI has loaded (Part 5), keyed by the content digest of the rendition. Keying by digest is the whole cache-invalidation story: a user who changes their avatar announces a new digest, which is a new entry here (and a new file in the disk cache), while every user whose digest is unchanged keeps hitting the entry they already have. Nothing is ever downloaded twice for the same picture, and an old picture can never be shown for a new digest.
- `#define AVATAR_TABLE_CAPACITY 512u` — Pure logic: textures are opaque and released through a callback, so this is unit tested without a GPU. Capacity is fixed; when it is full, the entry drawn least recently (and not this frame) is recycled.
- `AVATAR_STATE_NONE,` — Known, nothing requested (or recycled).
- `AVATAR_STATE_LOADING,` — A worker is reading/decoding it.
- `AVATAR_STATE_FETCHING,` — Downloading from the hub.
- `AVATAR_STATE_READY,` — Texture set.
- `uint32_t px;` — Side to decode at (set by the app when it requests it).
- `AvatarEntry *items;` — AVATAR_TABLE_CAPACITY slots (heap).
- `AvatarEntry *avatar_table_get(AvatarTable *table, const AvatarRef *ref);` — Finds the entry for `ref`, or creates it (state NONE), recycling the least recently drawn entry when full. NULL for an invalid ref, or when every entry was drawn this frame.
- `void avatar_table_set_texture(AvatarTable *table, AvatarEntry *entry, void *texture);` — Takes ownership of `texture` (replacing any previous one) and marks READY.
- `void avatar_table_clear(AvatarTable *table);` — Releases every texture and forgets every entry (e.g. renderer reset).

## `bookmarks.c`
- `typedef struct {` — Personal Sync Binary Codec (v1)

## `bookmarks.h`
- `#define BOOKMARKS_MAX_COUNT            64u` — Pure, SDL-free Saved Items ("Later") table and personal sync binary codec (Part 14B). Packs both BookmarkTable and ReminderTable into a bounded payload that is sealed client-side before travelling via PACKET_BOOKMARK_SYNC.
- `ErrCode personal_sync_encode(const BookmarkTable *bm, const ReminderTable *rem,` — Encodes both tables into a compact big-endian binary blob for client-side AEAD sealing (PACKET_BOOKMARK_SYNC).

## `bookmarks_bar.c`
- **File overview:** Part 16: the channel Bookmarks Bar LWW map (see bookmarks_bar.h).
- `return false;` — Folders are one level deep (no cycles).
- `bool is_target_ok = rec->is_deleted || bar_target_is_valid(rec->kind, rec->url, rec->target_id);` — A deleted item keeps no link; a live one needs a valid target.

## `bookmarks_bar.h`
- **File overview:** Part 16 / Part 20 (v18): a channel's Bookmarks Bar: shared links, folders, and file/canvas targets under the channel header, kept as a last-writer-wins map of items (the channel's document 1, kind BOOKMARKS). Not to be confused with Part 14B's personal Saved Items.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: ITEM (1): CrdtId id, CrdtId ts, u8 is_deleted, text title, text url ITEM_V2 (2): CrdtId id, CrdtId ts, u8 is_deleted, u8 kind, CrdtId folder_id, u64 target_id, text title, text url
- `#include <stdbool.h>` — A link url must be http(s):// (opened in the browser) or clack:// (a permalink), with no spaces or control characters. Folders have an empty url; file targets carry clack://file/<sha256> or a non-empty SHA-256 hex digest; canvas targets carry a non-zero target_id (document id).
- `CrdtId folder_id;` — Zero = top-level bar; non-zero = inside that folder.
- `uint64_t target_id;` — Canvas doc_id or message_id for FILE/CANVAS targets.
- `BarItem items[BAR_MAX_ITEMS];` — First-write order.
- `ErrCode bar_apply(BookmarksBar *bar, ByteSlice op);` — ERR_MALFORMED_PACKET leaves the bar unchanged.
- `ErrCode bar_make_item(BookmarksBar *bar, uint64_t replica, CrdtId id, StrSlice title, StrSlic...` — Adds (zero id), edits or deletes a URL link item (v1 compatible).
- `ErrCode bar_make_item_ex(BookmarksBar *bar, uint64_t replica, CrdtId id, BarItemKind kind, Cr...` — Part 20: adds, edits or deletes a link, folder, file or canvas bookmark.
- `size_t bar_visible(const BookmarksBar *bar, uint32_t *out_indexes, size_t cap);` — Live items in order (top-level + folder children); returns count written.
- `size_t bar_visible_in_folder(const BookmarksBar *bar, CrdtId folder_id, uint32_t *out_indexes...` — Live items whose folder_id matches folder_id (zero for top-level bar).

## `canvas_crdt.c`
- **File overview:** Part 16: the Canvas RGA (see canvas_crdt.h).
- `static int64_t canvas_find(const CanvasDoc *doc, CrdtId id) {` — Index of the element with this id, or -1. Linear: ops are small and the common case (a typed run) finds its origin without a lookup.
- `static uint32_t canvas_insert_after(CanvasDoc *doc, int64_t origin_index, const CanvasElem *e...` — RGA integration: right after the origin, skipping every element with a greater id (those were inserted concurrently, or later, at the same spot and win the left position). Returns the new element's index.
- `typedef struct {` — Applying ops
- `size_t cp_len = utf8_decode(ins->text.ptr, ins->text.len, pos, &cp);` — 1..4 (validated text).
- `origin = existing;` — Already applied (a replay): keep walking the run.
- `return;` — Unknown (its insert never reached us) or already gone.
- `bool is_sane = out->first.counter != 0 && out->first.replica != 0 && out->text.len > 0 &&` — Ids are never zero, and a run must not wrap its counter.
- `static bool canvas_op_is_well_formed(ByteSlice op) {` — Parses the whole op first so a malformed one changes nothing.
- `static uint32_t canvas_visible_index(const CanvasDoc *doc, uint32_t k) {` — Local edits
- `static uint32_t canvas_visible_index(const CanvasDoc *doc, uint32_t k) {` — Index of the k-th visible element, or doc->count when k is past the end.
- `uint32_t prefix;` — Code points kept at the start.
- `uint32_t old_mid;` — Visible code points to delete after the prefix.
- `size_t new_mid_start;` — Byte range of target to insert.
- `static void canvas_diff(const CanvasDoc *doc, StrSlice target, CanvasDiff *out) {` — Common prefix and suffix in code points between the visible text and target.
- `static void canvas_encode_insert(const CanvasDoc *doc, uint64_t replica, const CanvasDiff *di...` — Inserts at most CANVAS_MAX_INSERT_BYTES (on a code point boundary).
- `bool does_insert = has_insert && diff.old_mid <= CANVAS_MAX_DELETE_IDS;` — Deletes go first; inserts only once every delete of the edit fits in this op (so the insert's origin is final).
- `static bool canvas_starts_with(StrSlice s, const char *prefix) {` — Part 20: Canvas structured blocks (checklists, fenced code, embeds)
- `if (canvas_starts_with(line, "'''")) {` — 1. Fenced code block: ```lang ... ```
- `if (line.len >= 5u && line.ptr[0] == '-' && line.ptr[1] == ' ' && line.ptr[2] == '[' &&` — 2. Checklist item: "- [ ] text" or "- [x] text" or "- [X] text"
- `if (line.ptr[0] == '#') {` — 3. Heading: #, ##, ###
- `if (canvas_starts_with(line, "clack:` — 4. Embedded message or file reference
- `blk.kind = CANVAS_BLOCK_PARAGRAPH;` — 5. Paragraph

## `canvas_crdt.h`
- **File overview:** Part 16: a Canvas is a markdown document edited by several people at once. Its text is a replicated growable array (RGA) of code points: every code point has a unique Lamport id and remembers the element it was typed after (its origin). Deleted code points stay as invisible tombstones so later inserts can still find their origin. Applying the same ops in any order that respects causality (the hub's per-channel log does) gives every member the same text.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: INSERT (1): CrdtId first, CrdtId origin, u16 len, UTF-8 bytes. Code point k gets id (first.counter + k, first.replica) and origin (k == 0 ? origin : the previous code point). DELETE (2): u16 count, count x CrdtId.
- `#include <stdbool.h>` — Pure and SDL-free (apart from crdt_new_replica).
- `#define CANVAS_MAX_ELEMS          65536u` — Code points, tombstones included.
- `#define CANVAS_MAX_INSERT_BYTES   8000u` — Per op (a long paste takes several ops).
- `#define CANVAS_MAX_DELETE_IDS     400u` — Per op.
- `#define CANVAS_EDITOR_MAX_BYTES   65536u` — Part 20: lifted from INPUT_EDIT_MAX_BYTES (8 KiB).
- `CANVAS_BLOCK_CHECKLIST  = 2,` — "- [ ] item" or "- [x] item"
- `CANVAS_BLOCK_CODE       = 3,` — Fenced ```lang ... ```
- `CANVAS_BLOCK_EMBED_MSG  = 4,` — clack://msg/<channel>/<msg>
- `CANVAS_BLOCK_EMBED_FILE = 5,` — clack://file/<sha256>
- `size_t start;` — Byte offset in the canvas text.
- `size_t len;` — Byte length in the canvas text.
- `StrSlice content;` — Inner text (code body, checklist label, heading text, or embed URL).
- `StrSlice meta;` — Language tag for CODE, or empty.
- `uint8_t heading_level;` — 1..3 for HEADING.
- `bool is_checked;` — CHECKLIST only.
- `uint8_t bytes[4];` — One UTF-8 code point.
- `CanvasElem *elems;` — Document order.
- `uint64_t clock;` — Highest counter seen (Lamport).
- `ErrCode canvas_apply(CanvasDoc *doc, ByteSlice op);` — Applies one op (ours or anyone's). Already-applied inserts and deletes are ignored (idempotent). ERR_MALFORMED_PACKET for a malformed op (nothing applied); ERR_NOT_FOUND when an insert's origin is unknown (a causality gap: nothing applied); ERR_LIMIT_REACHED when the canvas is full.
- `ErrCode canvas_text(const CanvasDoc *doc, char *out, size_t cap, size_t *out_len);` — The visible text (NUL-terminated). ERR_BUFFER_TOO_SMALL if it does not fit.
- `ErrCode canvas_make_edit(CanvasDoc *doc, uint64_t replica, StrSlice target, uint8_t *out, siz...` — Makes the document read `target` (valid UTF-8): diffs it against the current text (common prefix and suffix), applies the change locally and encodes it as one op into out. A large change may need several ops: call again until *out_has_op is false.
- `size_t canvas_parse_blocks(StrSlice text, CanvasBlock *out, size_t cap);` — Part 20: parses canvas markdown into structured blocks (headings, checklists, fenced code blocks, embedded messages/files, and paragraphs). Returns number of blocks written (up to `cap`).
- `ErrCode canvas_toggle_checklist(CanvasDoc *doc, uint64_t replica, size_t block_start, uint8_t...` — Part 20: toggles the checklist item starting at `block_start` ("- [ ]" <-> "- [x]"), applies the CRDT op to `doc`, and writes the encoded op to `out`.

## `clay_impl.c`
- `#define CLAY_MAX_CLIP_ELEMENTS 1024` — The single translation unit that compiles Clay's implementation. Built with warnings disabled (third-party code); see CMakeLists.txt.
- `#define CLAY_MAX_CLIP_ELEMENTS 1024` — Elements with .clip allowed per frame (a patch to third_party/clay.h; upstream allows 10). Worst case today: 256 sidebar rows + 200 member rows + visible attachment titles in the feed + a few scroll areas. Clay_MinMemorySize() accounts for it, so the arena in main.c grows to match.
- `size_t clay_util_list_elements(ClayElementInfo *out, size_t cap) {` — Part 22: every element with an id laid out in the current frame, in document order (the order of Clay's layout element array), for keyboard focus and the accessibility tree. Elements without an id are not listed.
- `if (item->generation != context->generation + 1 || item->layoutElement == NULL) {` — Elements declared in this frame carry generation + 1.

## `clay_util.h`
- `static inline Clay_String clay_str(StrSlice s) {` — Clay strings are int32-length views; our slices are size_t. Text that reaches the UI is capped far below INT32_MAX, but clamp defensively anyway.
- `typedef struct {` — Part 22 (clay_impl.c): id'd elements of the current layout, unsorted; `order` is the document order.

## `crdt.c`
- **File overview:** Part 16: Lamport ids and the bounded big-endian codec shared by the document CRDTs.
- `uint64_t id = 0;` — Not a secret: it only has to differ between concurrent writers.
- `CrdtWriter crdt_writer(uint8_t *buf, size_t cap) {` — Writer
- `CrdtReader crdt_reader(ByteSlice data) {` — Reader

## `crdt.h`
- **File overview:** Part 16: shared pieces of the document CRDTs (canvas_crdt, list_table, bookmarks_bar) and of the sidebar layout codec. Pure, SDL-free.
- `#include <stdbool.h>` — Every op plaintext is decrypted network input: it is parsed with a bounded reader that fails closed (any overrun sets is_ok = false and every later read returns zero), and validated before it touches a document.
- `typedef struct {` — A Lamport timestamp: (counter, replica). Replica ids are random per editing session, so two writers never mint the same id. (0, 0) means "none" (e.g. the head of a canvas).
- `int crdt_id_compare(CrdtId a, CrdtId b);` — Total order: counter first, then replica.
- `uint64_t crdt_new_replica(void);` — A random non-zero replica id for this editing session.
- `bool is_ok;` — False once anything did not fit.
- `bool is_ok;` — False once a read overran or a check failed.
- `void crdt_put_text(CrdtWriter *w, StrSlice text);` — u16 length + bytes.
- `StrSlice crdt_get_text(CrdtReader *r, size_t max_len, bool allow_newline_tab);` — Reads u16 length + bytes; the text must be valid UTF-8 of at most max_len bytes without control characters (newlines and tabs allowed when allow_newline_tab), else is_ok turns false. Borrows the reader's bytes.
- `bool crdt_reader_done(const CrdtReader *r);` — True when everything was read and every check passed.

## `directory.c`
- `*dir = fresh;` — Tables are allocated by the first insert.
- `static size_t dir_user_lower_bound(const Directory *dir, uint64_t id) {` — Users (sorted by id)
- `static size_t dir_user_lower_bound(const Directory *dir, uint64_t id) {` — Index of the first user with id >= `id`.
- `memcpy(out, text.ptr, text.len);` — An empty slice may carry a NULL ptr.
- `return text.len == 0 || memcmp(held, text.ptr, text.len) == 0;` — ptr may be NULL when empty.
- `bool is_extras_fill = profile->revision == user->profile_rev && profile->extras != NULL && !u...` — The local DB keeps no extras, so the hub's copy of the same revision still fills them in once after a restart.
- `return ERR_OK;` — Stale or repeated: nothing to do.
- `int32_t dir_channel_index(const Directory *dir, uint64_t id) {` — Channels (sorted by name; at most DIR_MAX_CHANNELS so scans are cheap)
- `return ERR_INVALID_ARG;` — A DM never turns into a #channel.
- `kept = dir->channels[existing];` — Renamed: re-insert in sorted position.
- `static ErrCode dir_insert_unnamed(Directory *dir, uint64_t id, DirChannel **out_channel) {` — Empty names sort first: DMs and group DMs sit at the front, in arrival order.
- `return ERR_INVALID_ARG;` — A #channel or group DM never turns into a DM.
- `static bool dir_member_less(const DirMembership *m, uint64_t channel_id, uint64_t user_id) {` — Memberships (sorted by channel, then user)

## `directory.h`
- `#define DIR_MAX_USERS       4096u` — The client's in-memory view of users, channels and memberships. Pure logic (no SDL) so it can be unit tested. Owned by AppState on the main thread.
- `#define DIR_MAX_USERS       4096u` — Part 22: tables start empty and grow on demand (core/grow.h) up to the DIR_MAX_* caps, instead of reserving all ~9 MB at start. Pointers returned by the dir_* functions stay valid only until the next insert into the same table (inserts keep tables sorted, may shift rows and may reallocate).
- `bool is_online;` — presence != PROTO_PRESENCE_OFFLINE.
- `bool is_deactivated;` — Part 15: the account was deleted; the name stays reserved.
- `uint64_t profile_rev;` — Part 5. Revision 0: no profile known; the UI shows the @name alone.
- `bool has_extras;` — Part 15: emoji status, pronouns, title, time zone, custom fields.
- `bool has_e2ee_key;` — Part 9: peer E2EE public key bundle and TOFU pin state.
- `bool is_guest;` — Part 16 (v15).
- `bool is_remote;` — A federated user ("name@peer").
- `uint64_t global_id;` — The id E2EE binds in shared channels.
- `ProtoRole role;` — Part 21 (v19): workspace role, from USER (MEMBER until known).
- `typedef struct {` — A profile to apply (texts validated by the caller, NUL-terminated).
- `const ProfileExtrasText *extras;` — Part 15; NULL = none known (e.g. from the local DB).
- `typedef enum {` — What dir_set_profile changed, so the app only refetches what it must.
- `typedef enum {` — Backfill state of one channel on the current connection.
- `CHANNEL_SYNC_IDLE,` — Not synced on this connection (yet).
- `CHANNEL_SYNC_IN_FLIGHT,` — A SYNC request is outstanding: never send a second.
- `CHANNEL_SYNC_DONE,` — Live messages flow; ids keep increasing.
- `char name[PROTO_MAX_NAME_BYTES + 1];` — Empty for direct messages.
- `uint64_t dm_peer_id;` — Direct messages: the other person (our own id for notes to self); 0 for a #channel. Shown by the peer's current name.
- `uint64_t last_message_id;` — Dedupe watermark: ids <= this are already stored.
- `uint64_t last_reaction_seq;` — Same for reaction changes (Part 4).
- `uint8_t notify_level;` — Part 15 (local only): NotifyLevel, mute, and unread mentions (red badge).
- `bool is_group_dm;` — Part 16 (v15), from the hub's CHANNEL (not stored locally).
- `bool is_group_dm;` — 3..9 fixed members, no name (shown by member names).
- `bool is_private;` — A #channel that is invite only (the lock icon).
- `bool is_archived;` — Read-only.
- `bool is_shared;` — Bridged with a federated hub.
- `uint64_t creator_id;` — 0 = the server (#general).
- `uint64_t docs_rev;` — Highest document op seq the hub has.
- `uint32_t member_epoch;` — Bumped whenever someone leaves.
- `uint64_t crypto_id;` — Shared channels: the id E2EE binds (else 0).
- `ProtoPostingPolicy posting_policy;` — Part 21 (v19): who may post, and the channel's managers.
- `DirUser *users;` — Sorted by id.
- `DirChannel *channels;` — Sorted by name (sidebar order).
- `DirMembership *members;` — Sorted by (channel_id, user_id).
- `DirUser *dir_find_user_by_name(const Directory *dir, StrSlice name);` — Part 15: by exact @name (names are unique on a hub). Linear: for typed input and mentions, never per frame per row.
- `ErrCode dir_set_profile(Directory *dir, const DirProfile *profile, uint32_t *out_change);` — Applies a profile only if its revision is newer than the one held, so a late bootstrap copy never undoes a live change. *out_change (may be NULL) is a DirProfileChange mask. ERR_NOT_FOUND for an unknown user.
- `const char *dir_user_label(const DirUser *user);` — The name to show: the display name when set, else the user name.
- `ErrCode dir_set_e2ee_key(Directory *dir, uint64_t user_id, const E2eePublicBundle *bundle,` — Part 9: applies a verified signed E2EE public bundle with TOFU pinning. First valid key is pinned automatically. A different Ed25519 key later sets user->e2ee_key_changed = true and *out_key_changed = true (never silently overwrites the pin).
- `ErrCode dir_restore_e2ee_key(Directory *dir, uint64_t user_id, bool has_key,` — Restores persisted E2EE key + TOFU pin state from local storage on startup.
- `ErrCode dir_trust_e2ee_key(Directory *dir, uint64_t user_id);` — Explicitly trusts the peer's current announced Ed25519 key (clears warning).
- `ErrCode dir_upsert_channel(Directory *dir, uint64_t id, StrSlice name, DirChannel **out_chann...` — Inserts or renames; existing counters and sync state are kept.
- `ErrCode dir_upsert_dm(Directory *dir, uint64_t id, uint64_t peer_id, DirChannel **out_channel);` — Inserts a direct-message channel (or updates its peer); counters and sync state of an existing one are kept. DMs sort before named channels.
- `ErrCode dir_upsert_group_dm(Directory *dir, uint64_t id, DirChannel **out_channel);` — Part 16: inserts a group DM (no name; it sorts with the DMs). Counters and sync state of an existing one are kept; a #channel or DM never becomes one.
- `DirChannel *dir_find_dm(const Directory *dir, uint64_t peer_id);` — The direct messages with `peer_id`, or NULL.
- `int32_t dir_channel_index(const Directory *dir, uint64_t id);` — Index in sidebar order, or -1.
- `ErrCode dir_add_member(Directory *dir, uint64_t channel_id, uint64_t user_id);` — Duplicates are ignored.
- `size_t dir_channel_members(const Directory *dir, uint64_t channel_id, size_t *out_first);` — Members of a channel are members[*out_first .. *out_first + return).
- `void dir_remove_member(Directory *dir, uint64_t channel_id, uint64_t user_id);` — Part 10: someone left or was removed. Removing a non-member is not an error.
- `void dir_remove_channel(Directory *dir, uint64_t channel_id);` — Part 10: we left or were removed: the channel and its memberships go.

## `emoji_search.c`
- `static int es_rank(StrSlice name, StrSlice query) {` — 0 = no match, 1 = contains the query, 2 = starts with it.
- `static size_t es_collect(StrSlice query, int want, const StrSlice *custom_names, size_t custo...` — Appends matches of exactly rank `want` from both tables.

## `emoji_search.h`
- `typedef struct {` — `:shortcode:` autocomplete and picker search (Part 4). Pure logic.
- `bool is_custom;` — Index into the custom emote names, else the emoji table.
- `#define EMOJI_SEARCH_MIN_QUERY 2u` — Minimum query length before the composer shows suggestions.
- `size_t emoji_search(StrSlice query, const StrSlice *custom_names, size_t custom_count, EmojiM...` — Fills `out` with up to `cap` matches for `query` (case-insensitive): names that start with the query first, then names that contain it, each in table order with custom emotes after standard emoji. An empty query matches nothing. Returns the number of matches.
- `bool emoji_search_active_query(StrSlice text, size_t cursor, size_t *out_start, StrSlice *out...` — The `:partial` being typed just before the cursor, for autocomplete. On success *out_start is the offset of the ':' and *out_query the name typed so far (without the colon). The colon must start the text or follow whitespace, so "10:30" and URLs do not trigger suggestions.

## `emote_table.c`
- `static size_t emote_slot_for(const EmoteTable *table, StrSlice name) {` — Slot holding `name`, or the empty slot where it would go.
- `while (table->slots[slot] != 0) {` — The table is never more than 1/4 full, so an empty slot always exists.
- `return ERR_OK;` — Bootstrap and live broadcasts may overlap.
- `static void emote_rebuild_slots(EmoteTable *table) {` — Part 21: every slot again, after a removal or rename moved names.
- `return;` — Everything left is on screen: allow going over briefly.

## `emote_table.h`
- `#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)` — The hub's custom emotes as the UI knows them (Part 4): name, content digest, load state and the decoded frames as one GPU texture strip (frames side by side, EMOTE_DISPLAY_PX square each).
- `#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)` — Pure logic: textures are opaque and released through a callback, so this is unit tested without a GPU (tests/unit/test_emote_table.c). Texture memory is bounded like MediaTable: past the budget, emotes not drawn this frame are released least recently used first and reloaded from the disk cache when they scroll back into view.
- `#define EMOTE_TABLE_SLOTS 2048u` — Hash slots for name lookup (power of two, > 2x EMOTE_MAX_COUNT).
- `EMOTE_STATE_NONE,` — Known, nothing requested (or texture evicted).
- `EMOTE_STATE_LOADING,` — A worker is reading/decoding it.
- `EMOTE_STATE_FETCHING,` — Downloading from the hub.
- `EMOTE_STATE_READY,` — Texture set.
- `void *texture;` — Strip of frame_count frames.
- `uint32_t frame_px;` — Side of one frame in the strip.
- `uint32_t total_ms;` — Sum of delays (0 for still images).
- `Emote *items;` — EMOTE_MAX_COUNT slots, in registration order (heap).
- `uint16_t *slots;` — Name hash -> index + 1 (0 = empty).
- `ErrCode emote_table_add(EmoteTable *table, uint64_t id, StrSlice name, const uint8_t sha256[A...` — Registers an emote announced by the hub. A repeat of a known id is a no-op; a name already used by another id, an invalid name or a full table is refused.
- `bool emote_table_remove(EmoteTable *table, uint64_t id);` — Part 21: an admin removed or renamed an emote (by id). Remove releases its texture; rename refuses a name another emote holds.
- `int32_t emote_table_find(const EmoteTable *table, StrSlice name);` — Index of an emote by name, or -1.
- `void emote_table_set_texture(EmoteTable *table, Emote *emote, void *texture, uint32_t frame_px,` — Takes ownership of `texture` (a strip of frame_count frames) and the delays, then evicts other textures down to the budget.
- `void emote_table_drop_textures(EmoteTable *table);` — Releases every texture (keeps the emote list).
- `uint32_t emote_frame_at(const Emote *emote, uint64_t now_ms, uint32_t *out_wait_ms);` — Frame to show at `now_ms`, and the time until it changes (UINT32_MAX for still emotes). Animations share one clock, so copies stay in step.

## `glyph_atlas.c`
- `#define GLYPH_PAD_PX         1` — Transparent border: no bleeding with linear filtering.
- `#define GLYPH_TEXT_REGION_H  512` — Page 0 layout (1024 x 1024 RGBA32 = 4 MiB GPU texture): Top 512 px reserved for shelf-packed ASCII text glyphs across UI fonts. Bottom 512 px (8 rows x 16 cols = 128 cells) for color emoji. Page 1 (256 overflow cells) is allocated lazily only if needed.
- `#define GLYPH_RASTER_PT      64.0f` — Point size the emoji font is opened at. Apple's font has a 64 px strike; other color fonts are scaled by FreeType to about this height.
- `#define GLYPH_BATCH_QUADS    2048` — Quads queued before the batch is drawn anyway (bounds vertex scratch memory).
- `SDL_FRect src;` — Tight pixel rect inside Page 0.
- `float offset_x;` — Offset from pen x to top-left of tight glyph rect.
- `float offset_y;` — Offset from line top y to top-left of tight glyph rect.
- `float advance;` — Pen advance in physical pixels.
- `typedef struct {` — One queued textured quad. Sorted by texture on flush so text glyphs and color emoji on Page 0 collapse into a single SDL_RenderGeometry call.
- `uint32_t seq;` — Queue order: preserved within each texture.
- `const char *emoji_font_path;` — Static candidate; opened lazily on first emoji.
- `TTF_Font *font;` — NULL until first emoji rasterization (avoids mapping 180 MB on boot).
- `bool *is_blank;` — Per emoji cell: the font has no glyph (draw placeholder).
- `int shelf_x;` — Shelf packer state for Page 0's top text region [0..GLYPH_TEXT_REGION_H).
- `uint8_t *text_alpha;` — Part 22: newly baked text glyphs are written into this alpha-only copy of the text region (GLYPH_PAGE_PX x GLYPH_TEXT_REGION_H, calloc'd on first use, so only rows in use are ever dirty) and uploaded as one rectangle per flush. One SDL_UpdateTexture per glyph made the Metal renderer allocate a staging buffer per glyph once Page 0 was in use in the frame: ~20 MB of heap after the first frame.
- `SDL_Rect pending;` — Bounding box of glyphs baked since the last upload.
- `GlyphQuad *quads;` — GLYPH_BATCH_QUADS, heap.
- `SDL_Vertex *draw_verts;` — Scratch for one texture's run of quads.
- `int *draw_indices;` — Fixed 0,1,2,0,2,3 pattern for every quad.
- `static SDL_Texture *glyph_ensure_page(GlyphAtlas *atlas, uint32_t page) {` — Atlas pages & alpha bounds
- `static SDL_Rect glyph_alpha_bounds(SDL_Surface *s, Uint8 threshold) {` — Bounding box of the non-transparent pixels.
- `static bool glyph_shelf_alloc(GlyphAtlas *atlas, int w, int h, int *out_x, int *out_y) {` — Pre-rasterized ASCII text glyphs (Page 0 shelf)
- `static bool glyph_stage_alpha(GlyphAtlas *atlas, const SDL_Surface *rgba, SDL_Rect bounds, in...` — Copies the alpha of rgba's `bounds` to (ax, ay) of the text-region mirror and marks the padded rect for the next upload. The shelf packer keeps ax/ay inside the region, padding included.
- `static void glyph_upload_pending(GlyphAtlas *atlas) {` — Uploads every glyph baked since the last call as one rectangle, expanding the alpha mirror to white RGBA (the draw tints it). Runs before the quads that use those glyphs are submitted.
- `size_t pixels = (size_t)r.w * (size_t)r.h;` — Bounded by the 1024 x 512 region.
- `return;` — Glyphs stay blank in the texture; text is still laid out.
- `static SDL_Surface *glyph_render_cell(GlyphAtlas *atlas, StrSlice cluster) {` — Emoji rasterizing
- `static SDL_Surface *glyph_render_cell(GlyphAtlas *atlas, StrSlice cluster) {` — Renders the cluster and scales it into a cleared cell-sized surface.
- `static bool glyph_rasterize(GlyphAtlas *atlas, StrSlice cluster, uint32_t *out_cell, bool *ou...` — Draws `cluster` into a free cell. Returns false when out of budget/space.
- `void glyph_atlas_queue_texture_tinted(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src,` — Batching (SDL_RenderGeometry)
- `return false;` — The font has no picture for it.

## `glyph_atlas.h`
- `#define GLYPH_MAX_FONTS 8u` — Unified GPU glyph, emoji, and emote atlas with SDL_RenderGeometry batching (Parts 4 & 7).
- `#define GLYPH_MAX_FONTS 8u` — Layout on Page 0 (2048 x 2048 RGBA32): Top region (y = 0..767): shelf-packed pre-rasterized white ASCII text glyphs for all UI fonts, tinted per-vertex with SDL_FColor at draw time. Bottom region (y = 768..2047): 640 fixed 64 x 64 cells for color emoji (Page 1 adds 1024 overflow cells lazily if ever needed).
- `#define GLYPH_MAX_FONTS 8u` — Because text glyphs and color emoji share Page 0, visible chat message rows (headers, timestamps, bodies, and inline emoji) accumulate into a single vertex buffer and flush in minimal SDL_RenderGeometry draw calls.
- `ErrCode glyph_atlas_create(SDL_Renderer *renderer, GlyphAtlas **out_atlas);` — Never fails for a missing emoji font: emoji are then drawn as plain text.
- `void glyph_atlas_begin_frame(GlyphAtlas *atlas);` — Starts a frame: resets the emoji raster budget and LRU stamps.
- `void glyph_atlas_clear_fonts(GlyphAtlas *atlas);` — Drops baked font glyphs (call on pixel-density change so fonts re-bake at the new native resolution).
- `bool glyph_atlas_queue_ascii_text(GlyphAtlas *atlas, uint16_t font_id, TTF_Font *font,` — Queues an ASCII text string using the pre-rasterized font shelf on Page 0. Lazily bakes the font's 95 printable ASCII glyphs on first use. Returns false if `text` contains non-ASCII bytes or baking failed (caller should flush and fall back to TTF_DrawRendererText).
- `bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_ne...` — Queues an emoji cluster into `dst` (physical pixels). Returns false when it cannot be drawn this frame (no font, budget spent, atlas full); the caller then draws a placeholder. Sets *out_needs_frame when it was deferred by the budget (another frame should be drawn soon).
- `void glyph_atlas_queue_texture_tinted(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src,` — Queues part of any texture (custom emote frames) with an optional tint color.
- `void glyph_atlas_flush(GlyphAtlas *atlas);` — Draws everything queued via SDL_RenderGeometry (grouped by texture).

## `hit.h`
- `typedef enum {` — What a mouse click landed on, resolved from the last Clay layout by ui_hit_test() and handled by app_handle_click(). Keeps app.c free of Clay element ids and view.c free of state changes.
- `UI_HIT_CHANNEL,` — index = position in the sidebar (Directory order).
- `UI_HIT_MODAL_BACKDROP,` — Outside the dialog: dismisses it.
- `UI_HIT_MODAL_PANEL,` — Inside the dialog but on nothing clickable.
- `UI_HIT_ATTACH,` — The composer's attach button.
- `UI_HIT_MEDIA_PLAY,` — index = feed window row; play / pause.
- `UI_HIT_MEDIA_SCRUB,` — index = row; fraction = position along the bar.
- `UI_HIT_MEDIA_SAVE,` — index = row.
- `UI_HIT_EMOJI_BUTTON,` — Part 4: emoji.
- `UI_HIT_EMOJI_BUTTON,` — The composer's emoji button: toggles the picker.
- `UI_HIT_PICKER_PANEL,` — Inside the picker but on nothing clickable.
- `UI_HIT_PICKER_TAB,` — index = category (EMOJI_CAT_COUNT = custom emotes).
- `UI_HIT_PICKER_ITEM,` — index = UI_PICK_ITEM_* encoding below.
- `UI_HIT_REACTION,` — index = row * UI_HIT_REACTION_STRIDE + reaction slot.
- `UI_HIT_ADD_REACTION,` — index = row: open the picker to react.
- `UI_HIT_AUTOCOMPLETE,` — index = suggestion.
- `UI_HIT_MODAL_FIELD,` — Part 5: accounts and profiles.
- `UI_HIT_MODAL_FIELD,` — index = dialog field: focus it.
- `UI_HIT_PROFILE_OPEN,` — Our own name in the sidebar: profile settings.
- `UI_HIT_AVATAR_PICK,` — "Upload photo..." in the profile dialog.
- `UI_HIT_MODAL_CLOSE,` — Direct messages and dialogs.
- `UI_HIT_MODAL_CLOSE,` — The dialog's X.
- `UI_HIT_AUTH_MODE,` — index = AuthMode: a welcome screen link (sign up, forgot password...).
- `UI_HIT_MEMBER,` — index = Directory user index: open DMs with them.
- `UI_HIT_NEW_DM,` — The sidebar's "+" next to DIRECT MESSAGES.
- `UI_HIT_MEDIA_EXPAND,` — Full-window media viewer.
- `UI_HIT_MEDIA_EXPAND,` — index = feed row: open its picture or video in the viewer.
- `UI_HIT_VIEWER_BACKDROP,` — Around the picture: closes the viewer.
- `UI_HIT_VIEWER_PANEL,` — The viewer's bars, on nothing clickable.
- `UI_HIT_VIEWER_PICTURE,` — The picture itself (videos: play / pause).
- `UI_HIT_VIEWER_SCRUB,` — fraction = position along the bar.
- `UI_HIT_CALL_VOICE,` — Part 6: voice and video calls.
- `UI_HIT_CALL_PICK_MIC,` — index = device index in CallDeviceList.mics
- `UI_HIT_CALL_PICK_SPEAKER,` — index = device index in CallDeviceList.speakers
- `UI_HIT_CALL_PICK_CAMERA,` — index = device index in CallDeviceList.cameras
- `UI_HIT_HUDDLE_TOGGLE,` — Part 19: Group Huddles & Call Polish.
- `UI_HIT_E2EE_TRUST_KEY,` — Part 9: E2EE key change warning acceptance.
- `UI_HIT_SEARCH_OPEN,` — Part 10: local search and group membership.
- `UI_HIT_SEARCH_RESULT,` — index = hit in AppSearch.hits.
- `UI_HIT_MEMBER_REMOVE,` — index = position in the active channel's member list.
- `UI_HIT_SETTINGS_OPEN,` — Part 11: VS Code theme engine & Preferences modal.
- `UI_HIT_SETTINGS_TAB,` — index = SettingsTab.
- `UI_HIT_THEME_SELECT_PRESET,` — index = built-in VS Code preset index.
- `UI_HIT_THEME_SELECT_CUSTOM,` — index = AppState.custom_themes index.
- `UI_HIT_THEME_IMPORT,` — Pick a VS Code *-color-theme.json file.
- `UI_HIT_DENSITY_SET,` — index = UiDensity (0 comfortable, 1 compact).
- `UI_HIT_LINK_UNFURL_TOGGLE,` — Part 12: Threads, Edit/Delete, Formatting toolbar, Opt-in Link Unfurling.
- `UI_HIT_FORMAT_APPLY,` — index = InputFormatKind.
- `UI_HIT_MSG_REPLY,` — index = feed row.
- `UI_HIT_MSG_EDIT,` — index = feed row.
- `UI_HIT_MSG_DELETE,` — index = feed row.
- `UI_HIT_THREAD_REACTION,` — index = row * UI_HIT_REACTION_STRIDE + reaction slot.
- `UI_HIT_THREAD_ADD_REACTION,` — index = thread reply row.
- `UI_HIT_THREADS_ITEM,` — index = AppThreadsView.items index.
- `UI_HIT_INPUT_SEND,` — Part 12 fixes: composer send/staged tray + thread attachments & toolbar.
- `UI_HIT_STAGE_REMOVE,` — index = staged attachment slot.
- `UI_HIT_THREAD_FORMAT_APPLY,` — index = InputFormatKind.
- `UI_HIT_THREAD_STAGE_REMOVE,` — index = thread staged attachment slot.
- `UI_HIT_THREAD_MEDIA_PLAY,` — index = thread reply row or APP_THREAD_ROOT_MEDIA_INDEX.
- `UI_HIT_WORKSPACE_TILE,` — Part 13: the Activity Bar.
- `UI_HIT_WORKSPACE_TILE,` — index = workspace position.
- `UI_HIT_WORKSPACE_INVITE_CREATE,` — Settings: copy a new invite link.
- `UI_HIT_MENTION_INSERT,` — Slack-style composer toolbar actions.
- `UI_HIT_MSG_PIN,` — Part 14A: pins, unreads, receipts and permalinks.
- `UI_HIT_MSG_PIN,` — index = feed row: pin or unpin.
- `UI_HIT_MSG_MARK_UNREAD,` — index = feed row.
- `UI_HIT_MSG_COPY_LINK,` — index = feed row.
- `UI_HIT_PINS_OPEN,` — The header's pin badge: toggles the panel.
- `UI_HIT_PIN_JUMP,` — index = AppProductivity.pin_rows index.
- `UI_HIT_PIN_UNPIN,` — index = AppProductivity.pin_rows index.
- `UI_HIT_UNREADS_FILTER,` — The sidebar's "All Unreads" row.
- `UI_HIT_JUMP_UNREAD,` — The feed's "Jump to first unread" pill.
- `UI_HIT_READ_RECEIPTS_TOGGLE,` — Settings: opt-in read receipts.
- `UI_HIT_LATER_VIEW,` — Part 14B: Later, Reminders, Scheduled, Forward/Quote, Snippets, Translation.
- `UI_HIT_LATER_TAB,` — index = BookmarkStatus.
- `UI_HIT_BOOKMARK_JUMP,` — index = BookmarkTable index.
- `UI_HIT_BOOKMARK_STATUS,` — index = item_idx * 4 + next_status.
- `UI_HIT_BOOKMARK_REMOVE,` — index = BookmarkTable index.
- `UI_HIT_REMINDER_SNOOZE,` — index = minutes (e.g. 20 or 60).
- `UI_HIT_REMINDER_COMPLETE,` — index = ReminderTable index (UINT32_MAX = active due banner).
- `UI_HIT_REMINDER_REMOVE,` — index = ReminderTable index.
- `UI_HIT_SCHEDULED_EDIT,` — index = AppProdB.scheduled index.
- `UI_HIT_SCHEDULED_SEND_NOW,` — index = AppProdB.scheduled index.
- `UI_HIT_SCHEDULED_CANCEL,` — index = AppProdB.scheduled index.
- `UI_HIT_MSG_SAVE_LATER,` — index = feed row.
- `UI_HIT_MSG_REMIND,` — index = feed row.
- `UI_HIT_MSG_FORWARD,` — index = feed row.
- `UI_HIT_MSG_QUOTE,` — index = feed row.
- `UI_HIT_MSG_TRANSLATE,` — index = feed row.
- `UI_HIT_MSG_MORE,` — index = feed row.
- `UI_HIT_SEND_LATER_PRESET,` — index = preset (0..3).
- `UI_HIT_SNIPPET_TOGGLE,` — index = feed row.
- `UI_HIT_SNIPPET_COPY,` — index = feed row.
- `UI_HIT_SNIPPET_SAVE,` — index = feed row.
- `UI_HIT_TRANSLATE_DISMISS,` — index = feed row.
- `UI_HIT_REMIND_PRESET,` — index = preset (0..3).
- `UI_HIT_FORWARD_TARGET,` — index = Directory channel index.
- `UI_HIT_ACCOUNT_ACTION,` — Part 15.
- `UI_HIT_ACCOUNT_ACTION,` — index = account_action_index(AccountAction, param).
- `UI_HIT_CHANNEL_ACTION,` — Part 16: index = channel_action_index(ChannelAction, param).
- `UI_HIT_USER_CARD,` — index = Directory user index: their profile side panel.
- `UI_HIT_ADMIN_ACTION,` — Part 21.
- `UI_HIT_ADMIN_ACTION,` — index = admin_action_index(AdminAction, param).
- `UI_HIT_MSG_REPORT,` — index = feed row: report it to the admins.
- `UI_HIT_POLISH_ACTION,` — Part 22.
- `UI_HIT_POLISH_ACTION,` — index = polish_action_index(PolishAction, param).
- `#define UI_PICK_ITEM_CUSTOM_BIT 0x10000u` — Picker items: standard emoji index, or a custom emote index with this bit.
- `float fraction;` — 0..1 across the element (UI_HIT_MEDIA_SCRUB, UI_HIT_VIEWER_SCRUB).

## `input_edit.c`
- `static size_t input_edit_sanitize(StrSlice text, bool multiline, char *out, size_t out_cap) {` — Copies `text` into `out` normalizing line endings when `multiline` is true (or replacing tabs/newlines with spaces in single-line mode) and dropping other control characters, including bidi overrides and isolates.
- `if (pos + step < text.len && text.ptr[pos + step] == '\n') {` — Collapse CRLF into a single newline in multi-line mode.
- `return false;` — Rejected input leaves the selection alone.
- `size_t source_len = utf8_floor_boundary(text.ptr, text.len, room);` — Truncate the (valid) source on a code point boundary first. Sanitizing only drops or replaces single ASCII bytes, so the result stays valid UTF-8 and can only shrink: it always fits in `room`.
- `static size_t edit_line_start(const InputEdit *edit, size_t offset) {` — Line boundary helpers (multi-line navigation)
- `size_t prev_end = cur_start - 1u;` — The '\n' separating previous line.
- `bool input_edit_move_left(InputEdit *edit) {` — Cursor movement & selection
- `static bool edit_wrap_selection(InputEdit *edit, const char *prefix, const char *suffix) {` — Formatting helpers (Part 12)
- `memmove(&edit->text[end + slen], &edit->text[end], edit->len - end);` — Insert suffix first so `start` remains valid.
- `edit->anchor = start + plen;` — Keep the inner text selected.
- `edit->anchor = start + plen;` — Place caret between prefix and suffix.

## `input_edit.h`
- `#define INPUT_EDIT_MAX_BYTES 32768u` — UTF-8 edit buffer (single-line or multi-line) with a cursor and selection. Pure logic (no SDL) so it can be unit tested. Invariants: text[0..len) is always valid UTF-8 and text[len] == '\0'. cursor and anchor are always code point boundaries in [0, len]. The selection is the text between anchor and cursor (anchor is where it started, cursor where it ends; either may come first). When they are equal nothing is selected. Typing replaces the selection; plain cursor moves collapse it.
- `#define INPUT_EDIT_MAX_BYTES 32768u` — Part 20: lifted from 8 KiB for large Canvases.
- `bool multiline;` — When true, preserves '\n' and enables multi-line navigation.
- `bool input_edit_insert(InputEdit *edit, StrSlice text);` — Inserts at the cursor. Invalid UTF-8 is rejected; in single-line mode newlines/tabs become spaces, while in multi-line mode '\r\n'/'\r' normalize to '\n' and '\n' is preserved. Other control characters and bidi overrides are dropped. Input that does not fit is truncated on a code point boundary. Returns true if anything changed.
- `bool input_edit_select_left(InputEdit *edit);` — Shift+arrow / Shift+Home / Shift+End: move the cursor, keep the anchor.
- `bool input_edit_select_range(InputEdit *edit, size_t anchor, size_t cursor);` — Sets anchor and cursor (each clamped to a code point boundary); equal values just place the cursor. Returns true if anything changed.
- `bool input_edit_selection(const InputEdit *edit, size_t *out_start, size_t *out_end);` — The selected bytes [start, end); false when nothing is selected.
- `bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end);` — Removes text[start, end) (both clamped to code point boundaries of the current text) and puts the cursor at start, with nothing selected.
- `bool input_edit_apply_format(InputEdit *edit, InputFormatKind kind);` — Applies Markdown formatting around the selection (or inserts delimiters at the cursor, or prefixes selected/current lines for quote/list formats).
- `StrSlice input_edit_trimmed(const InputEdit *edit);` — The text with surrounding whitespace (spaces/newlines) removed.

## `list_table.c`
- **File overview:** Part 16: the List LWW table (see list_table.h).
- `static bool list_parse_number(StrSlice value, double *out) {` — Values
- `static ListColumn *list_column_mut(ListTable *table, CrdtId id) {` — Lookup
- `typedef struct {` — Applying records (each validated before any record is applied)
- `return;` — An older (or the same) write loses.
- `static void list_apply_cell(ListTable *table, const ListRecord *rec) {` — A cell needs its row and column (causal order guarantees both arrived); its value must suit the column's type at the time of writing.
- `return;` — Replayed.
- `static CrdtId list_next_ts(ListTable *table, uint64_t replica) {` — Builders
- `static char list_lower(char c) {` — Sorted, filtered view
- `static int list_compare_values(ListColumnType type, const char *a, const char *b) {` — Empty values always sort last, whichever direction.
- `static void list_sort_keys(ListSortKey *keys, size_t n, ListColumnType type, bool is_descendi...` — Insertion sort: at most LIST_MAX_ROWS rows, stable (ties keep creation order).
- `static ListSortKey keys[LIST_MAX_ROWS];` — UI thread only.

## `list_table.h`
- **File overview:** Part 16: a List is a small shared table (typed columns, rows, cells and per-row comments) kept as a last-writer-wins CRDT: every column, row and cell carries the Lamport timestamp of its last write and a newer write wins, whatever order ops arrive in. Deletions are tombstones (a newer write can bring a row back, as in every LWW map). Comments only grow.
- `#include <stdbool.h>` — Op plaintext (inside a sealed DOC_OP), big-endian: u8 version (1), u16 record count, then records: COLUMN (1): CrdtId id, CrdtId ts, u8 type, u8 is_deleted, text name ROW (2): CrdtId id, CrdtId ts, u8 is_deleted CELL (3): CrdtId row, CrdtId column, CrdtId ts, text value COMMENT (4): CrdtId id, CrdtId row, text body TITLE (5): CrdtId ts, text title (the list's name) A comment's author and time come from the DOC_OP that carried it (the hub stamps them; the author's signature covers the op).
- `#include <stdbool.h>` — Pure and SDL-free.
- `LIST_COL_NUMBER   = 1,` — Empty, or a decimal number.
- `LIST_COL_CHECKBOX = 2,` — "" (unchecked) or "1".
- `LIST_COL_DATE     = 3,` — Empty, or YYYY-MM-DD.
- `ListColumn columns[LIST_MAX_COLUMNS];` — First-write order (the log's: the same everywhere).
- `ListRow rows[LIST_MAX_ROWS];` — First-write order.
- `ListCell *cells;` — Heap: LIST_MAX_CELLS.
- `ListComment *comments;` — Heap: LIST_MAX_COMMENTS, arrival order.
- `ErrCode list_apply(ListTable *table, ByteSlice op, uint64_t author_id, int64_t sent_at_ms);` — Applies one op. author_id / sent_at_ms: from its DOC_OP. Malformed ops (bad codec, invalid UTF-8, a cell value its column type rejects) change nothing: ERR_MALFORMED_PACKET. Writes past a cap are dropped.
- `ErrCode list_make_column(ListTable *table, uint64_t replica, CrdtId id, StrSlice name, ListCo...` — Builders for local edits: each encodes one op into out (the caller then applies it through list_apply like anyone else's). A zero id mints a new one; *out_id (may be NULL) receives the id written.
- `const char *list_cell_value(const ListTable *table, CrdtId row_id, CrdtId column_id);` — The value of a cell ("" when never written).
- `CrdtId sort_column;` — Zero: creation order.
- `CrdtId filter_column;` — Zero: no filter.
- `StrSlice filter_text;` — Case-insensitive (ASCII) substring; for a checkbox "1" or "".
- `size_t list_view(const ListTable *table, const ListViewSpec *spec, uint32_t *out_rows, size_t...` — Indexes into table->rows of the live rows the spec keeps, sorted by the column's type (numbers numerically, dates by day, text case-insensitively; empty values last). Returns the count written (at most cap).

## `media_table.c`
- `entry->state = MEDIA_ENTRY_NONE;` — Reload from the disk cache when shown again.
- `static size_t media_table_index(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_B...` — Index of the entry for sha256, or MEDIA_TABLE_CAPACITY when absent.
- `static MediaEntry *media_table_free_slot(MediaTable *table) {` — A free slot, else the least recently used idle entry (recycled).
- `static void media_table_enforce_budget(MediaTable *table) {` — Evicts least recently drawn textures (never this frame's) until within budget.
- `return;` — Everything left is on screen right now.
- `entry->tex_bytes = (size_t)width * (size_t)height * 4u;` — Sides <= MEDIA_MAX_THUMB_SIDE.
- `entry->last_used_frame = table->frame;` — A fresh texture counts as just used, so it is not the first evicted.

## `media_table.h`
- `#define MEDIA_TABLE_CAPACITY     512u` — What the UI knows about each attachment it has shown recently: whether the blob is cached, being fetched or decoded, and its GPU texture (the "Explicit Heap / LRU" tier of CLAUDE.md §2). Pure logic: textures are opaque pointers released through a callback, so this is unit tested without a GPU (tests/unit/test_media_table.c).
- `#define MEDIA_TABLE_CAPACITY     512u` — Texture memory is bounded: once the textures exceed the budget, the least recently drawn ones that are not on screen this frame are released (their entry goes back to MEDIA_ENTRY_NONE and is reloaded from the disk cache if scrolled back to). Textures not drawn for a while are released too, so memory returns to its baseline after scrolling through a media-heavy feed.
- `MEDIA_ENTRY_NONE,` — Nothing requested yet (or texture evicted).
- `MEDIA_ENTRY_LOADING,` — A worker is reading / verifying / decoding it.
- `MEDIA_ENTRY_FETCHING,` — Downloading from the hub.
- `MEDIA_ENTRY_READY,` — Cached locally (texture set for images/videos).
- `MEDIA_ENTRY_FAILED,` — Unavailable or undecodable; `error` says why.
- `void *texture;` — Owned through the table's free callback.
- `uint64_t transfer_done;` — Download progress while FETCHING.
- `AttachmentCrypto e2ee;` — Part 9: encrypted DM blob fetch & decryption info.
- `MediaEntry *entries;` — MEDIA_TABLE_CAPACITY slots (heap).
- `uint64_t frame;` — Advanced by media_table_begin_frame.
- `void media_table_destroy(MediaTable *table);` — Releases every texture.
- `MediaEntry *media_table_get(MediaTable *table, const Attachment *att);` — Finds or creates the entry for an attachment. When the table is full the least recently used idle entry is recycled; NULL if every entry is busy.
- `void media_table_touch(MediaTable *table, MediaEntry *entry, uint64_t now_ms);` — Marks an entry as on screen in the current frame (protects its texture).
- `void media_table_set_texture(MediaTable *table, MediaEntry *entry, void *texture, uint32_t wi...` — Stores a decoded texture (taking ownership), then evicts down to budget.
- `void media_table_trim(MediaTable *table, uint64_t now_ms, uint64_t idle_ms);` — Releases textures not drawn during the last idle_ms milliseconds.

## `mentions.c`
- `static bool mention_is_boundary(StrSlice text, size_t at) {` — A sigil starts a token only at the start or after a non-name character (so "a@b.com" is an address, not a mention).
- `static size_t mention_name_len(StrSlice text, size_t at) {` — Length of the name after a sigil at `at`, trailing punctuation dropped.
- `static bool mention_subsequence(StrSlice query, StrSlice candidate, uint32_t *out_word_starts) {` — Subsequence match; *out_word_starts counts matches on a word start.
- `return 100 - length_penalty;` — Everything matches; shortest first.

## `mentions.h`
- `#define MENTION_MAX_SPANS 32u` — @mentions and #channel links in message text (Part 15). Pure logic: no SDL, no AppState, so it is unit tested on its own (tests/unit/test_mentions.c).
- `#define MENTION_MAX_SPANS 32u` — A token is a sigil ('@' or '#') at the start of the text or after a character that cannot be part of a name, followed by name characters ([A-Za-z0-9._-], the hub's user name alphabet). Trailing '.' and '-' are punctuation ("ping @ana."), and nothing inside `code` counts.
- `MENTION_KIND_NAME,` — @name: a user or a user group (the caller resolves which).
- `MENTION_KIND_HERE,` — @here: members who are online.
- `MENTION_KIND_CHANNEL,` — @channel / @everyone: every member.
- `MENTION_KIND_CHANNEL_LINK,` — #name.
- `size_t start;` — Byte offset of the sigil.
- `size_t len;` — Sigil + name.
- `StrSlice name;` — Without the sigil (points into the scanned text).
- `size_t mention_scan(StrSlice text, MentionSpan *out, size_t cap);` — Fills up to `cap` spans in text order; returns how many.
- `typedef struct {` — Who "me" is, for deciding whether a message mentions us.
- `const StrSlice *group_names;` — Groups we belong to.
- `bool is_online;` — @here only reaches people who are around.
- `MENTION_HIT_DIRECT    = 1u << 0,` — @self_name.
- `MENTION_HIT_GROUP     = 1u << 1,` — @a-group-we-are-in.
- `MENTION_HIT_BROADCAST = 1u << 2,` — @channel, @everyone, or @here while online.
- `uint32_t mention_hits_self(StrSlice text, const MentionSelf *self);` — MentionHit bits for `text`.
- `bool mention_query_at(StrSlice text, size_t cursor, char *out_sigil, size_t *out_start, StrSl...` — Autocomplete: when the cursor sits right after "@que" or "#que" (a token that started at a valid boundary), reports the sigil, where the token starts, and the query typed so far (may be empty).
- `int32_t mention_fuzzy_score(StrSlice query, StrSlice candidate);` — Ranks `candidate` for `query` (ASCII case-insensitive): -1 = no match, higher = better. Exact > prefix > word-start subsequence > subsequence; shorter candidates win ties.

## `message_window.c`
- `static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {` — Reaction pool (Part 22)
- `static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {` — Returns msg's block to the pool (no-op without one).
- `ErrCode err = grow_reserve(&items, &window->reaction_free_cap, window->reaction_free_count + 1u,` — Never more free entries than blocks handed out, which is <= MW_CAPACITY + 1.
- `}` — On failure the block is only leaked until the next mw_reset.
- `static bool mw_acquire_reactions(MessageWindow *window, ChatMessage *msg) {` — A cleared block for msg (reusing a returned one first); false when the pool cannot grow.
- `window->reaction_block_used = 0;` — Every block is free again.
- `static size_t mw_lower_bound(const MessageWindow *window, uint64_t id) {` — Index of the first item with id >= `id`.
- `for (size_t i = window->count; i > 0; i--) {` — Pending entries live at the tail, so scanning backwards is O(1) typically.
- `for (size_t i = window->count; i > 0; i--) {` — Walk back past any pending optimistic tail entries to find the last authoritative server id.
- `static void mw_trim(MessageWindow *window, MwTrimSide side) {` — Drops MW_TRIM_CHUNK messages from one end. Survivors' arena slices are compacted into the spare arena, then the old arena is reset in one O(1) call.
- `msg.author_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.author_slice));` — Compact slices into new_arena (max_capacity guarantees fit).
- `static bool mw_input_is_valid(const ChatMessageInput *msg, bool require_id) {` — A message is text, an attachment, both, or a deletion tombstone.
- `return MW_OUT_OF_RANGE;` — It fell into the part we just dropped.
- `memmove(&window->items[pos], &window->items[pos + 1u],` — Remove from old tail slot first.
- `if (mw_find(window, message_id) >= 0) {` — If the confirmed PACKET_MESSAGE already arrived, the duplicate pending placeholder is simply dropped.
- `size_t dst = mw_lower_bound(window, message_id);` — Re-insert into sorted server-id order; arena slices stay valid in place.
- `msg->height = 0.0f;` — The reaction row disappears.

## `message_window.h`
- `#define MW_CAPACITY            1000u` — The loaded slice of the active channel: up to MW_CAPACITY consecutive messages, sorted by id, paged in and out of the local database as the user scrolls. Pure logic (no SDL), unit tested.
- `#define MW_CAPACITY            1000u` — Invariant: confirmed messages form a CONTIGUOUS range of channel history. Pending optimistic sends sit at the tail with synthetic ids >= MW_PENDING_ID_BASE until reconciled asynchronously by a server MESSAGE_ACK frame (Part 7).
- `#define MW_CAPACITY            1000u` — Memory (the "View / Channel arena" tier, Part 7): Message author and body strings live in contiguous growable arena blocks referenced by ArenaSlice (uint32_t offset, uint32_t len), never individual malloc() allocations or raw pointers that break on growth. Arenas start small (64 KiB each) and grow only if needed up to MW_ARENA_MAX_BYTES, keeping idle & active client RAM well below 15 MB. Trimming copies survivors into the spare arena and resets the old one in one O(1) bulk reset; channel switching resets both arenas in nanoseconds.
- `#define MW_PENDING_ID_BASE     (1ull << 62)` — Synthetic id range for optimistic local messages not yet ACKed by the server. Strictly above any real SQLite autoincrement id so items[] stays sorted.
- `#define MSG_MAX_REACTIONS 20u` — Distinct reaction names shown under one message (the hub enforces the same cap, HUB_MAX_REACTIONS_PER_MESSAGE).
- `char name[EMOJI_MAX_NAME_BYTES + 1];` — Shortcode or custom emote name.
- `MSG_DELIVERY_PENDING   = 1,` — Optimistically rendered; awaiting server MESSAGE_ACK.
- `MSG_DELIVERY_FAILED    = 2,` — Local send failed or disconnected before ACK.
- `MSG_DELIVERY_QUEUED    = 3,` — Persisted in pending_outbox; flushes on reconnect (Part 12).
- `typedef struct {` — Input descriptor passed to mw_insert / mw_insert_pending / mw_insert_queued.
- `uint64_t id;` — Confirmed server id (ignored / 0 for mw_insert_pending).
- `uint64_t client_nonce;` — Non-zero while pending, queued, or failed; 0 once reconciled.
- `ArenaSlice author_slice;` — (offset, len) in the active window arena.
- `ArenaSlice body_slice;` — (offset, len) in the active window arena.
- `Attachment attachment;` — Value type: no arena needed.
- `uint32_t reaction_block;` — Part 22: reactions live in the window's sparse pool (most messages have none, and an inline array cost ~800 bytes per loaded message). 1-based index of this message's block, 0 = no reactions; read them with mw_msg_reaction.
- `uint32_t reaction_count;` — In first-used order, at most MSG_MAX_REACTIONS.
- `float height;` — Layout cache, filled in after the row is drawn. 0 = never measured.
- `float height_width;` — Feed width the height was measured at.
- `typedef struct {` — One message's reactions (Part 22 reaction pool).
- `ChatMessage *items;` — MW_CAPACITY slots (heap).
- `uint64_t pending_seq;` — Monotonic suffix for MW_PENDING_ID_BASE ids.
- `MsgReactionBlock *reaction_blocks;` — Part 22: reaction blocks, handed out on a message's first reaction and returned when its reactions are cleared or the message leaves the window. Grows on demand up to one block per loaded message.
- `size_t reaction_block_used;` — Blocks ever handed out since the last reset.
- `uint32_t *reaction_free;` — 1-based indexes of returned blocks.
- `typedef enum {` — Which end to drop from when the window is full.
- `MW_TRIM_OLDEST,` — Appending newer messages (user is at the bottom).
- `MW_TRIM_NEWEST,` — Prepending older messages (user scrolled up).
- `MW_DUPLICATE,` — Same id (or client_nonce) already present.
- `MW_OUT_OF_RANGE,` — Would break contiguity; the database still has it.
- `MW_FAILED,` — Invalid input or out of memory.
- `static inline const MsgReaction *mw_msg_reaction(const MessageWindow *window, const ChatMessa...` — Reaction `slot` of `msg` (a message of `window`), or NULL past the last one.
- `void mw_reset(MessageWindow *window, uint64_t channel_id);` — Empties the window and points it at another channel in O(1).
- `MwInsertResult mw_insert(MessageWindow *window, const ChatMessageInput *msg, MwTrimSide trim_...` — Copies msg's strings into the active arena as ArenaSlices. Layout fields start unmeasured.
- `MwInsertResult mw_insert_pending(MessageWindow *window, uint64_t client_nonce,` — Optimistic local send (Part 7): appends a pending message immediately using `client_nonce` (must be non-zero). Reconciled asynchronously via mw_reconcile_ack.
- `MwInsertResult mw_insert_queued(MessageWindow *window, uint64_t client_nonce,` — Offline compose queue entry (Part 12): rendered with MSG_DELIVERY_QUEUED.
- `bool mw_apply_edit(MessageWindow *window, uint64_t message_id, StrSlice new_body, int64_t edi...` — In-place message edit / deletion tombstone / thread reply counter updates (Part 12).
- `bool mw_reconcile_ack(MessageWindow *window, uint64_t client_nonce, uint64_t message_id,` — Reconciles a pending message matching `client_nonce` to the authoritative server `message_id` and `sent_at_ms`, preserving sorted order and deduplicating if the confirmed message already arrived. Returns true if a pending entry matched.
- `bool mw_fail_pending(MessageWindow *window, uint64_t client_nonce);` — Marks a pending optimistic message as failed. Returns true if found.
- `void mw_fail_all_pending(MessageWindow *window);` — Marks all still-pending optimistic messages as failed (e.g. on disconnect).
- `int64_t mw_find(const MessageWindow *window, uint64_t id);` — Index of `id` (confirmed or synthetic pending), or -1.
- `int64_t mw_find_nonce(const MessageWindow *window, uint64_t client_nonce);` — Index of pending/failed message with `client_nonce`, or -1.
- `uint64_t mw_first_id(const MessageWindow *window);` — Confirmed message id bounds (ignores pending optimistic sends); 0 when none.
- `void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id);` — Reactions come from the database (store pages), never from counting live events, so a refresh replaces them. Both invalidate the row's height. Clears the reactions of every loaded message with first_id <= id <= last_id.
- `void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool...` — Appends one aggregated reaction to message `id` (ignored when the message is not loaded, the name is invalid or the message is at its cap).
- `void mw_invalidate_heights(MessageWindow *window);` — Clears cached row heights after a zoom or message-density change (Part 11).

## `notify_rules.c`
- `return minute_of_day >= start || minute_of_day < end;` — Spans midnight.
- `size_t colon = text.len - 3u;` — "H:MM" or "HH:MM".
- `return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || notify_is_digit(c) || c == '_' ||` — Bytes >= 0x80 belong to multi-byte UTF-8 letters: treat them as word characters.
- `bool is_personal = in->is_dm || (in->mention_hits & (MENTION_HIT_DIRECT | MENTION_HIT_GROUP))...` — Personal: written to us, naming us, our group, or a word we watch. These still count (badge, Activity) through a mute and "Nothing"; they still alert through a mute, but "Nothing" means no alerts at all.
- `bool wants_alert = in->is_muted ? (is_personal && !in->is_dm)` — A muted DM stays quiet.
- `static size_t notify_utf8_len(unsigned char lead) {` — Bytes in the UTF-8 sequence that starts with `lead` (input is valid UTF-8).
- `char text[NOTIFY_CLEAN_SCRATCH_BYTES];` — Bidi controls (which can make a banner read differently from the message) and combining-mark floods go first, as in the chat view.
- `memcpy(out, "\xE2\x80\x90", 3);` — U+2010 HYPHEN
- `bool is_c1 = len == 2 && p[0] == 0xC2u && p[1] <= 0x9Fu;` — U+0080..U+009F
- `memcpy(&out[n], p, len);` — Fits: limit - start <= cap - 1 - (prefix bytes).

## `notify_rules.h`
- `typedef enum {` — Who gets told about a new message, and how (Part 15). Pure logic, unit tested in tests/unit/test_dnd_schedule.c. The client decides everything locally after decrypting: the hub never learns who was mentioned.
- `typedef enum {` — Per-channel setting. DEFAULT means ALL for direct messages and MENTIONS for channels.
- `typedef struct {` — Do Not Disturb: a manual snooze and/or daily quiet hours (local time).
- `uint16_t quiet_start_min;` — Minute of the day, 0..1439.
- `uint16_t quiet_end_min;` — Exclusive; before start = spans midnight.
- `int64_t snooze_until_ms;` — Wall clock; 0 = not snoozed.
- `bool dnd_quiet_hours_contain(uint16_t start_min, uint16_t end_min, int32_t minute_of_day);` — start == end is an empty window (never quiet), not a full day.
- `bool dnd_parse_time(StrSlice text, uint16_t *out_minute);` — Parses "HH:MM" (24 h).
- `#define NOTIFY_MAX_KEYWORDS      16u` — Keyword alerts: up to 16 words or phrases, matched case-insensitively (ASCII) on word boundaries.
- `bool keyword_list_parse(StrSlice csv, KeywordList *out);` — Comma-separated; blanks trimmed, empties skipped, duplicates dropped. False when a keyword is too long, there are too many, or it is not UTF-8.
- `uint32_t mention_hits;` — MentionHit bits (ui/mentions.h).
- `bool is_dnd;` — Presence DND, snooze or quiet hours.
- `bool is_viewing;` — The window has focus and shows this channel.
- `bool is_fresh;` — Sent moments ago (not history being synced).
- `bool counts_as_mention;` — Red badge and an Activity entry.
- `bool should_alert;` — OS notification (and Dock bounce).
- `#define NOTIFY_BANNER_TITLE_BYTES 96u` — Text for an OS notification banner (Part 15, moved here in Part 17 so it is unit tested). Message text is hostile, and on Linux and macOS it is handed to a helper program as one argv element (never through a shell): invalid UTF-8 gives an empty string; unicode_sanitize() first (bidi controls, combining-mark floods); C0/C1 control characters are dropped, newlines and tabs become spaces; at most cap-1 bytes, cut on a character boundary, always terminated; a leading '-' becomes U+2010 so the helper never reads an option.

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
- `void os_notify_banner(OsNotify *notify, StrSlice title, StrSlice body);` — Title and body are UTF-8; control characters are dropped and both are shortened. At most one banner per second (the rest are coalesced away).
- `void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget tar...` — Part 20: banner with click-to-message target routing.
- `void os_notify_on_target_clicked(OsNotify *notify, OsNotifyTarget target);` — Records a clicked notification target and wakes the event loop.
- `bool os_notify_take_target(OsNotify *notify, OsNotifyTarget *out_target);` — Retrieves and clears the clicked target when OS_NOTIFY_ACTION_OPEN_TARGET fires.
- `void os_notify_attention(OsNotify *notify);` — Bounces the Dock icon / flashes the taskbar entry until focused.
- `void os_notify_set_badge(OsNotify *notify, uint32_t count);` — 0 clears the badge. Also updates the tray tooltip.
- `OsNotifyAction os_notify_poll(OsNotify *notify);` — Reaps finished helper processes; returns the next tray action.
- `int64_t os_notify_system_idle_ms(void);` — Milliseconds since the last keyboard/mouse input anywhere; -1 when the platform does not say (see platform/plat_idle.h). May take a D-Bus round trip on Linux: call it rarely.

## `permalink.c`
- `static bool permalink_take_id(StrSlice text, size_t *pos, uint64_t *out) {` — Parses one decimal id from text[*pos] up to the next '/' or the end.
- `return false;` — Would not fit the hub's signed 64-bit ids.
- `return false;` — Empty, zero, or a leading zero (one spelling per id).
- `if (!ok || pos != uri.len) {` — Nothing may follow the message id: no '/', '?', '#', or anything else.
- `static size_t permalink_put_id(char *out, uint64_t id) {` — Appends the decimal digits of a non-zero id (at most 19).

## `permalink.h`
- `#define PERMALINK_SCHEME          "clack:` — clack:// message permalinks (Part 14A). Pure and SDL-free.
- `#define PERMALINK_SCHEME          "clack:` — clack://<hub_fingerprint>/<channel_id>/<message_id>
- `#define PERMALINK_SCHEME          "clack:` — <hub_fingerprint> is the hub identity fingerprint as 32 lowercase hex digits (the "ab12 cd34 ..." display form without spaces). The ids are decimal, non-zero, without leading zeros or a sign, and fit in an int64.
- `#define PERMALINK_SCHEME          "clack:` — Security: a URI arrives from the command line, a drag-and-drop or the OS URL handler, so it is hostile input. The parser accepts exactly the shape above: no query, fragment, user info, port, percent-encoding, whitespace, extra path segments or trailing slash, and nothing past PERMALINK_MAX_URI_BYTES. A parsed link only names a hub; callers must still match it against a workspace that is already configured locally and must never connect to a new hub or send anything because of it.
- `#define PERMALINK_MAX_ID_DIGITS   19u` — INT64_MAX has 19 digits.
- `#define PERMALINK_MAX_URI_BYTES   80u` — "clack://" + 32 + "/" + 19 + "/" + 19 = 80.
- `char hub_fp_hex[PERMALINK_FP_HEX_CHARS + 1];` — Lowercase, NUL-terminated.
- `ErrCode permalink_parse(StrSlice uri, Permalink *out);` — ERR_OK and *out filled, or ERR_MALFORMED_PACKET for anything else (ERR_INVALID_ARG for NULL pointers). *out is untouched on failure.
- `bool permalink_normalize_fingerprint(StrSlice display, char out_hex[PERMALINK_FP_HEX_CHARS +...` — Turns a display fingerprint ("ab12 cd34 ...", spaces optional) into the 32-digit lowercase form. False unless it holds exactly 32 hex digits.
- `bool permalink_matches_hub(const Permalink *link, StrSlice display);` — True when `display` (a pinned hub fingerprint) is the hub `link` names.
- `ErrCode permalink_format(StrSlice hub_fingerprint, uint64_t channel_id, uint64_t message_id,...` — Writes the URI and its length (without NUL). ERR_BUFFER_TOO_SMALL when `cap` cannot hold it plus a NUL; ERR_INVALID_ARG for a bad fingerprint or zero / oversized ids.
- `bool permalink_has_scheme(StrSlice text);` — True when the text looks like it was meant as a permalink (starts with the scheme, any case), so callers can tell "not a link" from "a bad link".

## `pins.c`
- `table->entries[index] = table->entries[table->count - 1u];` — Order is rebuilt when listing.
- `uint32_t at = n;` — Insertion sort: at most PINS_MAX_PER_CHANNEL entries.

## `pins.h`
- `#define PINS_MAX_PER_CHANNEL 100u` — Pinned messages known to this client (Part 14A). Pure and SDL-free. Mirrors the hub: rebuilt from PIN_UPDATE packets on every bootstrap and kept current by live ones. Fixed-size: the hub caps pins per channel at PINS_MAX_PER_CHANNEL, and the table as a whole at PINS_MAX_TOTAL (extra pins beyond that are not shown until others are removed).
- `bool pins_apply(PinTable *table, const PinEntry *pin, bool is_pinned);` — Adds/updates (is_pinned) or removes a pin. True when the table changed.
- `uint32_t pins_list(const PinTable *table, uint64_t channel_id, PinEntry *out, uint32_t cap);` — The channel's pins, most recently pinned first. Returns how many were written.
- `void pins_clear_channel(PinTable *table, uint64_t channel_id);` — Forget a channel we left.

## `popout.h`
- `#define POPOUT_MAX_WINDOWS 4u` — Part 18: Multi-Window / Pop-Out Conversations. Pure state registry (SDL-free, in clack_ui_logic) tracking up to POPOUT_MAX_WINDOWS detached channels, DMs, or threads sharing the main thread's event loop and AppState.
- `uint32_t sdl_window_id;` — Bound by main.c when the SDL3 window exists.
- `uint64_t thread_parent_id;` — 0 = channel/DM feed; >0 = detached thread.
- `ErrCode popout_registry_open(PopoutRegistry *reg, uint64_t channel_id, uint64_t thread_parent...` — Opens (or focuses if already open) a pop-out for (channel_id, thread_parent_id). Returns ERR_LIMIT_REACHED if all POPOUT_MAX_WINDOWS slots are in use.
- `uint32_t popout_registry_sync_channel(PopoutRegistry *reg, uint64_t channel_id, uint64_t late...` — Marks every open pop-out viewing `channel_id` as needing redraw and records the latest message id for multi-window state synchronization.

## `prefs.c`
- `static bool prefs_parse_notify_key(StrSlice k, StrSlice json, size_t *pos, UiPrefs *prefs, bo...` — Part 15 keys. *out_handled is false for a key this does not know.
- `} else if (str_equals(k, str_from_cstr("theme"))) {` — Parsed above.
- `char safe_keywords[UI_NOTIFY_KEYWORDS_MAX];` — Keywords are free text: quotes, backslashes and control characters are dropped rather than escaped (the parser never needs them back).
- `char contents[PREFS_MAX_BYTES];` — Sized for the longest possible file (URL and keywords at their caps).

## `prefs.h`
- `#define UI_ZOOM_MIN_PCT       75u` — Local user preferences (Part 11): selected VS Code theme, font zoom, message density, and reduced-motion accessibility setting. Stored as a small bounded JSON file (`prefs.json`) in `--data-dir`.
- `#define UI_NOTIFY_KEYWORDS_MAX 400u` — Comma-separated (ui/notify_rules.h caps the list).
- `bool link_unfurling;` — Opt-in client-side OpenGraph previews (Part 12; off by default).
- `bool read_receipts;` — Part 14A: send our read cursor to channel members and show theirs ("Seen by"). Off by default: without it the hub only relays our cursor to our own devices.
- `bool translate_enabled;` — Part 14B: strictly opt-in message-level translation (off by default).
- `bool notify_desktop;` — Part 15: notifications (all local).
- `bool notify_desktop;` — OS banners.
- `bool notify_badge;` — Dock / taskbar badge and the tray count.
- `bool notify_previews;` — Message text inside banners (off: "New message").
- `uint16_t quiet_start_min;` — Minute of the day (local time).
- `uint32_t dnd_until_s;` — Manual snooze, Unix seconds; 0 = none.
- `uint32_t idle_minutes;` — Away after this long without input; 0 = never.
- `char default_mic[UI_DEVICE_NAME_MAX];` — Part 19: Audio/Video defaults, background blur, opt-in local captions & calendar.
- `bool update_checks;` — Part 22: opt-in update checks (they reveal this IP to the update host), an optional self-hosted mirror for the signed manifest, and the UI language ("" follows the system locale).

## `quick_switcher.c`
- `int32_t penalty = (int32_t)((candidate.len - query.len) > 40u ? 40u : (candidate.len - query....` — Gentle preference for shorter candidate names on tie.
- `if (query.len > 0 && query.ptr[0] == '>') {` — Strip leading '>' and whitespace when matching against command label.
- `StrSlice name = str_from_cstr(c->label + 1);` — Match against label without leading '>' so ">theme" and "theme" both score cleanly.
- `void nav_history_clear(NavHistory *h) {` — Navigation History
- `h->count = h->cursor + 1u;` — Drop forward entries beyond current cursor.

## `quick_switcher.h`
- `#define QS_MAX_ITEMS      32u` — Part 18: VS Code Command Palette-style Quick Switcher (Cmd/Ctrl+K) and Back/Forward navigation history (Cmd/Ctrl+[ and ], mouse X1/X2). Pure SDL-free logic in clack_ui_logic so it can be unit-tested headlessly.
- `uint64_t target_id;` — channel_id, user_id, or message_id
- `uint64_t aux_id;` — channel_id for threads/files
- `QsCommandId command_id;` — QS_ITEM_COMMAND only
- `bool is_command_mode;` — True when query starts with '>'.
- `int32_t qs_fuzzy_score(StrSlice query, StrSlice candidate);` — Fuzzy subsequence scorer (case-insensitive). Returns >= 0 on match (higher is better), or -1 if `query` is not a subsequence of `candidate`. Empty `query` returns 0.
- `void qs_results_insert(QsResults *results, const QsItem *item);` — Inserts `item` into `results` keeping the top QS_MAX_ITEMS sorted by descending score (stable on tie).
- `void qs_add_builtin_commands(QsResults *results, StrSlice query, bool command_mode);` — Populates built-in '>' commands matching `query` (pass text after '>' in command mode, or full query in general mode).
- `typedef struct {` — --- Back / Forward navigation history ------------------------------------
- `uint64_t thread_parent_id;` — 0 = main channel feed.
- `uint32_t count;` — Total valid entries [0..count-1].
- `uint32_t cursor;` — Current position (valid when count > 0).

## `receipts.h`
- `#define RECEIPTS_MAX_ENTRIES 1024u` — Opt-in read receipts (Part 14A). Pure and SDL-free. Holds the read cursors other members chose to share (the hub only relays shared ones). Nothing is shown, and our own cursor is never shared, unless the "Send & show read receipts" preference is on.
- `bool receipts_apply(ReceiptTable *table, const ReceiptEntry *entry);` — Stores (or replaces) a member's cursor. True when the table changed.
- `void receipts_remove(ReceiptTable *table, uint64_t channel_id, uint64_t user_id);` — Forget one member's cursor (they left the channel).
- `uint32_t receipts_seen_by(const ReceiptTable *table, uint64_t channel_id, uint64_t message_id,` — Users other than `self_user_id` whose cursor has reached `message_id` in the channel, in table order. Returns how many were written.

## `reminders.c`
- `static bool reminder_status_is_valid(uint8_t raw) {` — Table management
- `static char rem_lower(char c) {` — Natural time parser (pure, strict overflow & bounds checks)
- `static StrSlice rem_next_token(StrSlice s, size_t *pos) {` — Reads a word/token ending at whitespace (advances *pos).
- `static bool rem_parse_clock_token(StrSlice tok, int *out_hour, int *out_min) {` — Parses H, H:MM, Ham, Hpm, H:MMam, H:MMpm.
- `size_t ampm_look = look;` — Handle optional space before am/pm like "9 am".
- `struct tm check = {0};` — Reject calendar overflows like 2026-02-30 by verifying round-trip fields.

## `reminders.h`
- `#define REMINDERS_MAX_COUNT     64u` — Pure, SDL-free reminder table and natural-time parser (Part 14B). Used by /remind commands and "Remind me about this" actions.
- `uint64_t channel_id;` — 0 if created standalone via /remind.
- `uint64_t message_id;` — 0 if created standalone via /remind.
- `int64_t fire_at_ms;` — Wall clock ms.
- `int64_t created_at_ms;` — Wall clock ms.
- `StrSlice text;` — Slice into original input buffer (trimmed, valid UTF-8).
- `uint32_t reminders_check_due(ReminderTable *table, int64_t now_wall_ms);` — Transitions any REMINDER_PENDING with fire_at_ms <= now_wall_ms to REMINDER_DUE. Returns the number of reminders that transitioned to DUE.
- `int64_t reminders_next_fire_wall_ms(const ReminderTable *table);` — Earliest fire_at_ms among REMINDER_PENDING entries, or 0 when none are pending.
- `int64_t reminder_tomorrow_9am_ms(int64_t now_wall_ms);` — Returns tomorrow at 09:00:00 local time in wall-clock milliseconds.
- `bool reminder_parse_time(StrSlice input, int64_t now_wall_ms, int64_t *out_fire_at_ms,` — Parses a natural-time prefix at the start of `input` (after trimming leading whitespace): "in <N>s|m|h|d" (or sec/min/hour/day words) "tomorrow" / "tomorrow at <H[:MM][am|pm]>" "YYYY-MM-DD HH:MM" Sets *out_fire_at_ms and *out_rest (remaining text after the time token).
- `bool reminder_is_command(StrSlice input);` — True when trimmed input begins with "/remind" followed by end or whitespace.
- `bool reminder_parse_command(StrSlice input, int64_t now_wall_ms, ReminderParsed *out);` — Parses "/remind me <time_spec> <text>" with strict UTF-8, overflow, and 1..REMINDER_MAX_TEXT_BYTES bounds checks.

## `render.c`
- `#define CORNER_SEGMENTS   10` — Emoji and emote quads are batched (glyph_atlas.h). Anything that could cover them or changes the clip flushes the batch first, so batching never changes what ends up on top.
- `uint64_t now_ms;` — One clock for every animated emote this frame.
- `bool reduced_motion;` — Freeze animated emotes on frame 0 (Part 11).
- `bool needs_frame;` — Some emoji waited for the raster budget.
- `static void render_rounded_rect(SDL_Renderer *renderer, SDL_FRect r, float radius, Clay_Color...` — Filled rounded rectangle as a triangle fan around the centre. Uses one radius (the top-left one) for all corners, which is all this UI needs.
- `const float cx[4] = {r.x + r.w - radius, r.x + r.w - radius, r.x + radius, r.x + radius};` — Corner centres in clockwise order starting top-right, with start angles.
- `static void render_rounded_geometry(SDL_Renderer *renderer, SDL_Texture *texture, SDL_FRect r...` — The rounded-rectangle fan, optionally textured: each vertex's texture coordinate is its position inside `r`, so a texture maps onto the shape unstretched. NULL texture = a flat fill.
- `static void render_image(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {` — Attachment thumbnails and video pictures: imageData is an SDL_Texture the app owns (MediaTable or the player), sized to the element by layout. A corner radius on the element (the profile portrait) clips the picture to a rounded rectangle; without one it is a plain blit, as before.
- `static bool render_emote(RenderCtx *ctx, const EmoteTable *emotes, int32_t index, SDL_FRect d...` — Emoji, emotes and rich text
- `static bool render_emote(RenderCtx *ctx, const EmoteTable *emotes, int32_t index, SDL_FRect d...` — Draws one frame of an emote strip into dst. False when it has no texture.
- `ui_text_draw_px(ctx->text, FONT_ID_BODY, cluster, fallback_color, dst.x, dst.y);` — No emoji font (or atlas full): the text font's own glyph, if any.
- `SDL_FRect div = {card.x, card.y + 24.0f * d, card.w, 1.0f * d};` — Header divider line inside code block
- `if (b->lang_label.len > 0) {` — Language tag
- `glyph_atlas_flush(ctx->atlas);` — Copy code button pill
- `static void render_rich_run(RenderCtx *ctx, const UiCustom *custom, const RichRun *run, float...` — One run of a rich layout; (ox, oy) is the layout origin in pixels.
- `glyph_atlas_flush(ctx->atlas);` — Loading (or unusable): a quiet box of the same size, so nothing moves when the picture arrives.
- `static UiText *g_measure_text = NULL;` — Selection highlight is measured with the body font, like the layout. UI thread only (set by ui_render).
- `static void render_rich_selection(RenderCtx *ctx, const RichLayout *layout, StrSlice source,...` — Highlight rectangles behind the selected bytes [start, end) of `source`.
- `render_rounded_rect(ctx->renderer, box, 4.0f * ctx->density, THEME_INPUT_BG);` — Loading.
- `static void render_input_line(RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {` — Draws text with a caret, scrolling horizontally (and vertically for multi-line) so the caret stays visible.
- `static bool render_clip_within_parent(const RenderCtx *ctx, SDL_Rect *clip) {` — Every clip is the intersection with the enclosing one. The input line used to replace the clip with its own box, so a text field scrolled out of a settings tab still drew its text over the dialog; it now clips to its box *inside* the scroll area and draws nothing when they do not overlap.
- `static bool render_is_clipped_out(const RenderCtx *ctx) {` — An empty intersection stays on the clip stack but is never passed to SDL: SDL_SetRenderClipRect with an empty rect turns clipping **off**, which drew the off-screen part of a clipped element over everything. While the top clip is empty, every command but scissor start/end is skipped (render_should_skip).
- `shouldRender = true;` (third_party/clay.h, CLAY__ELEMENT_CONFIG_TYPE_CLIP) — Local patch to the vendored Clay: it culled the SCISSOR_START of a clip element lying outside the window but always emitted its SCISSOR_END, which then popped the enclosing scroll container's clip (theme cards scrolled above the Appearance tab drew over the dialog header). Clip starts are never culled now; an off-screen one becomes an empty clip above. Keep this when updating clay.h unless upstream balances the pair itself.
- `static void render_thick_line(SDL_Renderer *renderer, SDL_FPoint a, SDL_FPoint b, float w, SD...` — Icons
- `static void render_thick_line(SDL_Renderer *renderer, SDL_FPoint a, SDL_FPoint b, float w, SD...` — A line segment w pixels thick, as a quad.
- `static void render_icon_play(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor color) {` — The triangle sits a little right of centre: its visual weight is on the left, so a centred one looks off.
- `static void render_icon_corners(SDL_Renderer *renderer, SDL_FRect r, bool is_out, SDL_FColor...` — Four L-shaped corners. Pointing out: each corner's vertex is at the box corner; pointing in, it is pulled toward the centre.
- `const float vx[4] = {x0, x1, x1, x0};` — Corner vertices and the direction their arms run (away from the vertex).
- `float ex = (ax > 0.0f ? -t : t) / 2.0f;` — Extend each arm by half the thickness so the two meet squarely.
- `static void render_icon_add_reaction(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, S...` — The smiley shrinks toward the bottom-left so the + has room top-right.
- `static void render_icon_forward(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {` — A quarter arc rising from the bottom-left into a right-pointing arrow.
- `static void render_polyline(SDL_Renderer *renderer, SDL_FRect r, const SDL_FPoint *pts, int c...` — Outline through points given as fractions of `r`. Each corner gets a round dot as wide as the line so thick segments join without notches.
- `static void render_icon_plane(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {` — Outline of a paper plane with its centre fold.
- `static void render_person(SDL_Renderer *renderer, float cx, float top, float scale, float t,...` — One person: a round head and the top half of a ring for the shoulders.
- `static void render_icon_sections(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {` — Three stacked flat diamonds, like layers.
- `static void render_icon_phone(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {` — A curved handset with a pad at each end.
- `static void render_icon_star(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, bool is_f...` — Five points; outline or filled as a fan of triangles from the centre.
- `static const SDL_FPoint frame[4] = {{0.10f, 0.16f}, {0.90f, 0.16f}, {0.90f, 0.72f}, {0.10f, 0...` — Monitor frame
- `render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.72f},` — Stand base
- `render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.60f},` — Upward share arrow inside monitor
- `void ui_render_focus_ring(SDL_Renderer *renderer, UiText *text, Clay_BoundingBox box, Clay_Co...` — Part 22: the keyboard focus ring (VS Code focusBorder), drawn over the frame: 2 px just outside the element so it never hides its content.

## `render.h`
- `static inline float render_input_scroll(float caret_x, float caret_w, float box_w) {` — Draws Clay render commands with the SDL3 2D renderer. Clay works in logical points; every coordinate is multiplied by the pixel density here.
- `static inline float render_input_scroll(float caret_x, float caret_w, float box_w) {` — How far an input line is scrolled left (points) so its caret stays visible. Shared by the renderer and mouse hit testing so a click lands on the character drawn under it.
- `typedef enum {` — Payload for Clay "custom" elements: things Clay cannot express itself. Allocated from the frame arena by the components.
- `UI_CUSTOM_INPUT_LINE,` — Single-line text with a cursor and horizontal scroll.
- `UI_CUSTOM_RICH_TEXT,` — Wrapped text with color emoji and emotes (rich_view.h).
- `UI_CUSTOM_GLYPH,` — One emoji or emote filling the element.
- `UI_CUSTOM_ICON,` — A small vector icon (UiIconKind) filling the element.
- `typedef enum {` — Drawn as shapes, not font glyphs: the UI font has no reliable symbols for these and an emoji fallback would draw them in color.
- `UI_ICON_PLAY,` — Right-pointing triangle.
- `UI_ICON_PAUSE,` — Two bars.
- `UI_ICON_EXPAND,` — Four corners pointing out: open full screen.
- `UI_ICON_COLLAPSE,` — Four corners pointing in: leave full screen.
- `UI_ICON_CLOSE,` — An X.
- `UI_ICON_PLUS,` — Attach +.
- `UI_ICON_SMILE,` — Emoji smiley face.
- `UI_ICON_VIDEO,` — Video camera outline.
- `UI_ICON_MIC,` — Microphone outline.
- `UI_ICON_CODE,` — Code block chevrons < / >.
- `UI_ICON_SEND,` — Paper plane send icon.
- `UI_ICON_CHEVRON_DOWN,` — Small downward chevron v.
- `UI_ICON_ADD_REACTION,` — Smiley with a small + at its top-right.
- `UI_ICON_THREAD,` — Speech bubble with two text lines.
- `UI_ICON_FORWARD,` — Arrow curving up and to the right.
- `UI_ICON_MORE_VERTICAL,` — Three stacked dots (overflow menu).
- `UI_ICON_BELL,` — Bell outline (Activity).
- `UI_ICON_BOOKMARK,` — Bookmark ribbon outline (Later / saved).
- `UI_ICON_UNREADS,` — Bulleted list (All Unreads).
- `UI_ICON_PLANE,` — Paper plane outline (Scheduled / sent).
- `UI_ICON_SEARCH,` — Magnifying glass (Browse channels).
- `UI_ICON_PEOPLE,` — Two head-and-shoulders outlines (group DM).
- `UI_ICON_SECTIONS,` — Stacked layers (sidebar sections).
- `UI_ICON_PHONE,` — Telephone handset (audio call).
- `UI_ICON_SLIDERS,` — Three sliders (audio / camera devices).
- `UI_ICON_STAR,` — Star outline (not starred).
- `UI_ICON_STAR_FILLED,` — Solid star (starred).
- `UI_ICON_INFO,` — Circled i (details).
- `UI_ICON_DOC,` — Page with a folded corner (canvases & lists).
- `UI_ICON_PIN,` — Push pin (pinned messages).
- `UI_ICON_BELL_OFF,` — Bell with a slash (muted).
- `UI_ICON_GEAR,` — Cog (preferences).
- `UI_ICON_CHEVRON_RIGHT,` — Small right chevron > (collapsed section).
- `UI_ICON_MIC_OFF,` — Microphone with slash (muted).
- `UI_ICON_VIDEO_OFF,` — Camera with slash (video off).
- `UI_ICON_SCREEN_SHARE,` — Monitor with upward share arrow.
- `UI_ICON_RECORD,` — Concentric record ring + center dot.
- `UI_ICON_BLUR,` — Soft-focus concentric portrait/blur rings.
- `UI_ICON_CAPTIONS,` — Rounded caption box with subtitle bars.
- `UI_ICON_SHIELD,` — Shield outline (Relay-Only IP privacy).
- `UI_ICON_CLOCK,` — Clock face (profile panel: local time).
- `UI_ICON_PERSON,` — One person (profile panel: role, Edit profile).
- `UI_ICON_MAIL,` — Envelope (profile panel: email-like fields).
- `const EmoteTable *emotes;` — Textures for emote runs and glyphs.
- `const RichLayout *layout;` — NULL: draw `text` plainly (placeholder).
- `float caret_x;` — Points from the line start.
- `float caret_y;` — Points from the top of the text (Part 12 multi-line).
- `bool multiline;` — Top-aligned with vertical scroll when true.
- `size_t sel_start;` — Selected bytes of `text`; equal = none.
- `bool has_focus;` — Only the focused field draws a caret.
- `StrSlice source;` — The text laid out (selection measuring).
- `uint16_t font_id;` — FONT_ID_BODY (0) for messages; bold/small for names (Part 11).
- `size_t sel_start;` — Selected source bytes; equal = none.
- `StrSlice cluster;` — Emoji UTF-8, or the emote name.
- `int32_t emote;` — Emote table index, or -1 for an emoji.
- `bool is_text;` — Unknown name: draw `cluster` as text.
- `bool ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands,` — Draws one frame. Returns true when something could not be drawn yet (emoji waiting for the per-frame rasterization budget): draw again soon. `reduced_motion`: freeze animated emotes on frame 0 (Part 11).
- `void ui_render_focus_ring(SDL_Renderer *renderer, UiText *text, Clay_BoundingBox box, Clay_Co...` — Part 22: keyboard focus ring around a laid-out element.

## `rich_text.c`
- `typedef struct {` — A token, and after wrapping a "piece" (a token or a slice of a long word).
- `uint8_t level;` — Resolved UAX #9 bidi embedding level.
- `uint8_t base;` — Paragraph level (0 = LTR, 1 = RTL).
- `uint8_t syntax_kind;` — SyntaxTokenKind for TOK_CODE_TOKEN.
- `bool is_plain_space;` — Only U+0020: safe to draw merged with words.
- `bool joins_prev;` — Split from the previous token by bidi level (keep together when wrapping).
- `uint32_t style_flags;` — RichStyleFlags bitmask (Part 12).
- `StrSlice link_url;` — TOK_LINK only.
- `float glyph_side;` — Emoji/emote side for this layout (inline or jumbo).
- `static void *rt_grow(Arena *arena, void *old, size_t count, size_t *cap, size_t elem, size_t...` — Growable arrays in the arena (old blocks are simply abandoned)
- `static bool rt_is_name_char(char c) {` — Tokenizer
- `static size_t rt_shortcode_len(StrSlice text, size_t pos) {` — Length of a `:name:` starting at `pos` (which holds ':'), or 0.
- `static size_t rt_copy_piece(StrSlice piece, char *out, size_t cap, size_t used) {` — Appends `piece` to out when it fits; always counts it.
- `static size_t rt_shortcode_display(StrSlice text, size_t pos, const RichStyle *style, StrSlic...` — What the shortcode at `pos` displays as: an emoji (its UTF-8), a custom emote (its own `:name:` text), or nothing (returns 0: plain text).
- `while (pos < end) {` — Scan from the start of the body: which colons begin a shortcode depends on everything before them, exactly as in the layout.
- `static size_t rt_try_shortcode(const RtCtx *ctx, size_t pos, Token *out) {` — Resolves `:name:` at pos into an emoji or emote token. Returns the bytes consumed, or 0 when it is not a known shortcode (then ':' is plain text).
- `Token *last = (tokens->count > 0) ? &tokens->items[tokens->count - 1] : NULL;` — Runs of whitespace become one token.
- `static ErrCode rt_tokenize_cluster(const RtCtx *ctx, RtTokenizer *tz, size_t pos, size_t *nex...` — Handles one cluster [pos, next). Returns the position to continue from.
- `#define RT_BIDI_MAX_ITEMS     4096u` — Full UAX #9 character-level implicit bidi (Part 11)
- `static BidiType rt_bidi_strong_for_neutral(BidiType t) {` — Direction an item pulls surrounding neutrals/brackets towards (N0/N1).
- `static void rt_bidi_resolve_brackets(BidiItem *items, size_t count, BidiType e) {` — UAX #9 N0 (BD16): resolve matching paired brackets in items[0..count).
- `break;` — BD16 overflow rule: stop processing brackets.
- `for (size_t i = 1; i < pair_count; i++) {` — Sort pairs by opening bracket index (BD16).
- `for (size_t k = lo + 1; k < count && items[k].orig == BIDI_T_NSM; k++) {` — N0: NSMs immediately following a resolved bracket take its type.
- `static uint8_t rt_bidi_run_uax9(BidiItem *items, size_t count) {` — Runs UAX #9 P2/P3, W1-W7, N0-N2, I1-I2 over `items[0..count)`.
- `uint8_t base = 0;` — P2/P3: paragraph embedding level from first strong character.
- `BidiType prev = e;` — W1: NSM takes preceding type (or sos).
- `BidiType last_strong = e;` — W2: EN -> AN when previous strong type is AL.
- `for (size_t i = 0; i < count; i++) {` — W3: AL -> R.
- `for (size_t i = 1; i + 1 < count; i++) {` — W4: single ES between EN, or single CS between EN or AN.
- `for (size_t i = 0; i < count; ) {` — W5: ET sequences adjacent to EN become EN.
- `for (size_t i = 0; i < count; i++) {` — W6: remaining ES, ET, CS become ON.
- `last_strong = e;` — W7: EN -> L when previous strong type is L.
- `rt_bidi_resolve_brackets(items, count, e);` — N0: paired brackets (BD16).
- `for (size_t i = 0; i < count; ) {` — N1/N2: resolve neutral runs.
- `for (size_t i = 0; i < count; i++) {` — I1/I2: compute final embedding levels.
- `static StrSlice rt_bidi_mirror_rtl(const RtCtx *ctx, StrSlice text) {` — UAX #9 L4: mirror paired brackets in an odd-level (RTL) run into an arena display string, leaving `src_start`/`src_len` unchanged for copy/selection.
- `char *buf = arena_alloc(ctx->arena, text.len + 1u, 1);` — Every mirrored glyph in unicode_bidi_mirror has the same UTF-8 length as its partner, so `text.len` bytes always suffice.
- `size_t item_count = 0;` — Count items for this paragraph (grapheme clusters in words + 1 per non-word).
- `size_t k = 0;` — Emit tokens, splitting TOK_WORD whenever the resolved bidi level changes.
- `static float rt_space_width(const RtCtx *ctx, StrSlice text) {` — Measuring and jumbo detection
- `case TOK_EMOTE:   t->w = ctx->glyph_side * 1.125f; break;` — A little air between glyphs.
- `typedef struct {` — Wrapping
- `float x;` — Width used on the current line.
- `bool is_soft_wrap;` — The current line began with a wrap, not a newline.
- `static size_t rt_fit_prefix(const RtCtx *ctx, StrSlice word, float avail) {` — Longest prefix of `word` (in whole grapheme clusters, at least one) that fits in `avail`. Binary search over the cluster boundaries.
- `size_t lo = 0;` — bounds[lo] always fits (one cluster is forced).
- `static ErrCode rt_place_split(const RtCtx *ctx, RtWrap *wrap, const Token *word) {` — A word wider than a whole line: emit slices that each fill a line.
- `if (wrap->is_soft_wrap && wrap->x == 0.0f) {` — Spaces may hang past the edge; they are dropped after a soft wrap.
- `uint8_t base = (tokens->count > 0) ? tokens->items[0].base : 0u;` — The first line takes the first paragraph's direction.
- `uint8_t next_base = (i + 1 < tokens->count) ? tokens->items[i + 1].base : 0u;` — The new line belongs to the paragraph after the newline.
- `if (t->kind == TOK_WORD && !t->joins_prev && wrap->x > 0.0f) {` — Keep bidi-split pieces of one word together on a line when they fit.
- `static void rt_reverse(size_t *order, size_t first, size_t end) {` — Visual order and runs
- `static void rt_reorder_line(Token *pieces, size_t first, size_t end, size_t *order) {` — L1 + L2 for pieces [first, end) of one line: fills order[] with indices.
- `pieces[i - 1].level = pieces[i - 1].base;` — L1: trailing spaces.
- `static bool rt_can_merge(const RichRun *run, const Token *piece) {` — Left-to-right words and plain spaces adjacent in the source draw as one string: fewer draw calls and shaped-text cache entries.
- `return false;` — Tabs are not drawable glyphs: keep them out of text runs.
- `run->kind = RICH_RUN_SPACE;` — May still become TEXT when a word merges in.
- `out->width = ctx->max_width;` — Right-aligned lines span the box.
- `#define RT_CODE_PAD_X        10.0f` — URL safety, Markdown block & inline parser (Part 12)
- `size_t host_end = host_start;` — Extract host up to '/', '?', '#', or ':' (reject embedded whitespace/control).
- `size_t host_len = host_end - host_start;` — Must have at least one non-dot host character before any port/path.
- `if (url.ptr[host_start] == '@' || url.ptr[host_start] == ':' || url.ptr[host_start] == '.') {` — Reject empty host or userinfo '@' tricks like http://@evil.
- `for (size_t i = pos; i + 4u <= end; i++) {` — Check for any punycode label "xn--" (case-insensitive).
- `static size_t rt_scan_url(StrSlice text, size_t pos) {` — Length of a raw http(s):// URL starting at `pos` in `text`, or 0.
- `while (end > pos) {` — Trim trailing sentence punctuation.
- `static size_t rt_find_delim(StrSlice text, size_t from, size_t end, const char *delim, size_t...` — Finds closing delimiter `delim` (len 1..3) starting at `from` before `end`, skipping inline backtick spans. Returns SIZE_MAX if unmatched.
- `if (delim[0] == '_' && i + dlen < end && rt_is_word_char(text.ptr[i + dlen])) {` — For '_' delimiters, don't close inside a word like foo_bar_baz.
- `static ErrCode rt_tokenize_inline_md(const RtCtx *ctx, TokVec *tokens, size_t start, size_t end,` — Iterative single-pass inline markdown tokenizer over ctx->text[start..end).
- `struct {` — Small explicit close-stack (no recursion) supporting bold/italic/strike nesting.
- `if (sp > 0 && pos == stack[sp - 1u].close_pos) {` — Pop any active style whose closing delimiter begins here.
- `if (c == ''') {` — 1. Inline code: `...`
- `if (c == '[') {` — 2. Markdown link: [label](https://...)
- `if (c == 'h') {` — 3. Auto-detected http:// or https:// URL
- `if ((c == '@' || c == '#') && (cur_style & RICH_STYLE_INLINE_CODE) == 0u) {` — 3b. Part 20: @mentions and clickable #channel links (outside inline code).
- `t->link_url = span;` — "#channel-name"
- `if (sp < 8u && (c == '*' || c == '~' || c == '_')) {` — 4. Inline emphasis / strikethrough: ***, **, ~~, *, _
- `static ErrCode rt_layout_inline_segment(const RtCtx *ctx, size_t start, size_t end,` — Lays out one logical inline segment (paragraph/quote/list line) at (indent_x, *y_io).
- `static ErrCode rt_layout_code_block(const RtCtx *ctx, size_t code_start, size_t code_end,` — Lays out a syntax-highlighted fenced code block with header + Copy button.
- `if (ctx->style->allow_jumbo &&` — Check emoji-only jumbo fast path before block parsing (no markdown syntax).
- `StrSlice lang_tag = {0};` — 1. Fenced code block: ```lang ... ```
- `size_t q_start = 0;` — 2. Blockquote: > ...
- `size_t ul_start = 0;` — 3. Unordered list: - item / * item
- `size_t ol_num = 0, ol_len = 0, ol_start = 0;` — 4. Ordered list: 1. item
- `ErrCode err = rt_layout_inline_segment(ctx, pos, lend, RICH_STYLE_NONE, 0.0f,` — 5. Normal line
- `ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,` — Public API
- `at_end = run;` — Caret right after this run's last character.
- `const RichRun *at_end = NULL;` — Check if offset lies inside or at the end of a laid-out run.
- `uint32_t line = 0;` — Caret sits on an empty line: count preceding newlines to determine y.
- `static float rt_boundary_x(const RichRun *run, StrSlice text, size_t into, const RichStyle *s...` — Selection
- `static float rt_boundary_x(const RichRun *run, StrSlice text, size_t into, const RichStyle *s...` — Visual x of the boundary `into` bytes into a run.
- `prefix = run->w;` — Emoji, emotes and spaces are one unit.
- `static size_t rt_offset_in_text_run(const RichRun *run, StrSlice text, float x, const RichSty...` — Nearest grapheme boundary inside a text run. A run is at most one line, so a linear scan (one measurement per cluster) is cheap enough for pointer events.
- `continue;` — Another line.
- `return text.len;` — Below the last line.
- `xa = run->x;` — Units are selected whole.

## `rich_text.h`
- `typedef enum {` — Rich text layout (Part 4): turns a message body into positioned runs of plain text, color emoji and custom emotes, wrapped to a width.
- `typedef enum {` — Pure logic, no SDL: text widths come from an injected callback so the module is unit-tested with a fake font. Units are whatever the callback and the style use (the chat feed passes logical points).
- `typedef enum {` — Pipeline (see documentation/text_rendering.md): 1. Tokenize grapheme clusters into words, spaces, newlines, emoji and `:shortcode:` emotes. Grapheme clusters are never split, so ZWJ sequences, skin tones and flags survive wrapping. 2. Resolve word-level bidi levels per paragraph (a simplified UAX #9: strong words set direction, numbers follow W7, neutrals follow N1/N2). 3. Wrap greedily in logical order; a word wider than the line is split at grapheme boundaries. 4. Reorder each line visually (UAX #9 L1/L2) and assign x positions; right-to-left paragraphs are right-aligned.
- `typedef enum {` — Input must be valid UTF-8 (validated at the network/disk boundary) and should already be sanitized (unicode_sanitize), so no bidi controls remain.
- `RICH_RUN_TEXT,` — Plain or styled glyphs: draw `text`.
- `RICH_RUN_EMOJI,` — One color emoji cluster: `text` is its UTF-8.
- `RICH_RUN_EMOTE,` — A custom emote: `emote_ref` from the resolver.
- `RICH_RUN_SPACE,` — Whitespace that is not drawn (kept for caret mapping).
- `RICH_RUN_LINK,` — Clickable http:// or https:// link (Part 12).
- `RICH_RUN_CODE_TOKEN,` — Syntax-highlighted token inside a fenced code block (Part 12).
- `typedef enum {` — Markdown run style bitflags (Part 12).
- `RICH_STYLE_MENTION     = 1u << 8,` — Part 20: @user / @here / @channel highlight.
- `RICH_STYLE_CHANNEL_LINK = 1u << 9,` — Part 20: clickable #channel jump link.
- `StrSlice text;` — Glyphs / emoji cluster (may point at static data).
- `StrSlice link_url;` — RICH_RUN_LINK only: validated http(s):// target URL.
- `uint32_t style_flags;` — RichStyleFlags bitmask (Part 12).
- `uint8_t syntax_kind;` — SyntaxTokenKind for RICH_RUN_CODE_TOKEN.
- `uint32_t emote_ref;` — RICH_RUN_EMOTE only.
- `uint32_t src_start;` — Source byte range this run came from.
- `float x;` — Box relative to the layout origin.
- `float y;` — Top of the line.
- `float line_h;` — Height of the line the run sits on.
- `float glyph_h;` — Emoji/emote side, or 0 for text.
- `bool is_rtl;` — Odd bidi level: glyphs read right to left.
- `typedef struct {` — Block-level decoration box (fenced code card or blockquote bar), allocated in the same frame arena as RichLayout.runs (Part 12).
- `float copy_x;` — Hit box for one-click "Copy" button (code blocks only).
- `uint32_t code_start;` — Byte offset of inner code text in source message.
- `uint32_t code_len;` — Byte length of inner code text.
- `StrSlice lang_label;` — Canonical language label (e.g. "c", "py", "text").
- `bool is_quote;` — True = blockquote left accent bar; false = fenced code block.
- `RichRun *runs;` — Visual order, line by line.
- `RichBlock *blocks;` — Block backgrounds (code blocks, quotes).
- `float width;` — Widest line (max_width if any line is right-aligned).
- `bool is_jumbo;` — Only emoji: drawn large.
- `typedef float (*RichMeasureFn)(const void *userdata, StrSlice text);` — Width of `text` in the layout's units (the body font).
- `typedef bool (*RichEmoteFn)(const void *userdata, StrSlice name, uint32_t *out_ref);` — Maps a custom emote name (without colons) to a renderer reference.
- `RichEmoteFn resolve_emote;` — May be NULL (no custom emotes).
- `const void *userdata;` — Passed back to the callbacks, read only.
- `float line_height;` — Height of one text line.
- `float emoji_size;` — Inline emoji/emote side (about the line height).
- `float jumbo_size;` — Side for emoji-only messages.
- `bool resolve_shortcodes;` — Substitute `:name:` (off for the composer).
- `bool parse_markdown;` — Part 12: markdown, code blocks, and clickable URLs.
- `#define RICH_NO_WRAP 1.0e9f` — max_width for text that never wraps (the composer line).
- `#define RICH_JUMBO_MAX_EMOJI 27u` — Messages with more emoji than this are drawn at the inline size.
- `#define RICH_MAX_SHORTCODE 32u` — Shortcode names, as in emoji_name_is_valid: [a-z0-9_+-]{1,32}.
- `ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,` — Lays out `text` wrapped at `max_width` (use a huge value for one line). Every allocation comes from `arena`; the result points into `text`, the static emoji table and the arena, so it lives as long as all three.
- `float rich_text_caret_x(const RichLayout *layout, StrSlice text, size_t offset, const RichSty...` — X position of a caret at source byte offset `offset` (a grapheme boundary) in a laid-out single line. Needs the same style.
- `void rich_text_caret_pos(const RichLayout *layout, StrSlice text, size_t offset, const RichSt...` — (x, y) position of a caret in a possibly multi-line laid-out text (composer).
- `const RichRun *rich_text_link_at(const RichLayout *layout, float x, float y);` — --- Links, code blocks & URL safety (Part 12) -----------------------------
- `const RichRun *rich_text_link_at(const RichLayout *layout, float x, float y);` — Returns the RICH_RUN_LINK at (x, y) relative to the layout origin, or NULL.
- `const RichBlock *rich_text_code_copy_at(const RichLayout *layout, float x, float y);` — Returns the fenced code RichBlock whose Copy button contains (x, y), or NULL.
- `bool rich_text_first_url(StrSlice text, StrSlice *out_url);` — First http:// or https:// URL found in `text` (for opt-in link unfurling).
- `bool rich_url_is_safe_scheme(StrSlice url);` — True only for well-formed http:// or https:// URLs with a non-empty host.
- `bool rich_url_is_idn_or_punycode(StrSlice url);` — True if the URL host contains non-ASCII or punycode (`xn--`) labels (IDN/homograph alert).
- `size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const R...` — --- Text selection (the feed) ---------------------------------------------
- `size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const R...` — Source byte offset (always a grapheme boundary) nearest to the point (x, y), relative to the layout origin. Above the first line gives 0, below the last gives text.len; left or right of a line snaps to its nearest run. Emoji and emotes are never split: their left half maps to the offset before them, the right half to the offset after.
- `bool rich_text_run_span(const RichRun *run, StrSlice text, size_t sel_start, size_t sel_end,` — Horizontal span [*out_x0, *out_x1) that the source range [sel_start, sel_end) covers within one run (right-to-left runs are mirrored). False when the run holds none of it.
- `size_t rich_text_copy_plain(StrSlice text, size_t start, size_t end, const RichStyle *style,...` — The text a reader sees in [start, end) of a message body: `:shortcode:`s that render as emoji become the emoji (custom emotes keep their `:name:`). A shortcode overlapping the range is copied whole, as it is highlighted whole. `style` must be the one the body was laid out with (its emote resolver decides which `:name:`s are consumed). Writes at most `cap` bytes (no terminator) when `out` is non-NULL; returns the bytes needed, so call once with NULL to size the buffer.

## `rich_view.c`
- `static UiText *g_text = NULL;` — UI thread only: the layout pass runs on it, once per frame.
- `CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,` — Out of frame memory: plain text still shows the message.
- `custom->data.glyph.cluster = name;` — Drawn as plain text.

## `rich_view.h`
- `#define RICH_VIEW_JUMBO_PT 34.0f` — Glue between rich_text (pure layout), Clay and the renderer (Part 4).
- `#define RICH_VIEW_JUMBO_PT 34.0f` — Clay cannot place color emoji or custom emotes inside its own text elements, so message bodies, the composer line, reaction chips and picker cells are laid out here and emitted as fixed-size Clay "custom" elements (UiCustom, render.h) that the renderer draws run by run.
- `#define RICH_VIEW_JUMBO_PT 34.0f` — Inline emoji/emote side relative to the body line height, and the side of emoji in "jumbo" (emoji-only) messages, in points.
- `void rich_view_begin_frame(UiText *text);` — The fonts used for measuring. Set once per frame by ui_build_layout.
- `RichStyle rich_view_style(const AppState *state, bool is_message);` — Style for message bodies (`:shortcode:` resolved, jumbo allowed) or for the composer (typed text shown as is, emoji in color).
- `const RichLayout *rich_view_layout(const AppState *state, StrSlice text, float max_width, boo...` — Lays out `text` (NULL on failure: callers fall back to plain Clay text).
- `void rich_view_body(const AppState *state, Clay_ElementId id, StrSlice text, float max_width,...` — Emits a message body wrapped at max_width (points) as element `id`, with source bytes [sel_start, sel_end) highlighted (equal: no selection).
- `void rich_view_inline(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color,` — Single-line UI label (user name, channel name, status) that automatically uses the color emoji atlas path when `text` contains emoji clusters, and falls back to fast plain CLAY_TEXT for ASCII/non-emoji strings (Part 11).
- `void rich_view_glyph(const AppState *state, StrSlice name, float side, Arena *frame);` — One emoji or custom emote in a side x side box. `name` is a shortcode or emote name; unknown names draw as text.
- `void rich_view_glyph_item(const AppState *state, bool is_custom, uint32_t index, float side,...` — The same for a standard emoji by table index or a custom emote by index.

## `selection.c`
- `size_t total = 0;` — First pass: size. Bodies are capped and the window holds at most MW_CAPACITY messages, and an emoji is at most a few times longer than its shortcode, so the total cannot overflow size_t.
- `total += rich_text_copy_plain(body, a, b, style, NULL, 0) + 1u;` — Plus '\n' or NUL.

## `selection.h`
- `typedef struct {` — Text selection in the chat feed. Pure logic (no SDL), unit tested.
- `typedef struct {` — A position is (message id, byte offset into the displayed body), so a selection survives scrolling, paging and window trims: messages that leave the window simply stop contributing. The anchor is where the drag started, the focus where it is now; either may come first.
- `uint32_t offset;` — Grapheme boundary in the body.
- `bool is_active;` — Something was clicked in the feed.
- `bool is_dragging;` — The mouse button is still down.
- `void selection_begin(FeedSelection *sel, uint64_t message_id, uint32_t start, uint32_t end);` — Starts a selection of [start, end) in one message (a click selects nothing, a double click a word, a triple click the message).
- `bool selection_range(const FeedSelection *sel, uint64_t id, size_t len, size_t *out_start, si...` — The selected bytes of message `id` whose body is `len` bytes long.
- `void selection_word_bounds(StrSlice text, size_t offset, size_t *out_start, size_t *out_end);` — The word around `offset`: the run of non-whitespace grapheme clusters containing it (or the whitespace run, when clicked between words).
- `ErrCode selection_copy_text(const FeedSelection *sel, const MessageWindow *window, const Rich...` — The selected text of the loaded messages as the reader sees it (emoji shortcodes become emoji; see rich_text_copy_plain), one message per line. `style` is the one message bodies are laid out with. Heap allocated, NUL-terminated (free() it). ERR_NOT_FOUND when nothing is selected.

## `sidebar_sections.c`
- **File overview:** Part 16: the personal sidebar layout (see sidebar_sections.h).
- `ErrCode sidebar_section_create(SidebarLayout *layout, StrSlice name, uint32_t *out_id) {` — Sections
- `return ERR_OK;` — Already at the edge.
- `static int32_t sidebar_assignment_index(const SidebarLayout *layout, uint64_t channel_id) {` — Assignments and stars
- `bool target_starred = sidebar_is_starred(layout, target_id);` — Move dragged channel into target's section (or starred state).
- `uint32_t pos = layout->custom_order_count;` — Ensure target_id is in custom_order.
- `static uint8_t sidebar_flags(const SidebarLayout *layout) {` — Codec
- `static SidebarLayout scratch;` — UI thread only; large enough to keep off the stack.
- `static char sidebar_lower(char c) {` — View
- `static bool sidebar_after(const SidebarLayout *layout, const SidebarChannelInfo *a, const Sid...` — Whether infos[a] sorts after infos[b].
- `view->row_count = group.first;` — Dropped: give its rows back.

## `sidebar_sections.h`
- **File overview:** Part 16: the personal sidebar layout: custom sections, starred channels, the "unreads only" filter and the sort order. It belongs to one account (all its devices) and travels as a sealed blob in SIDEBAR_SYNC, last writer wins by version (like Part 14B's Saved Items).
- `#include <stdbool.h>` — The layout only names channel ids; the view is built each frame from the directory's channels, so a channel we left simply stops showing.
- `#include <stdbool.h>` — Blob (plaintext before sealing), big-endian: u8 version (1), u8 flags (bit0 unreads only, bit1..3 collapsed: starred / channels / direct messages), u8 sort, u8 section count, sections: u64 id (fits u32), u8 collapsed, text name; u16 assignment count, assignments: u64 channel id, u64 section id; u8 starred count, u64 channel ids.
- `#include <stdbool.h>` — Pure and SDL-free.
- `#define SIDEBAR_MAX_GROUPS        (SIDEBAR_MAX_SECTIONS + 3u)` — Starred + the custom sections + Channels + Direct messages.
- `SIDEBAR_SORT_CUSTOM = 2,` — Part 20: drag-and-drop channel order.
- `uint32_t id;` — Non-zero.
- `SidebarSection sections[SIDEBAR_MAX_SECTIONS];` — Display order.
- `ErrCode sidebar_section_delete(SidebarLayout *layout, uint32_t section_id);` — Its channels go back to their default group.
- `ErrCode sidebar_section_move(SidebarLayout *layout, uint32_t section_id, int delta);` — delta -1: up, +1: down.
- `ErrCode sidebar_assign(SidebarLayout *layout, uint64_t channel_id, uint32_t section_id);` — section_id 0: back to the default group.
- `void sidebar_forget_channel(SidebarLayout *layout, uint64_t channel_id);` — Forgets everything about a channel that is gone (left or deleted).
- `ErrCode sidebar_channel_reorder(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id);` — Part 20: drag-and-drop reorder: places dragged_id immediately before target_id in custom_order (and moves it into target_id's section).
- `ErrCode sidebar_decode(ByteSlice blob, SidebarLayout *out_layout);` — Validates everything (names, unique non-zero ids, counts); on error out_layout is untouched.
- `typedef struct {` — --- The view: built per frame from the channels we are in ---
- `StrSlice label;` — What the row shows (and alphabetical sort uses).
- `bool is_direct;` — A DM or group DM.
- `bool is_active;` — The open channel: always shown.
- `uint32_t section_id;` — SECTION only.
- `const char *title;` — Borrowed from the layout (SECTION) or static.
- `uint32_t first;` — Rows rows[first .. first + count) of the view.
- `uint32_t rows[SIDEBAR_MAX_ASSIGNMENTS];` — Indexes into the infos array.
- `void sidebar_build_view(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t...` — Starred first, then custom sections in order, then Channels and Direct messages. A starred channel shows only under Starred. Empty custom sections still show (so they can receive channels); empty default groups do not. With is_unreads_only, rows without unreads hide (the active channel never does).

## `snippet.h`
- `#define SNIPPET_MAX_TITLE_BYTES    96u` — Pure, SDL-free snippet metadata & quote/forward formatters (Part 14B).
- `ErrCode snippet_format_caption(SyntaxLang lang, uint32_t lines, StrSlice title,` — Encodes "[clack-snippet:v1:<tag>:<lines>] <title>" into `out`.
- `bool snippet_parse_caption(StrSlice body, SnippetMeta *out);` — Parses the caption prefix above. Returns false if `body` is not a snippet.
- `void snippet_make_filename(StrSlice title, SyntaxLang lang, char *out, size_t cap);` — Produces a safe attachment filename like "my_snippet.py" or "snippet.txt".
- `size_t prod_format_quote(StrSlice author, StrSlice body, char *out, size_t cap);` — Formats a Markdown quote block ("> <author> wrote:\n> line1\n> line2\n").
- `size_t prod_format_forward(StrSlice source_label, StrSlice author, StrSlice body,` — Formats an attributed forwarded message body.

## `syntax_hl.c`
- `static char hl_lower(char c) {` — Helpers (ASCII classification, case-insensitive comparison)
- `SyntaxLang syntax_hl_lang_from_tag(StrSlice tag) {` — Language identification & color mapping
- `static const char *const KW_C[] = {` — Keyword / type tables
- `static size_t hl_scan_line_end(StrSlice code, size_t pos) {` — Specialized tokenizers (DIFF, JSON, HTML, CSS)
- `while (i < code.len && (code.ptr[i] == 'u' || code.ptr[i] == 'U' ||` — Optional integer/float suffixes (u, ll, f, etc.)
- `size_t peek = end;` — Peek ahead for ':' to distinguish object keys from string values.
- `static SyntaxTokenKind hl_classify_word(SyntaxLang lang, StrSlice word, bool next_is_paren) {` — General C-like / Python / Shell / SQL tokenizer
- `if (lang != SYNTAX_LANG_SH && lang != SYNTAX_LANG_SQL &&` — PascalCase identifiers are conventionally types in C/JS/TS/Rust/Go/Py.
- `if ((has_slash_comment && c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '/') ||` — Line comments
- `if ((has_slash_comment || lang == SYNTAX_LANG_SQL) &&` — Block comments /* ... */
- `if (lang == SYNTAX_LANG_C && c == '#') {` — C preprocessor directives (#include, #define, ...)
- `if (lang == SYNTAX_LANG_SH && c == '$') {` — Shell variables ($VAR, ${VAR})
- `if (c == '"' || c == '\'' || (has_backtick_str && c == ''')) {` — Strings
- `if (hl_is_digit(c)) {` — Numbers
- `if (hl_is_alpha(c)) {` — Identifiers / keywords / types / functions
- `if (hl_is_operator_char(c)) {` — Operators & punctuation
- `if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }` — Whitespace / UTF-8 / other

## `syntax_hl.h`
- `typedef enum {` — Fast, zero-malloc single-pass syntax highlighter for fenced code blocks (Part 12). Colors map directly to the active VS Code theme's `UiSyntaxColors` (Part 11), so switching VS Code themes recolors all code blocks immediately.
- `uint32_t start;` — Byte offset into `code`.
- `uint32_t len;` — Byte length (> 0).
- `SyntaxLang syntax_hl_lang_from_tag(StrSlice tag);` — Maps a fenced code block language tag (case-insensitive, e.g. "c", "js", "ts", "py", "rs", "go", "sh", "json", "sql", "diff", "html", "css").
- `const char *syntax_hl_lang_name(SyntaxLang lang);` — Human-readable canonical label for display in code block headers.
- `size_t syntax_hl_tokenize(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap);` — Single-pass tokenizer over `code` (zero heap allocations). Emits contiguous, non-overlapping tokens covering `code` (stopping at `cap` tokens if `code` has more). Returns number of tokens written.
- `Clay_Color syntax_hl_color(SyntaxTokenKind kind, const UiTheme *theme);` — Maps a token kind to its color in `theme->syntax` (or `theme->text` for PLAIN).

## `text.c`
- `static const char *const FONT_CANDIDATES[] = {` — Tried in order when no --font is given.
- `"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",` — Noto-only Linux installs (Debian/Ubuntu, Arch, Fedora layouts).
- `static const char *const FALLBACK_CANDIDATES[] = {` — Wide-coverage font used for glyphs the primary font lacks (accents, CJK...).
- `"C:/Windows/Fonts/seguisym.ttf",` — Segoe UI Symbol: arrows, math, dingbats.
- `static const char *const MONO_CANDIDATES[] = {` — Monospace font for inline code and fenced code blocks (Part 12).
- `#define WIDTH_CACHE_SLOTS     8192u` — Direct-mapped cache of word widths (physical pixels). Keys are compared in full; longer strings are measured every time.
- `uint8_t len;` — 0 = empty slot.
- `TTF_Font *fallback;` — Opened lazily on first non-ASCII text to keep cold start < 150 ms.
- `bool open_failed;` — Part 22: lazy open failed; FONT_ID_BODY stands in.
- `const char *fallback_path;` — Static candidate path; may be NULL.
- `char path[UI_FONT_PATH_BYTES];` — Part 22: only FONT_ID_BODY opens at start; every other font is a TTF_CopyFont of it (or of the mono face) made the first time it is measured or drawn. With a variable system font each face costs about 0.8 MB of shaping tables, so faces a screen never uses cost nothing.
- `TextCache *cache;` — Shaped TTF_Text objects; must die before engine/fonts.
- `WidthSlot *widths;` — WIDTH_CACHE_SLOTS (heap).
- `float zoom;` — Logical UI text scale (Part 11: 0.75..1.50).
- `static ErrCode ui_font_open(UiFont *font, TTF_Font *base, const char *path,` — Part 22: every size and style of one face is a TTF_CopyFont of the first one opened (`base`), so the font file is opened and read once instead of once per UI font. base == NULL opens `path` itself.
- `TTF_Font *shared = NULL;` — The first font that needs the fallback opens it; the others copy it.
- `static const UiFontSpec UI_FONT_SPECS[] = {` — Every UI font but FONT_ID_MONO comes from the main face.
- `static ErrCode ui_text_open_font(UiText *text, uint16_t font_id) {` — Opens font_id now (a copy of the body face, or the mono face), at the current zoom and density. The body font is always open.
- `TTF_Font *base = (strcmp(text->mono_path, text->path) == 0) ? body : NULL;` — The monospace face is usually another file; when it is the main one, copy that too.
- `text_cache_destroy(&t->cache);` — Cached TTF_Text objects reference the engine and fonts: free them first.
- `continue;` — Not opened yet: it opens at the new size.
- `return ERR_OK;` — Resizes also report pixel-size changes; nothing to do.
- `ui_text_resize_fonts(text);` — Cached texts would re-shape themselves lazily, but at the old metrics until then; dropping them keeps measurement and drawing consistent.
- `font->open_failed = true;` — Do not retry every frame.
- `}` — Use the font's line height (not the glyph box) so every line of a given font has the same height regardless of its characters.
- `static void ui_text_draw_run(UiText *text, uint16_t font_key, TTF_Font *font, StrSlice str, C...` — One shaped string, in whatever direction HarfBuzz picks for it.
- `if (glyph_atlas_queue_ascii_text(text->atlas, font_key, font, str, fc, x, y)) {` — Fast path (Part 7): batch printable ASCII runs directly into the unified GPU glyph atlas so message headers, timestamps, bodies, and emoji submit together via minimal SDL_RenderGeometry calls.
- `glyph_atlas_flush(text->atlas);` — Fallback for complex Unicode / RTL / CJK shaping: flush the atlas first to preserve draw order, then render via cached TTF_Text.
- `TTF_DestroyText(line);` — Too long to cache (e.g. a long draft).
- `#define UI_BIDI_MAX_RUNS 32u` — Part 22: mixed-direction UI labels
- `#define UI_BIDI_MAX_RUNS 32u` — HarfBuzz shapes a whole string in one direction, so "Sign in to Clack" translated to Arabic drew "Clack" reversed. Message bodies get full UAX #9 in rich_text.c; plain labels get this two-level version: strong characters set the direction (digits count as left-to-right), neutrals between two runs of one direction join them, others take the paragraph direction (its first strong character), and a right-to-left paragraph lays its runs out from the right.
- `bool is_boundary;` — Neutrals between runs of different direction.
- `static int ui_bidi_dir(uint32_t cp) {` — -1 neutral, 0 left-to-right, 1 right-to-left.
- `static int ui_bidi_next_strong(StrSlice str, size_t pos, int fallback) {` — The direction of the next strong character at or after pos, or `fallback`.
- `static bool ui_bidi_split(StrSlice str, UiBidiRun *runs, size_t *out_count, bool *out_is_rtl) {` — Logical-order runs; false when the string is single-direction (or has more runs than this simple path handles).
- `if (count > 0 && runs[count - 1u].is_rtl == (dir == 1) && runs[count - 1u].is_boundary == is_...` — A space between "خادم" and "Clack" is its own run: inside the Arabic run, HarfBuzz would put it on that run's far edge.

## `text.h`
- `typedef struct UiText UiText;` — Font loading, measurement (for Clay) and drawing via SDL3_ttf.
- `typedef struct UiText UiText;` — Fonts are opened at (point size * pixel density) so glyphs are rasterised at native resolution; measurements are converted back to logical points.
- `ErrCode ui_text_create(SDL_Renderer *renderer, const char *font_path, float density,` — font_path may be NULL to auto-detect a system font.
- `ErrCode ui_text_set_density(UiText *text, float density);` — Re-rasterises fonts when the window moves to a display with another scale.
- `ErrCode ui_text_set_zoom(UiText *text, float zoom);` — Scales logical font sizes (Part 11 zoom, e.g. 0.75..1.50).
- `Clay_Dimensions ui_text_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *...` — Clay measure callback; userdata must be the UiText.
- `void ui_text_measure_px(UiText *text, uint16_t font_id, StrSlice str, float *out_w, float *ou...` — Width/height of a string in physical pixels.
- `void ui_text_draw_px(UiText *text, uint16_t font_id, StrSlice str, Clay_Color color, float x,...` — Draws at a physical-pixel position.
- `float ui_text_width_pt(UiText *text, uint16_t font_id, StrSlice str);` — Width of one word in logical points, through a small cache (rich text measures every word of every visible message each frame).
- `float ui_text_line_height_pt(UiText *text, uint16_t font_id);` — Line height of a font in logical points.
- `GlyphAtlas *ui_text_atlas(UiText *text);` — The color emoji atlas (owned by UiText; lives as long as the renderer).
- `TextCacheStats ui_text_cache_stats(const UiText *text);` — Hit/miss counters for the shaped-text cache (diagnostics).

## `text_cache.c`
- `uint64_t last_used;` — Value of TextCache.tick at the latest hit/insert.
- `static uint32_t text_cache_hash(uint16_t font_id, StrSlice text) {` — Non-cryptographic hash, used only to choose a set. A peer that crafts colliding strings can only cause cache misses, never wrong output, because every hit compares the full bytes.
- `static TextCacheEntry *text_cache_victim(TextCacheEntry *set, uint16_t font_id, uint32_t hash,` — Picks the slot already holding this key (so a duplicate put replaces it), else a free slot, else the least recently used one.
- `slot->last_used = ++cache->tick;` — Same object re-stored: nothing to release.

## `text_cache.h`
- `#define TEXT_CACHE_SETS          64u` — Bounded cache of shaped text objects, keyed by (font id, exact bytes).
- `#define TEXT_CACHE_SETS          64u` — Why: SDL_ttf keeps glyph bitmaps in its atlas across frames, but creating a TTF_Text re-runs shaping (HarfBuzz) and rebuilds draw sequences, with several mallocs per string, every frame. Caching the TTF_Text skips all of that for unchanged strings.
- `#define TEXT_CACHE_SETS          64u` — Layout: set-associative, TEXT_CACHE_SETS x TEXT_CACHE_WAYS slots with keys stored inline. One allocation at creation and none afterwards. Each lookup probes one set (4 slots) and compares full bytes, so hash collisions are harmless. A full set evicts its least recently used slot.
- `#define TEXT_CACHE_SETS          64u` — Values are opaque (void *) and released through the destroy callback, which keeps this module free of SDL_ttf and unit-testable.
- `#define TEXT_CACHE_MAX_KEY_BYTES 512u` — Longer strings are not cached (callers draw them uncached). One wrapped chat line is well below this.
- `void text_cache_destroy(TextCache **cache);` — Releases every cached value through the destroy callback, then frees.
- `void *text_cache_get(TextCache *cache, uint16_t font_id, StrSlice text);` — Returns the cached value or NULL. A hit marks the entry most recently used.
- `ErrCode text_cache_put(TextCache *cache, uint16_t font_id, StrSlice text, void *value);` — Stores a value for a key that is not cached yet. On ERR_OK the cache owns `value`. On failure (key too long or empty) the caller still owns it.
- `void text_cache_clear(TextCache *cache);` — Releases every value (e.g. when fonts are resized).

## `theme.c`
- `static const UiTheme UI_THEME_PRESETS[] = {` — Curated VS Code theme presets. Every palette is tuned for readable contrast across workbench surfaces, active rows, primary buttons, and syntax tokens.
- `{` — 0. VS Code Dark+ (Default)
- `{` — 1. VS Code Light+
- `{` — 2. One Dark Pro
- `{` — 3. Monokai
- `{` — 4. Dracula
- `{` — 5. Solarized Dark
- `{` — 6. Solarized Light
- `{` — 7. GitHub Dark
- `{` — 8. GitHub Light
- `{` — 9. Tokyo Night
- `{` — 10. High Contrast Dark
- `{` — 11. High Contrast Light

## `theme.h`
- `#define UI_THEME_ID_MAX     64u` — All sizes are in logical points; the renderer scales them by the window's pixel density so text stays crisp on HiDPI displays.
- `#define UI_THEME_ID_MAX     64u` — Part 11: runtime VS Code-compatible theme engine. Built-in presets mirror VS Code themes (Dark+, Light+, One Dark Pro, Monokai, Dracula, Solarized, GitHub, Tokyo Night, High Contrast), and custom VS Code `*-color-theme.json` files can be imported at runtime (ui/theme_json.h).
- `typedef struct {` — Syntax palette mapped from VS Code `tokenColors` scopes; used in Settings theme previews and Part 12 syntax-highlighted code blocks.
- `Clay_Color bg;` — Workbench & chat surfaces.
- `Clay_Color text;` — Text & accents.
- `Clay_Color status_ok;` — Status, badges & controls.
- `const UiTheme *ui_theme_active(void);` — Active runtime theme (UI thread). Defaults to VS Code Dark+.
- `size_t ui_theme_preset_count(void);` — Built-in VS Code theme presets.
- `Clay_Color ui_theme_contrast_text(Clay_Color bg);` — Returns bright white or near-black text for legible contrast on `bg`.
- `float ui_theme_luminance(Clay_Color c);` — Perceived luminance in 0..255 (BT.601).
- `#define THEME_BG                (ui_theme_active()->bg)` — --- Active Theme Color Accessors ---
- `#define THEME_PAD_S         6` — --- Spacing ---
- `#define THEME_MEMBERS_WIDTH THEME_SIDEBAR_WIDTH` — Both side panels look alike.
- `typedef enum {` — --- Fonts (ids index UiText's font table) ---
- `FONT_ID_TITLE = 3,` — Bold, large: the welcome screen's headline.
- `FONT_ID_HEADING = 4,` — Bold: the welcome screen's form title.
- `FONT_ID_SMALL_BOLD = 5,` — Bold at FONT_SIZE_SMALL: buttons, badges, card headings.
- `FONT_ID_ITALIC = 6,` — Part 12: italic body text.
- `FONT_ID_BOLD_ITALIC = 7,` — Part 12: bold italic body text.
- `FONT_ID_MONO = 8,` — Part 12: monospace inline code and fenced code blocks.

## `theme_json.c`
- `static int hex_nibble(char c) {` — Color utilities
- `ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]) {` — Safe ID sanitization
- `typedef struct {` — Bounded JSONC scanner
- `if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '/') {` — Line comment: // ...
- `if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '*') {` — Block comment: /* ... */
- `static bool json_parse_string(JsonScanner *s, char *out, size_t cap, size_t *out_len) {` — Parses a JSON string into `out` (truncated cleanly at cap - 1 if longer, while still validating the rest of the string literal).
- `return false;` — Unescaped control character.
- `if (cp < 0xD800u || cp > 0xDFFFu) {` — Encode valid BMP scalar values (skip lone surrogates safely).
- `s->pos++;` — '['
- `s->pos++;` — '{'
- `enum {` — VS Code color & tokenColors mapping
- `c.a = 170.0f;` — Ensure highlight stays translucent behind text.
- `while (scope.len > 0 && (scope.ptr[0] == ' ' || scope.ptr[0] == '\t')) {` — Trim leading/trailing whitespace around comma-separated TextMate scopes.
- `static size_t theme_json_copy_scope(char *slot, size_t cap, const char *scope) {` — Returns 1 if `scope` fit in the slot, 0 if it was too long to keep (a truncated scope name would match the wrong tokens).
- `out->is_light = ui_theme_luminance(out->bg) > 140.0f;` — Derive sensible fallbacks when primary surfaces were customized without specifying secondary keys.
- `if (s.len >= 3 && (uint8_t)s.src[0] == 0xEFu && (uint8_t)s.src[1] == 0xBBu &&` — Skip optional UTF-8 BOM.

## `theme_json.h`
- `#define THEME_JSON_MAX_BYTES (512u * 1024u)` — VS Code `*-color-theme.json` (JSONC) importer (Part 11).
- `#define THEME_JSON_MAX_BYTES (512u * 1024u)` — Accepts standard VS Code theme files including `//` line comments, `/* ... */` block comments, and trailing commas. Enforces hard size and nesting caps so untrusted theme files cannot exhaust memory or stack.
- `bool theme_json_parse_hex_color(StrSlice hex, Clay_Color *out_color);` — Parses #RGB, #RGBA, #RRGGBB, or #RRGGBBAA into a Clay_Color (0..255).
- `ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]);` — Produces a safe filename/id stem containing only [a-z0-9_-].
- `ErrCode theme_json_parse(StrSlice json, StrSlice fallback_id, UiTheme *out_theme);` — Parses a VS Code color theme JSONC document into `out_theme`. `fallback_id` is used for `out_theme->id` (and name if JSON omits "name").
- `ErrCode theme_json_load_file(const char *path, StrSlice fallback_id, UiTheme *out_theme);` — Loads and parses a VS Code color theme JSONC file from disk (<= 512 KiB).

## `typing.c`
- `for (uint32_t i = index + 1u; i < table->count; i++) {` — Keep arrival order (the line lists people oldest first).
- `static size_t typing_utf8_floor(const char *text, size_t len) {` — Length of `text[0..len)` without a trailing incomplete UTF-8 sequence.

## `typing.h`
- `#define TYPING_MAX_ENTRIES      32u` — Typing indicators (Part 14A). Pure and SDL-free: callers pass a monotonic clock. The table is fixed-size (no allocation) and only ever holds peers the hub said are typing; entries expire on their own, or as soon as that person's message arrives.
- `#define TYPING_MAX_ENTRIES      32u` — Idle cost: typing_next_deadline() is -1 when the table is empty, so the main loop keeps blocking with no timeout (0% CPU) unless someone types.
- `int64_t last_sent_ms;` — Our own throttle: when we last told the hub we are typing, and where.
- `void typing_on_peer(TypingTable *table, uint64_t channel_id, uint64_t user_id, int64_t now_ms);` — Someone (not us) is typing: (re)starts their TYPING_EXPIRE_MS timer. When full, the entry closest to expiry is replaced.
- `bool typing_on_message(TypingTable *table, uint64_t channel_id, uint64_t user_id);` — Their message arrived (or they left): stop showing them at once. True when an entry was removed.
- `bool typing_expire(TypingTable *table, int64_t now_ms);` — Drops expired entries. True when anything changed (redraw).
- `int64_t typing_next_deadline(const TypingTable *table);` — Earliest expiry, or -1 when nothing is shown.
- `uint32_t typing_users_in(const TypingTable *table, uint64_t channel_id, uint64_t *out_user_id...` — Who is typing in a channel, oldest first. Returns how many were written.
- `bool typing_should_send(TypingTable *table, uint64_t channel_id, int64_t now_ms);` — Our keystroke in `channel_id`: true when a TYPING packet should go out now (at most one per TYPING_SEND_INTERVAL_MS per channel). Records the send.
- `void typing_on_own_send(TypingTable *table);` — We sent our message: the next keystroke may announce typing again at once.
- `size_t typing_format_line(const char *const *names, uint32_t name_count, char *out, size_t cap);` — "Alice is typing…", "Alice and Bob are typing…", "Alice, Bob and Carol are typing…", "Several people are typing…". Empty string for zero names. Always NUL-terminates (truncating on a UTF-8 boundary). Returns the length.

## `unread.c`
- `if (window->has_older && first_id != 0 && watermark + 1u < first_id) {` — The first unread message was not loaded: a divider here would lie.
- `size_t start = (current < count) ? current : (is_forward ? count - 1u : 0u);` — Start just past the open channel; with none open, at the near end.

## `unread.h`
- `#define UNREAD_NO_DIVIDER SIZE_MAX` — Unread bookkeeping (Part 14A): the "New messages" divider, "Mark unread from here" and cycling through unread channels. Pure and SDL-free.
- `size_t unread_divider_index(const MessageWindow *window, uint64_t watermark, uint64_t self_us...` — Window row the red "New messages" divider sits above: the first confirmed message newer than `watermark` (the last read id when the channel was opened) written by someone else. UNREAD_NO_DIVIDER when there is none, or when the first unread message lies above the loaded slice (has_older and the watermark is older than the first loaded row).
- `uint64_t unread_cursor_for_mark_unread(uint64_t message_id);` — The read cursor that makes `message_id` the first unread message. Message ids are hub-global and strictly increasing, so "everything before it" is id - 1. 0 for id 0.
- `size_t unread_next_channel(const uint32_t *unread_counts, size_t count, size_t current, bool...` — Next channel (cyclic, skipping `current`) whose unread count is non-zero, walking forward or backward. `current` may be SIZE_MAX (no channel open). Returns SIZE_MAX when no other channel has unread messages.
- `bool unread_divider_is_above(size_t divider_index, size_t first_visible);` — True when the divider row is above the visible rows [first_visible, ...): the user has scrolled past it, so the "Jump to first unread" pill shows.

## `view.c`
- `static StrSlice ui_group_dm_title(const AppState *state, const DirChannel *channel, Arena *fr...` — Part 16: a group DM is named by its other members ("ana, bo, cy").
- `break;` — Long lists are cut at the buffer's end (NUL kept by snprintf).
- `channel_bookmarks_bar_layout(state, frame);` — Part 16.
- `account_activity_view(state, frame);` — Part 15.
- `pins_panel_layout(state, frame);` — Part 14A.
- `profile_panel_layout(state, frame);` — Someone's profile. First in the right pane, so it shows over an open thread without closing it.
- `static void ui_panes(const AppState *state, Arena *frame) {` — Part 22: a right-to-left language mirrors the pane order (Clay lays out left to right only), so the channel list sits on the reading edge.
- `activity_bar_layout(state, frame);` — Part 13: one tile per workspace.
- `chat_feed_forget_layout();` — Signed out: the welcome screen alone. The chat panes are not built at all, so nothing of the local cache shows.
- `Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame) {` — Three panes (Slack-style): channels | chat | members, plus any modal.
- `static bool ui_id_is(Clay_ElementId id, const char *label) {` — Hit testing
- `return id.baseId == Clay_GetElementId(clay_str(str_from_cstr(label))).baseId;` — baseId is the hash of the label alone, before any CLAY_IDI index.
- `static UiHit ui_hit_classify_emoji(Clay_ElementId id) {` — Part 4 elements: picker, reactions, autocomplete.
- `static UiHit ui_hit_classify_viewer(Clay_ElementId id) {` — The full-window media viewer.
- `static UiHit ui_hit_classify_profile(Clay_ElementId id) {` — Part 5 elements: dialog fields, sign-in and profile buttons.
- `static UiHit ui_hit_classify_group(Clay_ElementId id) {` — Part 10: search and channel membership.
- `static UiHit ui_hit_classify_productivity(Clay_ElementId id) {` — Part 14A: pins, unreads and permalinks.
- `hit.kind = UI_HIT_MSG_REPORT;` — Part 21.
- `hit.kind = UI_HIT_ACCOUNT_ACTION;` — Part 15: index carries action + param.
- `hit.kind = UI_HIT_CHANNEL_ACTION;` — Part 16: index carries action + param.
- `hit.kind = UI_HIT_ADMIN_ACTION;` — Part 21: index carries action + param.
- `static float ui_hit_fraction(Clay_ElementId id, float x) {` — Where along an element's width the pointer is, 0..1.
- `static int ui_hit_priority(UiHitKind kind) {` — Higher wins: a button inside the modal panel beats the panel, which beats the backdrop behind it. The viewer sits above everything, so all of its parts outrank everything else: nothing behind it can be clicked.
- `case UI_HIT_SEND_LATER_PRESET: return 4;` — Inside floating popover / box.
- `UiHit ui_hit_for_element(Clay_ElementId id) {` — Part 22 (ui/a11y.c): what a keyboard or screen-reader press of an element does. Only kinds a pointer could press count as actions.
- `(void)y;` — Clay already resolved the pointer; only scrub bars need x.

## `view.h`
- `Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame);` — Builds the whole Clay layout for one frame: channel sidebar, chat pane (header, virtualized feed, composer), member list and any modal. Reads AppState only; every temporary string is allocated from `frame`. `text` measures rich text (message bodies with emoji) during layout.
- `UiHit ui_hit_test(float x, float y);` — What the pointer is over in the most recent layout (call after Clay_SetPointerState with the click position).
- `bool ui_feed_is_at_bottom(void);` — --- Chat feed scrolling (operate on the most recent layout) ---
- `void ui_feed_scroll_by(float dy);` — Moves the feed by dy points (positive = towards older messages).
- `FeedAnchor ui_feed_capture_anchor(const AppState *state, Arena *frame);` — The first visible message and its offset from the viewport top.
- `void ui_feed_restore_anchor(const AppState *state, FeedAnchor anchor, Arena *frame);` — Scrolls so the anchor message is back where it was.
- `typedef struct {` — --- Text selection in the feed (most recent layout) ---
- `uint32_t offset;` — Byte offset into the displayed body.
- `FeedTextHit ui_feed_text_hit(const AppState *state, float x, float y, bool should_clamp, Aren...` — The message text position under (x, y). should_clamp: points outside the feed snap to the nearest drawn row (dragging past an edge).
- `bool ui_feed_pointer_over_text(void);` — True when the pointer is over message text (I-beam cursor).
- `bool ui_feed_rich_click(const AppState *state, float x, float y, Arena *frame, StrSlice *out_...` — Checks if a click in the feed landed on a clickable link or a code block's Copy button (Part 12).
- `bool ui_input_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame,` — The byte offset in the focused text field (the dialog's when one is open, else the composer's) under (x, y). Without should_clamp, false when the point is outside the field; with it, x is clamped to the text (dragging).
- `bool ui_feed_bounds(float *out_top, float *out_bottom);` — Top and bottom of the feed viewport, in points.
- `FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame);` — Row heights of the last layout, for app_feed_after_layout.
- `StrSlice ui_channel_title(const AppState *state, const DirChannel *channel, Arena *frame);` — What to call a conversation: "#general" for a channel, the peer's name for direct messages ("Alice (you)" for notes to self). Frame-allocated.
- `const DirUser *ui_dm_peer(const AppState *state, const DirChannel *channel);` — The other person of a direct-message channel (NULL for a #channel or an unknown user).
- `CLACK_PRINTF(2, 3)` — printf into the frame arena. Returns an empty slice on failure.

## `virtual_list.c`
- `float virtual_list_offset_of(const float *heights, size_t count, size_t index) {` — The window holds at most ~1000 rows, so linear prefix sums each frame cost microseconds; no index structure is needed.
- `while (i < count && top + heights[i] <= view_top) {` — Skip rows that end above the visible band.
- `while (i < count && top < view_bottom) {` — Take rows that start inside the visible band.

## `virtual_list.h`
- `typedef struct {` — Virtualized scrolling math for a vertical list of variable-height rows. Pure functions over an array of row heights, unit tested.
- `typedef struct {` — Only rows in [first, end) are laid out; spacers of top_pad and bottom_pad stand in for everything else, so the scroll container keeps the full content height while layout cost depends only on the viewport.
- `size_t first;` — First row to lay out.
- `size_t end;` — One past the last row to lay out.
- `float top_pad;` — Height of rows [0, first).
- `float bottom_pad;` — Height of rows [end, count).
- `float total;` — Height of all rows.
- `VirtualRange virtual_list_range(const float *heights, size_t count, float scroll, float viewp...` — scroll: distance from the content top to the viewport top (>= 0). overscan: extra pixels laid out above and below to hide pop-in.
- `float virtual_list_offset_of(const float *heights, size_t count, size_t index);` — Top offset of row `index` (index == count gives the total height).
- `size_t virtual_list_index_at(const float *heights, size_t count, float offset, float *out_row...` — Row containing content offset `offset` (clamped), and that row's top.

## `workspace.c`
- `static StrSlice ws_next_line(StrSlice *rest) {` — Small parsers
- `static StrSlice ws_next_token(StrSlice *rest) {` — The next space-separated token (exactly one space between tokens).
- `value = value * 10u + (uint64_t)(text.ptr[i] - '0');` — 19 digits cannot overflow.
- `bool workspace_entry_is_valid(const WorkspaceEntry *e) {` — Entries
- `StrSlice name = rest;` — The remainder: workspace names may hold spaces.
- `return false;` — Every field is present: "-" or the full identity.
- `int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const...` — List
- `return -1;` — Not known yet: nothing to compare.
- `return false;` — Invalid, duplicate, or too many.
- `return ERR_INVALID_ARG;` — Checked before reading.
- `static char buf[WORKSPACE_FILE_MAX_BYTES];` — UI thread only.
- `static char contents[WORKSPACE_FILE_MAX_BYTES];` — UI thread only.
- `bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDEN...` — Identity and tiles
- `static size_t ws_take_initials(const char *text, char out[8]) {` — Up to two initials: the first alphanumeric of each of the first two words.
- `at_word_start = true;` — Any separator (or a non-ASCII letter) starts a word.
- `bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite) {` — Invite links
- `is_ok = str_equals(query, str_from_cstr("tls=1")) || str_equals(query, str_from_cstr("tls=0"));` — The only option: tls=1 (or tls=0). Anything else is not our link.

## `workspace.h`
- `#define WORKSPACE_MAX              9u` — Part 13: the workspaces a client window keeps open (pure logic: no SDL window, no network). Persisted as "workspaces" in the user data directory:
- `#define WORKSPACE_MAX              9u` — clack-workspaces v1 alice chat.example.org:7200 1 42 0123abcd...(32 hex) Acme Corp alice [::1]:7300 0 0 -
- `#define WORKSPACE_MAX              9u` — i.e. user, endpoint, TLS flag, user id (0 = not signed in yet), the hub's identity fingerprint (32 hex, '-' = not seen yet) and the workspace name. No password, token, key or invite code is ever written here: secrets stay in the OS keychain under each account's own namespace.
- `#define WORKSPACE_MAX              9u` — Partitioning: one workspace is one (hub identity, user id). Two entries may never name the same pair, so no two sessions can share a database, keychain item, media cache or search index.
- `uint64_t user_id;` — 0 until the first WELCOME.
- `char identity_hex[WORKSPACE_IDENTITY_HEX + 1];` — "" until the hub is pinned.
- `char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];` — From WORKSPACE_INFO; may be "".
- `typedef struct {` — A clack://invite/<host:port | [v6]:port>/<CODE>[?tls=1] link. The code is SECRET until used: callers wipe this struct when done.
- `char code[RESET_CODE_CHARS + 1];` — Canonical (normalized) form.
- `bool workspace_list_parse(StrSlice contents, WorkspaceList *out_list);` — --- File ------------------------------------------------------------------- Strict: the magic line, then 0..WORKSPACE_MAX valid entries (each checked like command-line input), no duplicates.
- `ErrCode workspace_list_load(const char *path, WorkspaceList *out_list);` — ERR_NOT_FOUND when there is no file. Never reads more than the cap.
- `ErrCode workspace_list_save(const char *path, const WorkspaceList *list);` — Temporary file + rename.
- `int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const...` — --- Membership --------------------------------------------------------------- Index of the entry for (user, host, port), or -1.
- `int32_t workspace_list_find_identity(const WorkspaceList *list, const char *identity_hex, uin...` — Index of the entry signed in as user_id on the hub with this identity, or -1.
- `ErrCode workspace_list_upsert(WorkspaceList *list, const WorkspaceEntry *entry, uint32_t *out...` — Adds or updates `entry` (matched by endpoint and user). ERR_ALREADY_EXISTS when another entry already is this (identity, user id): the same account reached through a second address. ERR_LIMIT_REACHED when full.
- `bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDEN...` — "ab12 cd34 ..." (auth_identity_fingerprint) -> 32 lowercase hex digits.
- `void workspace_initials(const char *name, const char *fallback, char out[8]);` — One or two capital letters for a tile: initials of the first two words of `name` (ASCII letters/digits), else of `fallback` (a host). Never empty.
- `bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite);` — --- Invite links ------------------------------------------------------------

