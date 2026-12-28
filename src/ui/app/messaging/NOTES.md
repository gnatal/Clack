# `src/ui/app/messaging/` Notes

Writing, sending, forwarding and translating messages, with their media and emoji.

## `app_composer.c`
- **File overview:** Sends the composer: a new message, an edit, staged files, or an offline queue entry.
- `if (app_active_is_archived(state)) {` — The draft stays.
- `if (state->editing_message_id == 0 && !app_may_post(state, channel, false)) {` — Part 21; the draft stays.
- `app_prod_on_own_send(state);` — Part 14A: the next keystroke may announce typing again.
- `ErrCode err = (channel->dm_peer_id != 0) ? app_e2ee_send_dm_text(state, channel, nonce, text)` — Optimistic local send (Part 7). Everything is end-to-end encrypted before it reaches the hub: direct messages pairwise (Part 9), #channels with Sender Keys (Part 10). The hub only ever stores ciphertext.
- `static char display[PROTO_MAX_TEXT_BYTES];` — UI thread only.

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
- `void app_prod_quote_message(AppState *state, uint32_t row) {` — Quote & Forward. `forward_body` is lazily heap-allocated via `app_prod_set_forward_body` (`PROTO_MAX_TEXT_BYTES + 1`) only when forwarding a message, avoiding a 64 KiB eager field in `AppProdB`.
- `static bool app_prod_b_forward_must_wait(AppState *state, const DirChannel *target) {` — A blocked contact stops the forward. A channel where some members cannot read it needs a second click on the same channel; clicking another one starts over.
- `b->forward_pending_target_channel_id = target->id;` — Re-read the cached plaintext attachment off-thread and re-encrypt for target channel.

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
- `uint32_t overflow_count;` — Files beyond `APP_MAX_STAGED_FILES` dropped by `app_media_dialog_done`; reported on the UI thread with `ERR_LIMIT_REACHED` instead of vanishing silently.
- `void app_media_note_stage_error(AppState *state, bool in_thread, StrSlice name, ErrCode err);` — Formats a localized, sanitized-filename reason into `tray->error` and increments `tray->error_count`; used for staging failures (too large, empty, unreadable, missing, > 10 files, worker busy) and cleared by `app_media_dismiss_stage_error`, sending, or switching channels.
- `static void app_media_note_upload_error(AppState *state, const AppUpload *up, ErrCode err)` — Routes `NET_EVT_UPLOAD_FAILED` for non-emote uploads into the active channel's composer error notice (including `ERR_LIMIT_REACHED` for server storage quota).
- `static void app_media_on_prepared_staged(AppState *state, MediaResult *result)` — On `result->err != ERR_OK`, saves the slot's display name, removes the unusable card from `tray->items`, and calls `app_media_note_stage_error` (when the slot still belongs to the active channel or open thread) so valid files in the same batch remain sendable while the failure is explained.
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
- `static bool app_media_send_one_staged(` — Refuses to send if `att->e2ee.is_encrypted` is false (fails closed; no plaintext `SEND_ATTACHMENT` fallback).
- `SDL_ShowSaveFileDialog(app_media_dialog_done, pick, SDL_GetRenderWindow(state->renderer), NUL...` — Only a default the user sees and can change: the sanitized display name.
- `free(event->user.data1);` — The workspace that asked is gone.
- `static void app_media_on_progress(AppState *state, const NetEvent *evt) {` — Network events
- `return;` — net_event_release frees the bytes.
- `evt->data.blob.bytes = NULL;` — Moves into the job (freed by submit on failure).
- `entry->state = MEDIA_ENTRY_NONE;` — Asked for again when next drawn.
- `memset(state->uploads, 0, sizeof(state->uploads));` — In-flight uploads die with the connection.
- `static void app_media_touch_attachment(AppState *state, const Attachment *att, uint64_t now_m...` — Per frame
- `if (state->viewer.is_open) {` — The viewer shows this thumbnail until its full-size picture arrives (and for a video, until playback starts), even if its row scrolled away.
- `ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata) {` — Lifecycle. The media worker pool (`state->media_worker`) is started lazily on the first submitted job via `app_media_submit`, so text-only sessions spawn zero media worker threads and allocate no worker queues.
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
- `typedef struct {` — An attachment being sent: shown in the composer with its progress. Tracks `channel_id` so a failed upload only notifies the matching active channel.
- `typedef struct {` — A file staged in a composer tray before sending (may be paired with text or batched with other files). `AppAttachmentTray` also stores `error[APP_STAGE_ERROR_BYTES]` and `error_count` for the dismissible notice above that composer (main or thread).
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
- `void app_open_link(AppState *state, StrSlice url) {` — Resolves `#channel` links in-app and validates external schemes before calling `state->on_open_url` (test hook) or `SDL_OpenURL`.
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
- `char author[PROTO_MAX_NAME_BYTES + 2];` — A full-length name plus its `#` or `@` prefix (Channels and People tabs) and the terminator.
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

## `app_snippets.c`
- **File overview:** Part 14B: code and text snippets.
- `void app_prod_open_snippet_modal(AppState *state) {` — Snippets (Create, Upload, Cached Load, Syntax Card, Copy)

## `app_translate.c`
- **File overview:** Part 14B: opt-in message translation.
- `static AppTranslationEntry *app_prod_b_find_translation(AppProdB *b, uint64_t message_id, boo...` — Opt-in Message Translation
- `res.text = NULL;` — Ownership moved into cache entry.
