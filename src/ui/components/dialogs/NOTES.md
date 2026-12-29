# `src/ui/components/dialogs/` Notes

Dialogs and full-window screens.

## `admin_console.c`
- `ac_*` helpers — Shared with the Apps & Integrations tab through `admin_internal.h`.
- `static void ac_text(StrSlice text, uint16_t font, Clay_Color color) {` — Panels use icon + label rows and quiet text actions; filled buttons are kept for the actions that change something (CLAUDE.md, UI controls).
- `static void ac_text(StrSlice text, uint16_t font, Clay_Color color) {` — Small building blocks
- `static void ac_control(AdminAction action, uint32_t param, StrSlice label, bool is_filled, bo...` — A control: filled when it changes something, quiet text otherwise.
- `static void ac_row_begin_end(AdminAction action, uint32_t param, bool is_selected, StrSlice t...` — A selectable list row: the whole row is the control.
- `static const char *ac_role_name(ProtoRole role) {` — Users
- `static const DirChannel *ac_known_channel(const AppState *state, uint64_t id) {` — Channels
- `static const char *ac_registration_name(ProtoRegistration mode) {` — Invites, emotes
- `static void ac_storage_stats(const AppState *state, Arena *frame) {` — Storage
- `static const char *ac_reason_name(ProtoReportReason reason) {` — Moderation
- `#define AC_AUDIT_AUTHZ_DENIED 24u` — Audit
- `#define AC_AUDIT_AUTHZ_DENIED 24u` — AUDIT_AUTHZ_DENIED.
- `static const char *const AC_AUDIT_NAMES[] = {` — Wire values of AuditAction (server/enterprise/audit_log.h); index = value - 1.
- `static const char *ac_group_name(const AppState *state, uint64_t group_id) {` — Compliance
- `static void ac_health(const AppState *state, Arena *frame) {` — Server Health tab: surfaces hub status, uptime, RSS, online users, storage/WAL/backup state, TLS certificate expiry warning (<14d / expired), and federation peer status using quiet text rows and a quiet Refresh link.
- `typedef struct {` — Layout
- `static StrSlice ac_badge_text(const AppState *state) {` — Shield badge

## `admin_console.h`
- `#define ADMIN_ACTION_ID   "AdminAction"` — Part 21: the in-app Admin Console (MODAL_ADMIN), the Report Message dialog (MODAL_REPORT) and the compliance shield badge.
- `#define ADMIN_ACTION_ID   "AdminAction"` — Every control is CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(...)).
- `void admin_modal_body(const AppState *state, Arena *frame);` — Bodies inside modals.c's panel; they draw their own fields.
- `void admin_compliance_badge(const AppState *state, Arena *frame);` — A permanent badge for every channel header while the workspace can recover content (legal hold / EKM), or its policy did not verify.

## `channel_views.c`
- `#define CV_LIST_MAX_SHOWN 200u` — Rows drawn per frame (the rest scroll past a filter).
- `static void cv_text(StrSlice text, uint16_t font, Clay_Color color) {` — Small building blocks
- `#define CV_ROW CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})` — A horizontal row of controls.
- `static bool cv_matches(const char *haystack, StrSlice needle) {` — Browser
- `return a->member_count < b->member_count;` — Most members first.
- `return a->id < b->id;` — Highest (newest) id first.
- `static void cv_details_sections(const AppState *state, const DirChannel *channel, Arena *fram...` — Details
- `static void cv_new_group_dm(const AppState *state, Arena *frame) {` — Group DMs, conversion, guests
- `static void cv_sections(const AppState *state, Arena *frame) {` — Sidebar sections; shows `"Sort: A-Z"`, `"Sort: recent"`, or `"Sort: custom"` via `cv_sort_label`.
- `static void cv_bookmark_add(const AppState *state, Arena *frame) {` — Bookmarks bar
- `static void cv_docs(const AppState *state, Arena *frame) {` — Documents
- `static void cv_checklist_row(const CanvasBlock *item, uint32_t index, bool is_read_only, Arena *frame) {` — One clickable checklist item under the canvas editor. In an archived channel it has no element id, so it neither highlights nor takes clicks.
- `static const char *cv_column_type_label(ListColumnType type) {` — Lists
- `static void cv_body(const AppState *state, Arena *frame) {` — Dispatch
- `CLAY({.id = CLAY_ID("ChannelModalScroll"),` — Long views (lists, browser) scroll inside the dialog.

## `channel_views.h`
- `#define CHANNEL_ACTION_ID "ChanAction"` — Part 16 screens: the channel browser, channel details, group DMs, guest invites, sidebar sections, the bookmarks bar and the channel's canvases and lists.
- `#define CHANNEL_ACTION_ID "ChanAction"` — Every button is CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(...)).
- `void channel_modal_body(const AppState *state, Arena *frame);` — Body of MODAL_CHANNELS (inside modals.c's panel): draws its own fields.
- `void channel_header_part16_buttons(const AppState *state, const DirChannel *channel, Arena *f...` — Header buttons for the open channel: star, details, documents.
- `void channel_bookmarks_bar_layout(const AppState *state, Arena *frame);` — The bookmarks bar under the header (only when it has items, or a "+").

## `media_viewer.c`
- `void *texture;` — NULL: nothing to show yet.
- `float width;` — Source size (pixels), used for the aspect ratio.
- `static ViewerPicture media_viewer_picture(const AppState *state) {` — The best picture there is: full size (pictures) or the current video frame, else the feed's thumbnail.
- `if (att->width > 0 && att->height > 0) {` — The sender's dimensions are the true ones (textures may be scaled down).
- `static void media_viewer_fit(const AppState *state, const ViewerPicture *pic, float *out_w, f...` — Fits the picture in the space left by the bars. Pictures never grow past their own size (they would only blur); videos fill the space.

## `media_viewer.h`
- `#define VIEWER_BACKDROP_ID   "ViewerBackdrop"` — The full-window viewer for a picture or video (AppState.viewer): the file name, full screen / save / close buttons, the picture fitted to the window, and player controls for videos. Clicking the dark area around the picture closes it. Floats above everything, dialogs included.
- `#define VIEWER_CHROME_ID     "ViewerChrome"` — Top bar: clicks there do nothing.
- `#define VIEWER_CONTROLS_ID   "ViewerControls"` — Player bar: likewise.
- `#define VIEWER_PICTURE_ID    "ViewerPicture"` — Videos: play / pause.
- `void media_viewer_layout(const AppState *state, Arena *frame);` — Must be declared inside the full-window root element.

## `modals.c`
- `StrSlice placeholder;` — Single-field dialogs.
- `case MODAL_SIGN_IN:` — The welcome screen (welcome.c), never a dialog.
- `case MODAL_PROFILE:` — Tabbed Preferences modal (settings_modal.c).
- `case MODAL_STATUS:` — Part 15: account_views.c draws these bodies.
- `case MODAL_CHANNELS:` — Part 16: channel_views.c draws the body and its buttons.
- `case MODAL_ADMIN:` — Part 21: admin_console.c draws the body and its controls.
- `static StrSlice modals_status(const AppState *state, Arena *frame) {` — Progress shown instead of an error (empty when there is none).
- `static void modals_list_row_text(StrSlice text, uint16_t font, Clay_Color color) {` — Part 10: search results and channel members
- `#define MODALS_SEARCH_SHOWN 8u` — Rows that fit the dialog; arrows move within them.
- `static void modals_header(StrSlice title, Arena *frame) {` — The title, and an X that closes the dialog.
- `account_modal_body(state, frame);` — Draws its own fields.
- `channel_modal_body(state, frame);` — Part 16: its own fields and buttons.
- `admin_modal_body(state, frame);` — Part 21.
- `return;` — The welcome screen is welcome.c's.
- `CLAY({` — Floating GROW elements take their parent's size: the whole window.

## `modals.h`
- `#define MODAL_CLOSE_ID    "ModalClose"` — The X in the corner.
- `#define MODAL_SEARCH_HIT_ID        "ModalSearchHit"` — Part 10: offset = hit index.
- `#define MODAL_MEMBER_REMOVE_ID     "ModalMemberRemove"` — Part 10: offset = member position.
- `#define MODAL_REMIND_PRESET_ID     "ModalRemindPreset"` — Part 14B: offset = preset (0..3).
- `#define MODAL_FORWARD_TARGET_ID    "ModalForwardTarget"` — Part 14B: offset = dir channel index.
- `void modals_layout(const AppState *state, Arena *frame);` — The open dialog (create channel, invite, new message, add emote, profile), floating above everything. Signing in is not a dialog: see welcome.h. Must be declared inside the full-window root element.

## `welcome.c`
- `#define WELCOME_HERO_MIN_WINDOW 900.0f` — Narrower windows show the form alone: it must never be squeezed.
- `static void welcome_feature(const char *text) {` — Left: what Clack is
- `static const char *welcome_title(AuthMode mode) {` — Right: the form
- `static StrSlice welcome_status(const AppState *state, Arena *frame) {` — Progress while connecting (empty when idle).
- `return (StrSlice){0};` — The 2FA prompt waits for the person, not the network.
- `continue;` — Server and name were typed already.
- `static void welcome_link_line(const char *prompt, AuthMode mode, const char *label) {` — "New to this server? Create an account", centered.
- `const char *label = is_busy ? TR("Cancel") : welcome_submit_label(state->auth_mode);` — While connecting the button cancels (a typo in the server address would otherwise retry forever).
- `static void welcome_forgot_link(const AppState *state) {` — "Forgot password?" sits right under the password field.
- `static void welcome_keychain_notice(const AppState *state) {` — Shown on the welcome card whenever `app_auth_ephemeral_cache_notice(state)` is non-NULL (`--no-keychain` or unavailable OS keychain), so the person knows before signing in that every launch starts with an empty local cache.
- `welcome_text(ui_frame_format(frame, TR("Server key %.*s"), (int)AUTH_FINGERPRINT_CHARS,` — Compare it with the operator's on first contact (trust on first use).

## `welcome.h`
- `#define WELCOME_MODE_ID "WelcomeMode"` — The links that switch the form (index = AuthMode): "Create an account", "Forgot password?", "Sign in".
- `void welcome_layout(const AppState *state, Arena *frame);` — The screen Clack opens on when no account is signed in: what Clack is on the left (wide windows only), and the sign-in / create-account / reset form on the right. It replaces the whole window: nothing of an account's local history is drawn until the hub has accepted the sign-in. Its card, fields and main button reuse the dialog ids (modals.h), so the usual dialog keyboard and click handling applies.

## `admin_apps.c`
- **File overview:** Admin Console, Apps & Integrations: bots, their scopes and channels, incoming webhooks and recent delivery errors. Tokens and URLs are never drawn; they go to the clipboard.
