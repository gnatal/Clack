# CLAUDE.md — Anti-Electron Native Chat Client (C11)

## Project Overview
This repository is a lightweight, native desktop chat client written in **C11** designed to replace Electron-based chat apps with low memory usage and high frame rates.

- **Core Stack:** C11, SDL3 (windowing, input, audio, camera), Clay (single-header UI layout), SQLite (local storage), libsodium / mbedTLS (crypto & TLS), Arena Allocators (frame-level UI memory).
- **Execution Rule:** [`release_1.md`](release_1.md) is the only task list. Work on one task at a time and do not build other tasks from the list unless explicitly requested. Tick a task when it is built, tested and documented. "Part N" labels in this file, the code and the docs name finished phases of the old roadmap (`git show 6b073cb:roadmap.md`).

---

## 1. Security-First Rules (Highest Priority)
Security overrides convenience, speed of implementation, and cleverness. If a change introduces ambiguity around memory safety or untrusted input, stop and redesign it.

### Memory & String Safety
- **Banned functions:** Never use `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`, `scanf("%s")`, `atoi`, or `atol`.
- **Safe replacements:** Use length-bounded operations (`snprintf`, `memcpy` with explicit bounds checks, `strtol`/`strtoll` with `errno` checks) and length-tracked slices (`StrSlice` / `ByteSlice`).
- **Explicit initialization:** Zero-initialize structs on creation (`MyStruct s = {0};`).
- **Ownership & cleanup:** Every heap allocation must have a single, obvious owner. Set pointers to `NULL` immediately after `free()`. Prefer Arena Allocators for UI and view data to minimize manual `free()` bugs.
- **Integer overflow:** Check for overflow before computing buffer sizes (e.g., `count * sizeof(T)` or `width * height * 4` for images).

### Untrusted Input & Network Boundaries
- **Treat all network packets, files, and media as hostile.**
- **Frame caps:** Validate length prefixes against a strict maximum constant (e.g., `MAX_TEXT_FRAME_BYTES = 65536`) *before* allocating memory.
- **UTF-8 validation:** Validate all incoming text as well-formed UTF-8 before storing or passing to the renderer.
- **Path traversal:** Never use remote filenames when writing to disk. Store cached media/avatars using their SHA-256 hex digest.
- **Media bombs:** Check image/video dimensions before allocating pixel buffers. Cap maximum resolution and file size.

### Database & Cryptography
- **SQLite:** Strictly use parameterized prepared statements (`sqlite3_prepare_v2` + `sqlite3_bind_*`). Never build SQL strings with `snprintf`.
- **No custom crypto:** Never roll custom encryption, hashing, or PRNGs. Use `libsodium` or `mbedTLS` exclusively.
- **Secrets:** Never log passwords, session tokens, or private keys. Never store plaintext credentials in config files.

### Mandatory Verification
- Every build and test run during development must pass with:
  `-Wall -Wextra -Werror -Wshadow -Wconversion -Wswitch -fsanitize=address,undefined`
- Do not silence compiler warnings with blind casts; fix the underlying type mismatch.

---

## 2. Architecture & Memory Model

### Unidirectional Event Loop (Threading & Ownership)
Eliminate shared mutable state across threads. A single `AppState` is owned exclusively by the Main Thread; background threads communicate only via thread-safe queues.

1. **Main Thread (UI + State Controller):** Owns `AppState`, runs the SDL3 event loop, lays out Clay UI, and renders to the GPU. **Never** blocks on network or disk I/O.
2. **Network Thread (I/O Loop):** Runs a blocking `poll`/`epoll`/`kqueue` loop over TLS sockets, validates packet framing, and pushes parsed `AppEvent` items to the inbound queue.
3. **Worker Thread Pool (Part 3+):** Handles heavy CPU work (image/video decoding, SHA-256 hashing, large SQLite queries) off the UI thread.

**Per-Frame Data Flow:**
1. **Drain `EventQueue`:** Pull completed `AppEvent` items from Network/Worker threads.
2. **Reduce State:** A single `app_apply_event(&state, &evt)` function mutates `AppState`.
3. **Render:** SDL3 + Clay read `AppState` (read-only) to draw the frame.
4. **Push `CommandQueue`:** User actions push `NetCommand` / `WorkerCommand` items to outbound queues and wake the relevant thread.

### 3-Tier Arena Memory Strategy
Split allocations by lifetime instead of calling `malloc`/`free` per UI node or string:

| Tier | Lifetime | Reset Trigger | Typical Usage |
| :--- | :--- | :--- | :--- |
| **Persistent Arena** | Entire app run | App shutdown | Config, font handles, ring buffers, core module contexts. |
| **View / Channel Arena** | Active channel | Switching channels | Loaded message list for the active view, member list cache. |
| **Frame Arena** | Single frame (~8–16ms) | End of every frame | Clay layout strings, formatted timestamps, temporary UI state. |
| **Explicit Heap / LRU** | Variable | Eviction / Ref-count | Decoded GPU textures, audio buffers, large file chunks (Part 3+). |

### Strict Module Dependency Rules
Enforce a one-way dependency graph so modules stay independently testable:
- **`core/`** (`arena`, `str`, `queue`, `log`, `err`) — depends on **nothing** (C11 stdlib only).
- **`platform/`** (`plat_net`, `plat_fs`, `plat_paths`, `plat_proc`, `plat_time`, `plat_idle`, `plat_url_scheme`, `plat_toast`, `plat_acl_win`, `plat_reload`) — depends on `core/` only. New OS-specific code (`<windows.h>`, `<winsock2.h>`, `<sys/socket.h>`, `<sys/mman.h>`...) goes here. Outside it, only the per-OS `crypto/keychain_*.c` backends, `ui/platform/os_notify.c`, and small `#if`-guarded fallbacks such as `core/bigbuf.c` touch OS headers. Sockets stay plain `int` everywhere; only `plat_net.c` converts to Windows `SOCKET`.
- **`crypto/`**, **`db/`**, **`net/`**, **`media/`** — may depend on `core/` and `platform/`, **never** on `ui/` or each other (except `net/` using `crypto/` for TLS).
- **`ui/`** — may read `AppState` and `core/`, **never** `#include`s `db.h`, `sqlite3.h`, or socket headers.
- **`main.c` / `app.c`** — the only layer allowed to wire all subsystems together.

---

## 3. Human Readability & C11 Coding Patterns
The author reviews all code rather than writing it by hand. Optimize for **effortless human reading**.

### Tagged Unions (Events, Commands, Packets)
Use tagged unions for all cross-thread messages and protocol frames. Combined with `-Wswitch`, the compiler catches unhandled enum cases at build time.

```c
typedef enum {
    CMD_CONNECT,
    CMD_SEND_TEXT,
    CMD_DISCONNECT,
} NetCommandType;

typedef struct {
    NetCommandType type;
    union {
        struct { char host[256]; uint16_t port; } connect;
        struct { uint64_t channel_id; StrSlice text; } send_text;
    } data;
} NetCommand;
```

### Explicit Error Handling (`ErrCode` + `goto cleanup`)
Never return magic `-1` integers or silently ignore failures. Fallible functions return a typed `ErrCode` enum, write results via out-pointers, handle invalid arguments with guard clauses at the top, and release resources at a single `cleanup:` label.

```c
typedef enum {
    ERR_OK = 0,
    ERR_INVALID_ARG,
    ERR_OUT_OF_MEMORY,
    ERR_FRAME_TOO_LARGE,
    ERR_INVALID_UTF8,
    ERR_IO,
} ErrCode;
```

### Opaque Pointers for Encapsulation
Keep headers minimal so implementation details (`sqlite3 *`, `mbedtls_ssl_context`) never leak across module boundaries. Destructors take a double pointer (`T **`) and null out the caller's pointer automatically.

```c
// In db.h
typedef struct DbContext DbContext;
ErrCode db_open(const char *path, DbContext **out_db);
void    db_close(DbContext **db); // Frees and sets *db = NULL
```

### Length-Tracked Slices
Avoid raw null-terminated `char *` across module boundaries. Use non-owning slices for bounds-safe, zero-copy parsing:

```c
typedef struct { const char *ptr;    size_t len; } StrSlice;
typedef struct { const uint8_t *ptr; size_t len; } ByteSlice;
```

### Clean Code & Naming Conventions
- **Small functions:** Aim for under 40–50 lines per function. Split functions that do two distinct jobs.
- **No clever C tricks:** Avoid complex multi-line macros, nested ternaries, pointer arithmetic where indexing is clearer, and side effects inside `if (...)`.
- **Explicit types:** Use `<stdint.h>` (`uint8_t`, `int32_t`, `uint64_t`), `size_t`, and `<stdbool.h>`.
- **Naming:**
  - Functions: `module_action_subject()` (e.g., `net_send_frame()`, `db_insert_message()`).
  - Types: `PascalCase` (`ChatMessage`, `FrameArena`).
  - Constants & Enums: `UPPER_SNAKE_CASE` (`NET_ERR_TIMEOUT`, `MAX_CHANNEL_NAME`).
  - Booleans: clear predicates (`is_connected`, `has_unread`, `should_quit`).
- **Comments & `NOTES.md`:** Keep `.c`, `.h`, and `.m` files comment-free (outside `third_party/`). Document *why* (invariants, security assumptions, non-obvious behavior) in that folder's `NOTES.md`, anchored by filename and symbol name. Keep internal helpers `static` inside `.c` files.
- **UI controls:** Prefer icons and text over buttons in the UI. Navigation and actions in panels (sidebars, lists, headers) are icon + label rows or bare icons; reserve filled buttons for dialog actions (Save, Cancel, Confirm).
- **UI hover:** Hover should only highlight the current item. Always test hover against the element's own `Clay_ElementId` with `Clay_PointerOver(id)` (never `Clay_Hovered()` before `CLAY(...)` or inside a `CLAY({...})` declaration, where it checks the parent container or an unconfigured anonymous ID).

---

## 4. Project Directory Structure
Keep files strictly organized by responsibility. Do not dump unrelated logic into `main.c`.

```text
.
├── CLAUDE.md               # This file (rules, architecture, code style, layout)
├── release_1.md            # The only task list
├── CMakeLists.txt          # Build config with Debug (ASan/UBSan) & Release profiles
├── src/
│   ├── main.c              # Entry point only: init subsystems, run loop, shutdown
│   ├── core/               # Foundational utilities (zero UI/network dependencies)
│   │   ├── arena.h/.c      # Persistent, View, and Frame arena allocators
│   │   ├── err.h           # Shared ErrCode enum
│   │   ├── str.h/.c        # StrSlice, ByteSlice, and UTF-8 validation
│   │   ├── log.h/.c        # Structured, thread-safe logging
│   │   └── queue.h/.c      # Thread-safe ring buffer (UI <-> Network/Worker)
│   ├── platform/           # OS wrappers (Part 17): sockets/WSAPoll, files/mmap, user dirs,
│   │                       #   process spawn, time, idle time, clack:// registration
│   ├── crypto/             # Encryption, hashing, and session tokens
│   │   ├── crypto.h/.c     # libsodium/mbedTLS wrappers
│   │   └── auth.h/.c       # Auth tokens & OS keychain hooks (Part 5)
│   ├── net/                # Networking & wire protocol
│   │   ├── protocol.h/.c   # Packet framing, serialization, strict bounds checks
│   │   ├── transport.h/.c  # TLS/TCP socket abstraction & background I/O thread
│   │   └── calls.h/.c      # Real-time audio/video transport (Part 6)
│   ├── db/                 # Local persistence
│   │   ├── db.h/.c         # SQLite opaque context, migrations, prepared statements
│   │   └── schema.sql      # Embedded or loaded SQLite schema
│   ├── media/              # Asset decoding & caching (Parts 3–5)
│   │   ├── cache.h/.c      # SHA-256 disk cache & LRU GPU texture cache
│   │   ├── image.h/.c      # Worker-thread image decoding
│   │   ├── audio.h/.c      # Audio clip playback & mic capture
│   │   └── video.h/.c      # Video thumbnail & frame decoding
│   └── ui/                 # SDL3 + Clay presentation layer
│       ├── app/            # AppState, event reducer, dispatch (app.h/.c) and behavior by feature:
│       │                   #   input/ messaging/ channels/ account/ personal/ calls/ admin/
│       ├── model/          # Pure logic, no window, unit tested headlessly:
│       │                   #   text/ tables/ sync/ personal/ navigation/ layout/ settings/
│       ├── theme/          # Runtime colors and VS Code theme import
│       ├── render/         # Window layout, text, glyph atlas, Clay glue, GPU drawing
│       ├── platform/       # UI-side OS integration: notifications, accessibility
│       └── components/     # Clay UI widgets:
│                           #   chat/ navigation/ panels/ settings/ dialogs/ widgets/
├── server/                 # Lightweight C relay/hub server (Part 2+)
│   └── main.c
├── tests/
│   ├── unit/               # Pure unit tests (arena, protocol, str, db)
│   ├── integration/        # Multi-client local network tests
│   └── fuzz/               # Fuzz targets for protocol & media parsers
├── documentation/          # Knowledge documentation
│   ├── architecture.md
│   └── protocol_v1.md
├── docs/                   # GitHub Pages project site (static HTML/CSS)
└── third_party/            # Vendored single-header libs (e.g., clay.h)
```