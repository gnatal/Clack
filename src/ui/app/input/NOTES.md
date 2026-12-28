# `src/ui/app/input/` Notes

Turns clicks, keys and text input into actions, including dialog submission.

## `app_click.c`
- **File overview:** Click routing. Hit kinds are grouped by area; each area has an `app_click_*` handler in app_click_nav.c, app_click_chat.c or app_click_tools.c.
- `selection_clear(&state->selection);` — Clicking anything else deselects.
- `app_emoji_close_picker(state);` — A click anywhere else dismisses it.
- `if (state->prod.b != NULL && state->prod.b->msg_menu_message_id != 0 && hit->kind != UI_HIT_M...` — The "•••" message menu is one-shot: any click (including picking one of its items, which acts on hit->index, not on the menu) dismisses it.
- `static bool app_click_route(AppState *state, const UiHit *hit) {` — Has no `default`, so -Wswitch fails the build when a new UiHitKind is not routed. An area handler returns false for a kind it does not know, which app_click_dispatch logs.
- `bool app_click_dispatch(AppState *state, const UiHit *hit) {` — Clears feed text selection, dismisses popups, routes `hit`, and returns whether an area handler accepted it (checked by `test_clicks`).
- `UiHit app_handle_pointer_press(AppState *state, float x, float y, uint32_t clicks, bool is_shift, Arena *frame) {` — Full left-button press path shared by `main.c` and `test_clicks`: cancels any stale sidebar drag, updates Clay pointer state, resolves `ui_hit_test`, routes focused text-field caret placement and feed link/code-copy/selection before falling back to `app_handle_click`, and arms sidebar drag when pressing a `SIDEBAR_ROW_ID` outside modals/viewer.
- `void app_handle_pointer_drag(AppState *state, float x, float y, Arena *frame) {` — Updates an armed sidebar drag target, or a pan / zoom drag in the avatar crop editor, on pointer movement; paired with `app_handle_pointer_release` on button-up.
- `bool app_handle_pointer_wheel(AppState *state, float x, float y, float notches) {` — True when the wheel zoomed the avatar crop editor, so `main.c` does not scroll the settings pane too.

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

## `app_input.c`
- **File overview:** SDL event dispatch. Entry point of the input layer, which is split by job: app_keyboard.c (keys), app_shortcuts.c (Ctrl/Cmd), app_text_input.c (text fields, clipboard, selection), app_composer.c (sending), app_modal.c and app_modal_submit.c (dialogs), app_click*.c (clicks). All of them are part of the wiring layer and turn user actions into NetCommands and AppState changes.
- `app_media_attach_path(state, event->drop.data);` — The path the user dropped is only ever read; the upload is named by its digest, and its display name is sanitised by the worker.
- `app_presence_note_input(state);` — Part 15: back from away.
- `app_search_on_query_changed(state);` — Search as you type; unchanged text is a no-op.
- `if (!state->viewer.is_open) {` — The viewer's keys (Space, F) are commands, not typing.
- `case SDL_EVENT_WINDOW_FOCUS_LOST:` — Cancels any active sidebar drag or text selection drag when switching away from the window.

## `app_input_internal.h`
- **File overview:** Declarations shared only by the input files (see app_input.c).
- `bool app_click_nav(AppState *state, const UiHit *hit);` — Every `app_click_*` handler returns false when the hit kind is not one of its own.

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

## `app_shortcuts.c`
- **File overview:** Ctrl/Cmd shortcuts: text formatting (no dialog open), zoom, and commands.
- `case SDLK_F: app_modal_open(state, MODAL_SEARCH); return true;` — Part 10: local search.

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
