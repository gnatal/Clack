# Clack

A lightweight native desktop chat client in C11 (SDL3 + Clay + SQLite +
libsodium), built as an alternative to Electron chat apps.

**Status:** Part 2 is done: a C hub server with channels, invites, presence,
unread counts, offline backfill and a virtualized 3-pane UI.
See [`docs/architecture.md`](docs/architecture.md),
[`docs/server_architecture.md`](docs/server_architecture.md),
[`docs/protocol_v2.md`](docs/protocol_v2.md) and
[`docs/db_schema.md`](docs/db_schema.md).

## Dependencies (macOS / Homebrew)

```sh
brew install cmake pkgconf sdl3 sdl3_ttf libsodium sqlite
```

Clay v0.14 is vendored in `third_party/clay.h`.

## Build and test

```sh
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
```

## Run a hub and two clients on one machine

Open three terminals in the repository root.

```sh
# Terminal 1: the hub (stores everything in clack-server.db)
./build/debug/clack_server --port 7200 --local

# Terminals 2 and 3: two users
./build/debug/clack --name alice --server 127.0.0.1:7200
./build/debug/clack --name bob   --server 127.0.0.1:7200
```

The first time a name connects, the hub registers it and hands the client a
session token, which the client keeps in its local database. After that,
only that client can use the name. Everyone starts in `#general`.

To chat across a LAN, start the hub without `--local` and use its IP address.

> **macOS note:** avoid ports 5000 and 7000. The AirPlay Receiver uses them by
> default.

### Load testing

```sh
# Hub with limits raised for bots (the defaults are for humans)
./build/release/clack_server --port 7200 --rate-burst 1000 --rate-per-sec 1000

# 50 bots, 5 channels, a post every 100 ms per bot; alice is invited to all
./build/release/clack_loadgen --bots 50 --channels 5 --interval-ms 100 --invite alice

# Measure frame cost while it runs (scrolls through history as it goes)
./build/release/clack --name alice --channel <prefix>-0 --bench-frames 3000
```

### Controls

| Key / action | Does |
| ------------ | ---- |
| Click a channel, or Alt+↑ / Alt+↓ | Switch channel |
| Cmd/Ctrl+N, or `+` in the sidebar | Create a channel |
| Cmd/Ctrl+I, or **Invite** in the header | Invite a user to the current channel |
| Enter | Send (or confirm a dialog) |
| Escape | Close the dialog |
| ← / → / Home / End, Backspace / Delete | Edit the input line |
| Cmd/Ctrl+V | Paste (newlines become spaces) |
| Cmd/Ctrl+C, Cmd/Ctrl+X | Copy / cut the whole input line |
| Mouse wheel / trackpad | Scroll history (older pages load automatically) |

Channel names are normalized as you type them in the dialog: `#My Team`
becomes `my-team`.

### Client options

```
--name <user>            1-32 of A-Z a-z 0-9 . _ - (required)
--server <host:port>     Hub address (default 127.0.0.1:7200)
--channel <name>         Channel to open at startup (default general)
--db <path>              Local cache (default: clack-<name>@<host>-<port>.db in the
                         user data directory; one file per account and server)
--font <path.ttf>        Use a specific font
--screenshot <file.bmp>  Render ~1.5 s, save a screenshot and exit (headless smoke test)
--bench-frames <n>       Profiling: redraw n frames non-stop while scrolling the feed,
                         log frame timing and text-cache stats, exit
```

### Hub options

```
--port <n>          Listen port (default 7200)
--db <path>         Hub database (default clack-server.db, created with mode 0600)
--local             Bind 127.0.0.1 only
--rate-burst <n>    Per-user token bucket size (default 20)
--rate-per-sec <n>  Per-user refill rate (default 5)
```

## Upgrading from Part 1

A Part 1 history file opened with `--db` is migrated in place. The old
peer-to-peer messages are kept in a `p2p_messages_v1` table but are not shown.
A database belongs to one account on one server: opening it with a different
`--name` or `--server` is refused.

## Known limitations

* **The session token is stored in the local database file** (mode 0600, the
  user's account only). Moving it to the OS keychain is Part 5. Until then,
  anyone who can read that file can sign in as you.
* No passwords: whoever registers a name first owns it (Part 5).
* The hub's identity is not pinned. Compare the safety code in the channel
  header with the hub operator to rule out interception.
* Channels cannot be left or deleted yet. IPv4 only.
