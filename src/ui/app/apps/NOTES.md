# `src/ui/app/apps/` Notes

Slash commands, card presses and only-you answers on the client.

## `app_apps.c`
- `bool app_command_try_send(AppState *state, const DirChannel *channel, StrSlice text) {` — Only a command whose bot is in this channel is intercepted. Anything else is sent, encrypted, as the message it was typed as.
- `bool app_command_handle_key(AppState *state, SDL_Keycode key) {` — Enter completes a partly typed name, but runs one that is already complete.
- `bool app_apps_card_for_row(const AppState *state, uint32_t row, Card *out) {` — A card counts only when its author is a known bot.
- `static void app_apps_press(AppState *state, uint64_t message_id, uint32_t slot, uint32_t option) {` — Sends indices, not ids or values.
- `void app_apps_reply(AppState *state, uint64_t channel_id, const char *text) {` — The app's own answer to a command, in the only-you strip with `bot_id` 0. One per channel: a new answer replaces the last.
- `static void app_command_on_pick(AppState *state, uint32_t index) {` — A click completes the name; once arguments are typed, a click runs the command like Send.
- `static void app_apps_on_ephemeral(AppApps *apps, const NetEvent *evt) {` — Kept in memory only, newest 12; never stored or searchable. Both `commands` and `ephemerals` are `NULL` until first use and grow on demand via `grow_reserve` up to `APP_APPS_MAX_COMMANDS` / `APP_APPS_MAX_EPHEMERALS`.

## `app_apps.h`
- `static inline uint32_t apps_action_index(AppsAction action, uint32_t slot, uint32_t option, uint32_t row) {` — Packs a click target into one Clay element index: 4 bits action, 4 slot, 4 option, 20 row.
