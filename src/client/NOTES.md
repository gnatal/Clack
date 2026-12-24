# `src/client/` Notes

Extracted code comments for `src/client/`, anchored by file and nearby symbol.

## `clack_client.c`
- **File overview:** Part 22: libclack_client, the companion C ABI (include/clack/clack_client.h) over net/transport. Internal types never cross the boundary: events are flattened into ClackEvent and errors into CLACK_E_* codes.
- `pthread_mutex_t lock;` — Guards has_wake for clack_client_wait.
- `uint8_t token[PROTO_TOKEN_BYTES];` — SECRET: wiped when read and on destroy.
- `char *text;` — The last MESSAGE's text (caller-visible until next poll).
- `static void clack_client_wake(void *userdata) {` — Network thread: an event is ready.
- `static int32_t clack_fill_credentials(const ClackConnectOptions *o, NetCredentials *creds) {` — Connect
- `static void clack_copy_name(ClackEvent *out, const char *name) {` — Events
- `static bool clack_keep_text(ClackClient *c, ClackEvent *out, const char *text, size_t len) {` — The message text is copied: transport memory is released right away.
- `(void)clack_client_request_history(c, out->channel_id, 0);` — The hub streams live messages only for channels this connection synced.
- `static bool clack_map_event(ClackClient *c, const NetEvent *evt, ClackEvent *out) {` — Maps one transport event; false when the companion ABI does not surface it.
- `out->error = (int32_t)evt->data.server_error.code;` — Positive: the hub's reason.
- `return false;` — Calls, files, reactions, E2EE...: not in ABI v1.
- `net_event_release(&evt);` — Wipes the session token copy in WELCOME.
- `crypto_wipe(client->token, sizeof(client->token));` — Handed over once.

## Bots
- `int32_t clack_client_connect_bot(` — The token text is parsed and wiped here; only the derived callback key stays in the client.
- `static bool clack_interaction_is_fresh(` — A signed event is accepted once and within 15 minutes, so a recorded one cannot be replayed at the bot.
- `(void)clack_client_request_history(c, out->channel_id, 0);` — Skipped for bots: most have no read scope, and the rest rarely want the whole history.
- `CLACK_HISTORY_NONE` — A message id above every real one: subscribes to live messages without paging.
