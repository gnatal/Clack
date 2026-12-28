# `src/ui/app/admin/` Notes

Admin console behaviour, roles and reports.

## `app_admin.c`
- **File overview:** Part 21 on the wiring layer: the Admin Console's state and the hub's answers to it, moderation notices, and the Report Message dialog.
- **File overview:** Nothing here is trusted by the hub: it re-reads the caller's role from its database for every admin request. The client only hides what would be refused, and shows the compliance badge from the signed policy.
- `#include <stdio.h>` — Secrets: a RESET_CODE answer goes to the clipboard and is wiped; decrypted report copies live only in AppAdmin and are wiped with it.
- `ErrCode app_admin_init(AppState *state) {` — Lifecycle and queries. `state->admin` stays `NULL` until `app_admin_ensure` is called on the first admin console open, report dialog open, or admin network event.
- `crypto_wipe(state->admin, sizeof(*state->admin));` — Report copies are plaintext.
- `return info->compliance_flags != 0 || (is_v19 && !info->is_policy_verified);` — A v19 hub always signs its policy: an unverified one may be hiding a compliance mode, so it is shown as one.
- `bool app_may_post(const AppState *state, const DirChannel *channel, bool is_thread_reply) {` — Mirrors the hub's rbac_can_post (server/enterprise/rbac.c).
- `static void app_admin_result(AppState *state, bool is_error, const char *text) {` — Results
- `static void app_admin_on_reset_code(AppState *state, NetEvent *evt) {` — One-time reset code: to the clipboard, never into the state or a log.
- `return;` — A row; LIST_DONE ends it.
- `static void app_admin_on_user(AppState *state, const NetEvent *evt) {` — List rows
- `static void app_admin_open_copy(AppState *state, AdminReportRow *row, const NetEvent *evt) {` — Opens the copy sealed to us. Missing when the report was sealed before we became an admin, or when the reporter had no admin keys.
- `static uint8_t plain[APP_REPORT_PLAIN_MAX];` — UI thread only; wiped below.
- `static void app_admin_on_removed(AppState *state, uint64_t channel_id, uint64_t message_id) {` — Moderation of our own view
- `static void app_admin_on_warning(AppState *state, const NetEvent *evt) {` — Stores incoming `PROTO_MODERATION_WARNING` in the lightweight `state->mod_warnings` queue (without allocating `AppAdmin`), sanitizes the note with `app_display_text`, persists it via `Store`, and triggers an OS desktop notification if the window is unfocused.
- `void app_admin_warning_dismiss(AppState *state) {` — Pops the active warning, wipes the vacated slot, and deletes it from the local database.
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
- `ADMIN_TAB_HEALTH,` — Live server health view (hub status, uptime, RSS, online users, storage/WAL/backups, TLS cert expiry, federation peers) backed by PACKET_ADMIN_STATS's optional health tail.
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
- `ADM_ACT_WARNING_VIEW,` — Jumps to the active moderation warning's channel and message without dismissing the banner.
- `ADM_ACT_WARNING_DISMISS,` — Dismisses the active moderation warning (and reveals the next queued warning, if any).
- `typedef struct {` — `AppModWarnings` lives on `AppState` directly and allocates lazily on the first warning, so non-admin users who receive a warning never allocate the full `AppAdmin` console state.
- `#define APP_ADMIN_REPORT_TEXT  1024u` — Decrypted copy shown in the queue (cut).
- `uint8_t flags;` — ProtoAdminUserFlags.
- `char hash_prefix[17];` — First 8 bytes of the chain hash, hex.
- `bool has_copy;` — The sealed copy opened with our identity key.
- `AdminUserRow users[APP_ADMIN_MAX_USERS];` — Users.
- `uint64_t selected_channel_id;` — Channels (rows live in AppChannels.directory, listed with LIST_CHANNELS).
- `uint64_t selected_emote_id;` — Emotes.
- `bool has_stats;` — Storage.
- `AdminReportRow reports[APP_ADMIN_MAX_REPORTS];` — Moderation.
- `AdminAuditRow audit[APP_ADMIN_MAX_AUDIT];` — Audit (newest first).
- `uint64_t barriers[APP_ADMIN_MAX_BARRIERS][2];` — Information barriers (pairs of user group ids).
- `bool is_busy;` — The last answer, for the status line.
- `uint64_t report_channel_id;` — MODAL_REPORT: the message being reported.
- `ErrCode app_admin_init(AppState *state);` — Part 21 (app_admin.c, app_admin_actions.c). `app_admin_ensure` allocates `state->admin` lazily on first use.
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

## `app_admin_apps.c`
- **File overview:** State and actions of the Apps & Integrations tab. The three lists load one after another, each when the previous one is done.
- `static void app_admin_apps_copy_secret(AppState *state, NetEvent *evt, const char *ok_text) {` — Copies the token or URL and wipes it from the event at once.
- `memcpy(kept, state->admin->result, sizeof(kept));` — Reloading a list clears the result line; the admin still has to read that the token was copied.
