# Clack

A lightweight native desktop chat client in C11 (SDL3 + Clay + SQLite +
libsodium), built as an alternative to Electron chat apps.

![Your editor's theme. Now in your chat. Import any VS Code color theme JSON into Clack.](docs/assets/clack-vscode-themes.jpg)

- **Website:** <https://gnatal.github.io/Clack/>
- **Source:** <https://github.com/gnatal/Clack>
- **Issues:** <https://github.com/gnatal/Clack/issues>

## VS Code Theme Engine — Your editor's theme, in your chat

Import any Visual Studio Code `*-color-theme.json` file straight into Clack
and restyle the entire client on the spot — no restart, no plugin, no Electron:

* **Import any `.json` theme:** Press **Cmd/Ctrl+,** (or click **Themes** in
  the sidebar) → **Appearance** → **Import VS Code Theme (.json)...** and pick
  any theme from `~/.vscode/extensions/` (or export your active VS Code theme
  via *Developer: Generate Color Theme From Current Settings*), or drop `.json`
  files into `<data-dir>/themes/`.
* **12 built-in VS Code presets:** Dark+, Light+, One Dark Pro, Monokai,
  Dracula, Solarized Dark & Light, GitHub Dark & Light, Tokyo Night, High
  Contrast Dark & Light — switch live at runtime with auto-contrast text.
* **Full workbench + syntax mapping:** Maps VS Code `colors` (surfaces,
  focus rings, buttons, links) and TextMate `tokenColors` (syntax-highlighted
  fenced code blocks in chat).
* **Hardened C11 JSONC parser:** Supports `//` and `/* */` comments and
  trailing commas, with UTF-8 validation, a 512 KiB size cap, a 32-level
  nesting bound, sanitized IDs, and dedicated fuzzing (`fuzz_theme_json`).

Try the interactive preset switcher on the [project website](https://gnatal.github.io/Clack/#themes)
or read the full guide in [`documentation/theming.md`](documentation/theming.md).

**Status:** Part 16 is done (`PROTO_VERSION = 15`): Slack-style workspace
structure, still zero-knowledge. **Public and private channels** with a
**channel browser** and one-click join, **topics and descriptions**, and
**rename / archive (read-only) / delete**. **Group DMs** of 3 to 9 people that
can become a private channel. **Sidebar sections**, **starred channels**, an
*unreads only* filter and A-Z / recent sorting, synced across your devices as an
encrypted layout. A **Bookmarks bar** under the channel header, and **Canvases**
(a CRDT markdown doc) and **Lists** (typed tables with sort, filters and row
comments): every edit is sealed under a per-channel document key and signed by
its author. **Guest accounts** (single- or multi-channel) only ever see the
people they share a channel with. **Hub-to-hub federation** shares a channel
with another self-hosted hub: the operators pin each other's hub key, the hubs
exchange signed envelopes, and messages stay end-to-end encrypted across both
hubs. See [`documentation/protocol_v15.md`](documentation/protocol_v15.md).

Part 15: mentions, native
notifications, presence, rich profiles and multi-device accounts
(`PROTO_VERSION = 14`). **`@mentions`** with fuzzy autocomplete for people, **@groups**,
`@here` / `@channel` / `@everyone` and **`#channel` links**, decided on your
device after decryption (the hub never learns who was mentioned), a red mention
badge and an **Activity** view. **Native notifications:** banners (launched
without a shell, so message text can never become a command), Dock badge, a
menu-bar / tray icon, a synthesized chime, per-channel *All / Mentions / Nothing*
and **Mute**, **Do Not Disturb** snooze and quiet hours, and **keyword alerts**.
**Presence:** automatic **Away** from system-wide idle time, manual Away / DND
combined across devices, and an **emoji status that the hub clears at its expiry**.
**Profiles:** pronouns, title, time zone with live local time, admin-defined
custom fields, and clickable **profile cards**. **Account security:** change
password (every other session is signed out), delete account, and **TOTP
two-factor sign-in** with a QR code drawn in Clay, replay protection, lockout and
one-time recovery codes. **Multi-device E2EE:** link a new device by comparing a
6-digit code (SAS with a commitment, so a relaying hub cannot sit in the middle),
or restore from a 160-bit **recovery key** backup. See
[`documentation/protocol_v14.md`](documentation/protocol_v14.md) and
[`documentation/notifications.md`](documentation/notifications.md).

Part 14: full daily messaging productivity on top of
zero-knowledge E2EE (`PROTO_VERSION = 13`). Includes **Pinned messages** + pins
panel, **Saved Items ("Later")** (`In Progress` / `Completed` / `Archived`)
persisted in encrypted SQLite and synced via E2EE `PACKET_BOOKMARK_SYNC`,
**Reminders** (`/remind me in 20m|in 1h|tomorrow at 9am|YYYY-MM-DD HH:MM <text>`
and *"Remind me about this"* presets + low-power due banner with Snooze/Complete),
**Scheduled Messages** ("Send Later" chevron dropdown beside Send, hub timer
delivery with delivery-time membership verification, and **Scheduled** view),
**Forward & Inline Quote**, syntax-highlighted collapsible **Code/Text Snippets**
(`Create Snippet` modal + encrypted attachment cards), **Opt-In Message
Translation** (off by default, explicit privacy consent modal, LibreTranslate
compatible endpoint run off-thread), **Mark Unread** / *"New messages"* divider
+ **All Unreads** (`Alt+Shift+Up/Down`), **Typing indicators**, **Opt-in Read
Receipts**, and hardened `clack://` permalinks. See
[`documentation/protocol_v13.md`](documentation/protocol_v13.md).

Part 13: production self-hosting kit and multi-workspace client (`clack_server`
TOML config, `SIGHUP` reload, native TLS 1.3 & IPv6 dual-stack, `/healthz`,
Prometheus `/metrics`, invite-only registration & `clack://invite/…` links,
hot backups, Docker/systemd deployment, and up to 9 simultaneous workspaces).
See [`documentation/self_hosting.md`](documentation/self_hosting.md) and
[`documentation/protocol_v12.md`](documentation/protocol_v12.md).

Part 12: E2EE message threads with a collapsible side panel and **Threads**
inbox, author-authenticated message edit and delete tombstones, Slack-style
rounded multi-line composer with a collapsible formatting toolbar, Markdown and
VS Code syntax-highlighted code blocks, clickable links with opt-in unfurling,
persistent per-channel drafts, and an offline compose queue. See
[`documentation/markdown_and_unfurling.md`](documentation/markdown_and_unfurling.md).

Part 11: runtime VS Code theme engine (`UiTheme`) with 12 built-in presets and
live `*-color-theme.json` import, 5-tab **Preferences** (**Cmd/Ctrl+,**),
live text zoom (**Cmd/Ctrl + / - / 0**, 75%–150%), Comfortable/Compact density,
Reduced Motion, color emoji in names, and full UAX #9 character-level bidi.
See [`documentation/theming.md`](documentation/theming.md).

Part 10: group channels are end-to-end encrypted with
Sender Keys. Each member has a BLAKE2b hash ratchet; chain keys are handed out
pairwise over the Part 9 X25519 keys, and every message key is wiped after use.
Up to 64 skipped keys are kept for 24 h for out-of-order delivery. Every
remaining member rotates to a fresh epoch when someone leaves or is kicked.
The local cache is now encrypted page by page (XChaCha20-Poly1305 inside a
custom SQLite VFS, key in the OS keychain), and an FTS5 index inside it powers
**Cmd/Ctrl+F** search. Queries never leave the machine and answer in about
1 ms over 100k messages. See
[`documentation/sender_keys.md`](documentation/sender_keys.md).

Part 9: an Ed25519 + X25519 identity per user, TOFU-pinned keys with safety
numbers, and end-to-end encrypted DMs and attachments. See
[`documentation/e2ee_protocol.md`](documentation/e2ee_protocol.md).

Part 7: fixed 24-byte little-endian binary framing
(`payload_len`, `opcode`, `flags`, `channel_id`, `message_id`) read directly
from power-of-two socket `RingBuf`s, offset-based `ArenaSlice` storage on
growable 64 KiB `MessageWindow` arenas, zero-malloc `SlabRing` cross-thread
text passing, true event-driven `SDL_WaitEventTimeout(-1)` idle sleeping
(`0.0%` CPU / `0` idle wakeups), unified Page 0 GPU glyph + emoji
`SDL_RenderGeometry` batching, and optimistic local send with asynchronous
`PACKET_MESSAGE_ACK` reconciliation. See
[`documentation/wire_protocol_v2.md`](documentation/wire_protocol_v2.md) and
[`documentation/memory_arenas.md`](documentation/memory_arenas.md).

Part 6: real-time encrypted voice and video calls (Opus VoIP audio, NLMS echo
cancellation, noise suppression, adaptive jitter buffer, VP8 video grid,
per-datagram X25519 + XChaCha20-Poly1305 AEAD, Relay-Only IP privacy mode, and
mid-call device hot-plug recovery). See
[`documentation/realtime_media.md`](documentation/realtime_media.md) and
[`documentation/protocol_v7.md`](documentation/protocol_v7.md).

Part 5: accounts with Argon2id-hashed passwords,
signed session tokens kept in the macOS Keychain, hub identity pinning,
and profiles (display name, status, bio and an avatar that the hub
re-encodes at 64 and 256 px, dropping EXIF). Profile changes reach every
client live. See
[`documentation/auth_and_profiles.md`](documentation/auth_and_profiles.md)
and [`documentation/protocol_v5.md`](documentation/protocol_v5.md).

Direct messages: click a person in the member list (or press Ctrl/Cmd+K)
to open a private conversation with them, or with yourself for notes.
Pictures and videos open in a full-window viewer with an optional full
screen mode. See [`documentation/protocol_v6.md`](documentation/protocol_v6.md).

Part 4: color emoji inline in messages (ZWJ sequences,
skin tones, flags), right-to-left text, custom server emotes
(`:party_parrot:`, animated GIF/APNG/WebP), an emoji picker, `:shortcode:`
autocomplete and message reactions. See
[`documentation/text_rendering.md`](documentation/text_rendering.md) and
[`documentation/protocol_v4.md`](documentation/protocol_v4.md).

Part 3: images, audio, video and files can be attached
to messages. Attachments are sent over a separate data connection with
progress, decoded off the UI thread, and kept in an LRU texture cache.
Audio and video play inline. This builds on Part 2: a C hub server with
channels, invites, presence, unread counts, offline backfill and a
virtualized 3-pane UI.
See [`documentation/architecture.md`](documentation/architecture.md),
[`documentation/media_pipeline.md`](documentation/media_pipeline.md),
[`documentation/server_architecture.md`](documentation/server_architecture.md),
[`documentation/protocol_v3.md`](documentation/protocol_v3.md) (extends
[`documentation/protocol_v2.md`](documentation/protocol_v2.md)) and
[`documentation/db_schema.md`](documentation/db_schema.md).

## Dependencies (macOS / Homebrew)

```sh
brew install cmake pkgconf sdl3 sdl3_ttf libsodium sqlite ffmpeg opus
```

Clay v0.14 is vendored in `third_party/clay.h`.

## Build and test

```sh
git clone https://github.com/gnatal/Clack.git
cd Clack

# Debug: strict warnings + AddressSanitizer + UndefinedBehaviorSanitizer
cmake --preset debug
cmake --build --preset debug
ctest --preset debug

# Release (optimised, hardening flags, no sanitizers)
cmake --preset release
cmake --build --preset release

# Leak check (macOS has no LeakSanitizer; use the built-in `leaks` tool)
for t in build/release/test_*; do leaks --atExit -- "$t" | grep "leaks for"; done

# The hub integration test simulates a 1 s offline gap by default; the
# Part 2 acceptance run uses 60 s:
CLACK_BACKFILL_GAP_S=60 ./build/debug/test_hub

# Fuzz targets: replay drivers run in ctest. With an LLVM clang that ships
# libFuzzer (brew install llvm), CLACK_FUZZ=ON also builds real fuzzers:
#   cmake -B build/fuzz -DCLACK_FUZZ=ON -DCMAKE_C_COMPILER="$(brew --prefix llvm)/bin/clang"
#   cmake --build build/fuzz --target fuzz_media fuzz_protocol
#   ./build/fuzz/fuzz_media -max_total_time=600 tests/fixtures/media
```

## Run a hub and two clients on one machine

The quick way: `./run.sh` builds the debug preset, starts a hub on
`127.0.0.1:7200` and opens two clients, `alice` and `bob`. Each keeps its
cache in `<name>.db` in the repository root. Logs go to `build/run-logs/`.
Close every window or press Ctrl+C to stop everything. Other forms:
`./run.sh carol dave` (other users), `./run.sh --release`,
`./run.sh --no-build --port 7300`. For quick tests without keychain popups, use
`./run.sh --no-keychain`. It starts a sandbox: a separate hub on port 7201
with its data in `build/sandbox/`. Create the accounts on the first sandbox
run, then sign in with those passwords. Without the keychain, clients get new
E2EE identities each launch, so encrypted messages from earlier sandbox runs
can't be read. The sandbox keeps those keys away from your real accounts, and
your normal hub and `<name>.db` files are never touched.
`./run.sh --no-keychain --fresh` empties the sandbox first.

On macOS, run `tools/dev-codesign-setup.sh` once. It creates a self-signed
code-signing identity so each build keeps the same signature. Without it,
every rebuild looks like a new app to the keychain, which then asks for your
password again. After the setup, answer the next prompt with **Always Allow**.

To run the pieces by hand, open three terminals in the repository root.

```sh
# Terminal 1: the hub (messages in clack-server.db, files in clack-server-blobs/)
./build/debug/clack_server --port 7200 --local

# Terminal 2: the first user. Clack opens on its welcome screen.
./build/debug/clack

# Terminal 3: a second user on the same machine needs its own data folder
./build/debug/clack --data-dir /tmp/clack-bob
```

The welcome screen asks for the server (`127.0.0.1:7200`), a user name
and a password. Choose **Create an account** to register the name, or sign
in if it already exists. The hub sends back a signed session token. The
client keeps it in the macOS Keychain and remembers the account, so later
starts open straight into your channels and DMs. The token is renewed as
you use it; **Sign out** revokes it on the hub. A forgotten password is
reset with a one-time code from the hub's operator
(`clack_server --reset-code <name>`, see below). Everyone starts in
`#general`. Click your name at the bottom of the sidebar (or press
Cmd/Ctrl+,) to set a display name, status, bio and profile picture. See
[`documentation/auth_and_profiles.md`](documentation/auth_and_profiles.md).

To chat across a LAN, start the hub without `--local` and use its IP address.

> **macOS note:** avoid ports 5000 and 7000. The AirPlay Receiver uses them by
> default.

### Load testing

```sh
# Hub with limits raised for bots (the defaults are for humans)
./build/release/clack_server --port 7200 --rate-burst 1000 --rate-per-sec 1000 \
    --register-burst 1000 --register-per-sec 1000

# 50 bots, 5 channels, a post every 100 ms per bot; alice is invited to all
./build/release/clack_loadgen --bots 50 --channels 5 --interval-ms 100 --invite alice

# Measure frame cost while it runs (scrolls through history as it goes)
./build/release/clack --name alice --channel <prefix>-0 --bench-frames 3000

# Part 7 wire framing throughput (> 6M frames/sec) & 10k switches / 50k messages stress test
./build/release/test_bench_part7
./build/debug/test_bench_part7   # same stress test under ASan + UBSan

# Measure cold-start to first interactive frame and RSS
./build/release/clack --bench-startup --no-keychain
```

### Controls

| Key / action | Does |
| ------------ | ---- |
| Cmd/Ctrl+, or **Themes** in sidebar | Open Preferences (VS Code themes, Display, Profile, Audio/Cam, Account) |
| Cmd/Ctrl + / Cmd/Ctrl - / Cmd/Ctrl 0 | Zoom text (75%–150%) / reset zoom |
| Click a channel, or Alt+↑ / Alt+↓ | Switch channel |
| Cmd/Ctrl+N, or `+` in the sidebar | Create a channel |
| Cmd/Ctrl+I, or **Invite** in the header | Invite a user to the current channel |
| Enter / Shift+Enter | Send (or confirm a dialog) / insert newline in composer |
| Escape | Close the dialog, or clear the selection |
| ← / → / Home / End, Backspace / Delete | Edit the input line |
| Shift + ← / → / Home / End, Cmd/Ctrl+A | Select text in the input line (typing replaces it) |
| Click / drag / double-click / triple-click in the input | Place the cursor / select / select a word / select all; Shift+click extends |
| Cmd/Ctrl+V | Paste (preserves newlines in multi-line composers) |
| Drag over messages | Select text (drag past the top or bottom edge to scroll) |
| Double-click / triple-click a message | Select a word / the whole message |
| Cmd/Ctrl+C | Copy the selection: message text (emoji copy as emoji) or input text |
| Cmd/Ctrl+X | Cut the selected input text |
| Mouse wheel / trackpad | Scroll history (older pages load automatically) |
| Cmd/Ctrl+O, or `+` in the composer | Attach a file (up to 25 MB) |
| `Aa` / `</>` / `@` in the composer | Toggle formatting bar / insert code block / insert `@` mention |
| Video / Mic icons in the composer | Start/toggle video or voice call / mute microphone |
| Drag a file onto the window | Attach it to the current channel |
| **Play** / click a video | Play or pause audio and video |
| Click the progress bar | Seek |
| **Save** | Save an attachment (asks where) |
| Cmd/Ctrl+E, or smiley icon in the composer | Emoji picker (the last tab holds custom emotes and **Add emote...**) |
| Type `:` and 2+ letters | Shortcode suggestions: ↑ / ↓, Tab or Enter to insert, Escape to dismiss |
| Hover a message, **+ React** | React with the picker; click a reaction chip to toggle yours |
| Cmd/Ctrl+F, or **Search** in the header | Search the local history: ↑ / ↓ to pick, Enter or click to jump to the message |
| **Members** in the header | List members; the creator can **Remove** one; anyone can **Leave channel** (not DMs or #general) |

Channel names are normalized as you type them in the dialog: `#My Team`
becomes `my-team`.

### Client options

```
--name <user>            1-32 of A-Z a-z 0-9 . _ - (optional: without it, the last
                         account that signed in, or the welcome screen)
--server <host:port>     Hub address (default 127.0.0.1:7200; IPv6 as [::1]:7200)
--tls                    Connect with TLS 1.3 (certificate checked against the system store)
--tls-ca <file>          TLS with this CA bundle instead (self-signed hubs; implies --tls)
--channel <name>         Channel to open at startup (default general)
--db <path>              Local cache, requires --name (default: clack-<name>@<host>-<port>.db
                         in the data directory; one file per account and server).
                         Attachments are cached next to it in <path>-media/
--data-dir <dir>         Data directory instead of the OS app-data folder (local
                         histories and the remembered account)
--font <path.ttf>        Use a specific font
--screenshot <file.bmp>  Render ~1.5 s, save a screenshot and exit (headless smoke test)
--bench-frames <n>       Profiling: redraw n frames non-stop while scrolling the feed,
                         log frame timing and text-cache stats, exit
--bench-startup          Measure cold-start to first interactive frame, log RSS and atlas
                         batch stats, exit
--no-keychain            Keep the session in memory only (password asked every start).
                         The local cache is then encrypted with a per-launch key, so
                         it is rebuilt from the hub at every start
--forget-hub-key         Trust a new hub identity key once (after a confirmed reinstall)
```

### Hub options

`clack_server --help` lists every setting; each one is a flag, a `CLACK_*`
environment variable and a TOML key (see
[`deploy/clack-server.toml.example`](deploy/clack-server.toml.example)). The
most used:

```
--config <file.toml>    Read settings from a TOML file (or CLACK_CONFIG)
--port <n>              Listen port (default 7200)
--bind <addr>           Listen address (default :: = IPv4 + IPv6)
--local                 Bind loopback only
--registration <mode>   open | invite_only | closed (default invite_only)
--tls-cert/--tls-key    Serve TLS 1.3 with these PEM files
--admin-port <n>        Serve /healthz and /metrics on 127.0.0.1:<n>
--db / --blob-dir / --seg-dir   Storage paths
```

Commands (each runs and exits; safe while the hub is running):

```
--create-invite [--expires 7d] [--max-uses 1]   Print a new invite code and link
--list-invites / --revoke-invite <code>
--reset-code <name>     One-time password reset code (valid 1 hour)
--backup <dir> / --verify-backup <dir>
```

`./run.sh` starts its hub with `--registration open` for local testing.

### Emoji load test (Part 4)

```sh
# Emoji-heavy posts (ZWJ, flags, RTL, jumbo) with reactions, plus 25
# custom emotes registered from an image (loadgen uploads the file as is, so
# it must already fit: <= 128x128, <= 64 frames, <= 256 KB. The app's
# "Add emote..." accepts any PNG/JPEG/GIF/WebP up to 1 MB and resizes it.)
./build/release/clack_loadgen --bots 6 --channels 1 --emoji 1 \
    --emote-file party.gif --emotes 25 --invite alice
# Walls of 60 emotes per post: the "500 emotes on screen" benchmark
./build/release/clack_loadgen --bots 4 --channels 1 --messages 30 --emoji 2 \
    --emote-file party.gif --emotes 30 --invite alice --prefix wall
./build/release/clack --name alice --channel wall-0 --bench-frames 600
```

## Upgrading from Part 1 or Part 2

A Part 1 history file opened with `--db` is migrated in place. The old
peer-to-peer messages are kept in a `p2p_messages_v1` table but are not shown.
A database belongs to one account on one server: opening it with a different
`--name` or `--server` is refused.

Part 2 databases (client and hub) are migrated in place to add attachment
columns, and Part 3 databases gain the `emotes` and `reactions` tables.
Each Part speaks a new protocol version (v12 for Part 13), so upgrade the hub
and the clients together.

Part 13 changes the hub's default registration to **invite-only**. To keep
an existing hub open, start it with `--registration open` (or set it in the
TOML file). Otherwise, create invites with `clack_server --create-invite`.

Part 5 adds passwords. An account created before Part 5 keeps its user id,
channels and history: the first time you start the upgraded client, choose
a password in the dialog. The client proves it owns the account with its
old token, which is then deleted from the local database.

Part 10 encrypts the local cache. The first start after upgrading converts
an existing plaintext cache in place (`VACUUM INTO` the encrypting VFS);
group history sent before Part 10 stays readable.

## Known limitations

* Emoji in user and channel names show in monochrome (or as a box): only
  message bodies, the composer, reactions, the picker and suggestions use
  the color emoji path. Bidi is word-level (see
  [`documentation/text_rendering.md`](documentation/text_rendering.md#8-known-limitations)).

* The keychain is used on macOS only. On other systems the session lives
  in memory and the password is asked for at every start.
* The hub's identity key is trusted on first use. Compare the fingerprint
  in the sign-in dialog with the hub operator to rule out interception on
  that very first connection. A later change is refused.
* No password change or account deletion yet. Avatar crops are always
  centered.
* Channels cannot be deleted yet (they can be left, and creators can
  remove members). The UDP call relay is IPv4-only (chat works over IPv6).
* The encrypted cache does not detect a whole-file rollback to an older
  copy, and the hub still accepts plaintext messages in named channels from
  older clients and `loadgen`. See
  [`documentation/sender_keys.md`](documentation/sender_keys.md#known-limitations).
* Attachments: the hub has no storage quota or garbage collection, and
  neither does the client cache. Transfers restart from zero after a
  dropped connection. One file plays at a time. See
  [`documentation/media_pipeline.md`](documentation/media_pipeline.md#7-known-limitations).

## License

Clack is released under the [MIT License](LICENSE). The vendored
[`third_party/clay.h`](third_party/clay.h) keeps its own zlib/libpng
license, stated at the end of that file.
