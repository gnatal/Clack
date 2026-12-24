# `server/features/apps/` Notes

Bots, slash commands, card actions and incoming webhooks (documentation/bots.md).

## `hub_bots.c`
- **File overview:** Bot accounts and their administration, the scope check, and posting as a bot.
- `static uint32_t apps_required_scope(PacketType type) {` — An allow-list: a packet type nobody listed is refused, so a new packet is closed to bots until someone decides otherwise.
- `bool hub_bot_may_send(const Hub *hub, const HubConn *conn, PacketType type) {` — Runs before every handler. People are refused the two bot-only packets here.
- `ErrCode hub_apps_prepare_text(const HubUser *author, StrSlice text, char *buf, size_t cap, StrSlice *out_text) {` — Only bot authors get a normalized card. A person's text is left alone, and clients draw no card for it.
- `hub_close_user_conns(hub, index, NULL);` — After a scope change: a live connection must not keep what it was sent under the old scopes.
- `void hub_apps_note_failure(Hub *hub, ProtoDeliveryKind kind, uint64_t bot_id, uint64_t channel_id,` — A ring in memory. Details are error names, never payloads or secrets.

## `hub_commands.c`
- **File overview:** Command registration, calls to a bot, and its answers.
- `static ErrCode apps_call_bot(Hub *hub, const HubBotCall *call) {` — The hub makes no outbound HTTP request, so there is no SSRF surface: a bot that is not connected is simply offline.
- `static HubConn *apps_bot_conn(Hub *hub, int32_t bot_index) {` — One connection only, the newest, so two copies of a bot do not both answer.
- `static uint64_t apps_open_interaction(Hub *hub, const HubBotCall *call) {` — Random ids in a ring: a bot can answer only a call it received, for a limited time, a limited number of times.
- `static ErrCode apps_find_card(Hub *hub, uint64_t channel_id, uint64_t message_id, CardLookup *out) {` — Reads the stored card back. The client's word is never taken for what a button does.

## `hub_webhooks.c`
- **File overview:** The opt-in `POST /hooks/<secret>` listener.
- `static HubWebhook *hooks_find(Hub *hub, StrSlice secret) {` — Compares hashes in constant time. An unknown secret and a wrong path get the same 404.
- `static void hooks_reply_url(const AdminRequest *req, const HubWebhook *hook, const char *secret) {` — The only time the secret leaves the hub.

## `slack_payload.c`
- **File overview:** Slack-compatible JSON to a Clack message body. Untrusted input; covered by `fuzz_card`. Unknown blocks are skipped rather than refused, because senders add new ones.

## `db_apps.c`
- **File overview:** Prepared statements for bot scopes, commands and webhooks. Rows read back are validated before use.
