# `tools/` Notes

Extracted code comments for `tools/`, anchored by file and nearby symbol.

## `clack_release.c`
- **File overview:** Part 22: release-signing tool for the auto-updater manifest.
- **File overview:** clack_release keygen <secret-key-file> Writes a new Ed25519 secret key (0600, hex) and prints its public key. Pin the public key with -DCLACK_RELEASE_PUBKEYS=<hex>. Keep the secret key offline (hardware token or an air-gapped machine). clack_release artifact <platform> <kind> <file> <https-url> Prints the manifest "artifact" line for a built installer. clack_release sign <secret-key-file> <body-file> <out-file> Appends the "sig" line to a manifest body. clack_release verify <public-key-hex> <manifest-file> Checks a signed manifest the way the client does.
- `static bool release_read_file(const char *path, char *out, size_t cap, size_t *out_len) {` — Reads at most cap bytes; false if the file is larger.

## `loadgen.c`
- **File overview:** clack_loadgen: mock clients for load-testing a hub with a real UI attached.
- **File overview:** Starts N mock user accounts. Each generates an E2EE identity and publishes it on sign-in. The first creates M channels and invites every other account (and optionally a human user via --invite); each distributes Sender Keys (`SEND_SENDER_KEY`) to known channel members (rate-paced to stay within `HUB_SENDER_KEY_BURST` / `HUB_SENDER_KEY_PER_SECOND`) and posts v2 Sender Keys envelopes (`SEND_E2EE`) round-robin at a fixed interval. Watch the result in the real client, e.g. with --bench-frames to measure FPS under load.
- `static bool lg_invite_ready(const Loadgen *lg, uint32_t k, int64_t now) {` — When `--invite` names an existing user, wait briefly for their `MEMBER` event on channel `k` before sending the first post so they receive every bot's Sender Key from message #1.
- `static bool lg_all_ready(const Loadgen *lg) {` — Wait until every account has signed in and the hub has echoed its `IDENTITY_KEY`, so Sender Keys can be sealed to every member without racing key publication.
- `#include <errno.h>` — --emoji 1 makes the posts emoji-heavy (ZWJ families, flags, skin tones, right-to-left text, emoji-only "jumbo" posts, walls of custom emotes) and makes a few bots react. --emote-file registers that image as --emotes custom emotes named <prefix>_e0.. (Part 4 rendering benchmark).
- `#include <errno.h>` — The hub's default rate limits are for humans; start the hub with higher limits for load tests, e.g. --rate-burst 1000 --rate-per-sec 1000 --register-burst 1000 --register-per-sec 1000.
- `#include <errno.h>` — Bots create their accounts (password LG_PASSWORD) on first use and sign in with it on later runs with the same --prefix.
- `#define LG_DRAIN_MS     3000` — Keep receiving this long after the last post.
- `#define LG_EMOTE_WALL   60u` — Emotes in one "wall" post.
- `#define LG_REACTORS     3u` — Bots 1..3 react (bounded volume).
- `#define LG_PASSWORD     "loadgen-bot-password"` — Bots are throwaway test accounts; never reuse this on a real hub.
- `uint32_t messages_per_bot;` — 0 = until interrupted.
- `char invite[PROTO_MAX_NAME_BYTES + 1];` — Optional human to invite.
- `uint32_t emoji;` — 1: emoji-heavy posts and reactions.
- `uint32_t emotes;` — Custom emotes to register from emote_file.
- `uint64_t channel_ids[LG_MAX_CHANNELS];` — By channel index; 0 = not a member yet.
- `bool has_invited[LG_MAX_CHANNELS];` — Bot 0 only.
- `uint8_t *emote_data;` — Emote registration: one upload at a time (the transport bounds concurrent uploads per connection).
- `static void lg_usage(void) {` — Arguments
- `static bool lg_set_prefix(const char *text, LgConfig *config) {` — The prefix is used in both user and channel names, so it must satisfy the stricter (channel) alphabet and leave room for "-b199" / "-31".
- `snprintf(config->prefix, sizeof(config->prefix), "lg%ld", (long)(time(NULL) % 1000000));` — A fresh prefix per run: bot accounts are registered by name, and a previous run's names are protected by tokens this process never saw.
- `static int64_t lg_now_ms(void) {` — Bots
- `static void lg_invite_all(Loadgen *lg, uint32_t channel_index) {` — Bot 0 invites everyone the first time it sees each of its channels.
- `static void lg_sync(Loadgen *lg, LgBot *bot, uint64_t channel_id, uint64_t after_id, uint64_t...` — The hub only streams a channel's live messages to a connection after that connection has synced it, exactly like the real client does.
- `static void lg_maybe_react(Loadgen *lg, uint32_t bot_index, const NetEvent *evt) {` — A few bots react to every third message, toggling now and then.
- `lg_restart_bot(lg, bot_index);` — Created on an earlier run: sign in instead.
- `case NET_EVT_BLOB_FAILED:  break;` — Bots never transfer files.
- `static void lg_load_emote_file(Loadgen *lg) {` — Reads the emote image once; it is uploaded under every name.
- `static void lg_register_next_emote(Loadgen *lg) {` — Bot 0 registers the next emote once the previous upload settled.
- `bigbuf_free(copy);` — NULL once moved into the command.
- `static int lg_format_wall(const Loadgen *lg, uint32_t seed, char *out, size_t cap) {` — "Wall" of LG_EMOTE_WALL custom emotes, cycling through the registered ones.
- `return snprintf(out, cap,` — ZWJ family, flags, skin tones, then Hebrew and Arabic with digits.
- `return snprintf(out, cap, "\xF0\x9F\x8E\x89\xF0\x9F\x94\xA5\xF0\x9F\x98\x82");` — Jumbo.
- `static bool lg_post(Loadgen *lg, uint32_t bot_index, int64_t now) {` — Posts from one bot if its interval has elapsed. Returns true if it is done.
- `return false;` — Not invited yet.
- `if (!has_created && lg_all_online(lg)) {` — Invites only succeed once every bot account exists.

## `clack-status.sh`
- **File overview:** Zero-dependency (curl + awk, no jq) terminal status view fetching `/healthz` and `/metrics` from the loopback admin listener; mirrors `clack_server --status` for operators who prefer a standalone shell check.

## `bots/`
- **File overview:** Starter bots and integrations (tools/bots/README.md). The Python code uses only the standard library.
- `os.environ.pop("CLACK_BOT_TOKEN")` — Child processes and crash reports do not inherit the token.
- `bridge.py` `Bridge.handle` — Checks the signature over the raw bytes before parsing them. A path without a configured secret does not exist.
- `bridge.py` `_claim` — GitHub, GitLab, Linear and Jira retry; a delivery id is posted once, and released again if Clack refused it.
- `issue_bot.py` `Trackers.references` — Looks up only listed repositories, projects and teams, on fixed hosts, so a message cannot make the bot fetch another URL.
- `template_bot.c` — Prints the hub key on first contact; set `CLACK_HUB_KEY` to pin it.
