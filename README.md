# Clack

A lightweight native desktop chat client in C11 (SDL3 + Clay + SQLite +
libsodium), built as an alternative to Electron chat apps.

**Status:** Part 1 is done: encrypted 1-to-1 direct messages over TCP with local history.
See [`docs/architecture.md`](docs/architecture.md) and
[`docs/protocol_v1.md`](docs/protocol_v1.md).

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
```

## Run two peers on one machine

Open two terminals in the repository root.

```sh
# Terminal 1: Alice waits for a connection
./build/debug/clack --name alice --listen 7100 --db alice.db

# Terminal 2: Bob dials Alice (keeps retrying every 2 s until she is up)
./build/debug/clack --name bob --connect 127.0.0.1:7100 --db bob.db
```

> **macOS note:** avoid ports 5000 and 7000. The AirPlay Receiver uses them by
> default (System Settings → General → AirDrop & Handoff).

To chat across a LAN, replace `127.0.0.1` with Alice's IP address. Her
firewall must allow the port.

Both windows show the same **safety code** in the top bar. If the codes
differ, someone is intercepting the connection.

### Controls

| Key | Action |
| --- | ------ |
| Enter | Send |
| ← / → / Home / End | Move the cursor |
| Backspace / Delete | Delete a character |
| Cmd/Ctrl+V | Paste (newlines become spaces) |
| Cmd/Ctrl+C, Cmd/Ctrl+X | Copy / cut the whole input line |
| Mouse wheel / trackpad | Scroll history |

### Options

```
--name <display name>    1-32 bytes of UTF-8, no control characters (required)
--listen <port>          Accept one peer on this port
--connect <host:port>    Dial a peer
--db <path>              History file (default: per-name file in the user data dir)
--font <path.ttf>        Use a specific font
--screenshot <file.bmp>  Render ~1.5 s, save a screenshot and exit (headless smoke test)
--bench-frames <n>       Profiling: redraw n frames non-stop (vsync off), log timing and
                         text-cache stats, exit
```

History persists: close both windows, start them again, and earlier messages
reappear.
