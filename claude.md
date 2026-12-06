# CLAUDE.md — Anti-Electron Native Chat Client (C11)

## Project Overview
This repository is a lightweight, native desktop chat client written in **C11** designed to replace Electron-based chat apps with low memory usage and high frame rates.

- **Roadmap:** Follow `project.md` strictly. Complete one Part at a time; do not build features from future Parts unless explicitly requested.
- **Core Stack:** C11, SDL3 (windowing, input, audio, camera), Clay (single-header UI layout), SQLite (local storage), libsodium / mbedTLS (crypto & TLS), Arena Allocators (frame-level UI memory).

---

## 1. Security-First Rules (Highest Priority)
Security overrides convenience, speed of implementation, and cleverness. If a change introduces ambiguity around memory safety or untrusted input, stop and redesign it.

### Memory & String Safety
- **Banned functions:** Never use `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`, `scanf("%s")`, `atoi`, or `atol`.
- **Safe replacements:** Use length-bounded operations (`snprintf`, `memcpy` with explicit bounds checks, `strtol`/`strtoll` with `errno` checks) and custom length-tracked string slices (`StrSlice { const char *ptr; size_t len; }`).
- **Explicit initialization:** Always zero-initialize structs on creation (`MyStruct s = {0};`).
- **Ownership & cleanup:** Every heap allocation must have a single, obvious owner. Set pointers to `NULL` immediately after `free()`. Prefer **Arena Allocators** for per-frame UI data to eliminate manual `free()` bugs.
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
  `-Wall -Wextra -Werror -Wshadow -Wconversion -fsanitize=address,undefined`
- Do not silence compiler warnings with blind casts; fix the underlying type mismatch.

---

## 2. Human Readability & Clean Code Standards
The author reviews all code rather than writing it by hand. Optimize for **effortless human reading**.

### Structure & Functions
- **Keep functions small:** Aim for under 40–50 lines per function. If a function does two distinct things, split it.
- **Guard clauses first:** Handle error conditions and invalid arguments at the top of the function with early returns to keep the main logic flat (avoid deep `if/else` nesting).
- **Single-exit cleanup:** For functions managing multiple resources (files, sockets, heap buffers), use the standard C `goto cleanup;` pattern so deallocation happens in one predictable place.
- **No clever C tricks:** Avoid complex multi-line macros, nested ternary operators, pointer arithmetic where array indexing is clearer, and hidden side effects inside `if (...)` conditions.

### Naming & Types
- **Explicit types:** Always use `<stdint.h>` (`uint8_t`, `int32_t`, `uint64_t`), `size_t`, and `<stdbool.h>`. Avoid ambiguous `int` or `long` for sizes and protocol fields.
- **Module-prefixed functions:** `module_action_subject()` — e.g., `net_send_frame()`, `db_insert_message()`, `ui_render_sidebar()`.
- **Structs & Enums:** `PascalCase` for typedefs (`ChatMessage`, `FrameArena`), `UPPER_SNAKE_CASE` for constants and enum values (`NET_ERR_TIMEOUT`, `MAX_CHANNEL_NAME`).
- **Booleans:** Name clearly as predicates (`is_connected`, `has_unread`, `should_quit`).

### Comments & Headers
- **Comment *why*, not *what*:** Explain invariants, security assumptions, and non-obvious protocol rules. Do not write comments that restate the C syntax.
- **Clean headers (`.h`):** Expose only the public API of a module. Keep internal helper functions `static` inside the `.c` file.

---

## 3. Project Directory Structure
Keep files strictly organized by responsibility. Do not dump unrelated logic into `main.c`.

```text
.
├── CLAUDE.md               # This file (coding, security, and workflow rules)
├── project.md              # Phased implementation roadmap (Parts 1–6+)
├── CMakeLists.txt          # Build config with Debug (ASan/UBSan) & Release profiles
├── src/
│   ├── main.c              # Entry point only: init subsystems, run loop, shutdown
│   ├── core/               # Foundational utilities (zero UI/network dependencies)
│   │   ├── arena.h/.c      # Frame and persistent arena allocators
│   │   ├── str.h/.c        # Safe length-tracked string slices & UTF-8 validation
│   │   ├── log.h/.c        # Structured, thread-safe logging
│   │   └── queue.h/.c      # Thread-safe ring buffer (UI <-> Network thread)
│   ├── crypto/             # Encryption, hashing, and session tokens
│   │   ├── crypto.h/.c     # libsodium/mbedTLS wrappers
│   │   └── auth.h/.c       # Auth tokens & OS keychain hooks (Part 5)
│   ├── net/                # Networking & wire protocol
│   │   ├── protocol.h/.c   # Packet framing, serialization, strict bounds checks
│   │   ├── transport.h/.c  # TLS/TCP socket abstraction & background I/O thread
│   │   └── calls.h/.c      # Real-time audio/video transport (Part 6)
│   ├── db/                 # Local persistence
│   │   ├── db.h/.c         # SQLite connection, migrations, prepared statements
│   │   └── schema.sql      # Embedded or loaded SQLite schema
│   ├── media/              # Asset decoding & caching (Parts 3–5)
│   │   ├── cache.h/.c      # SHA-256 disk cache & LRU GPU texture cache
│   │   ├── image.h/.c      # Worker-thread image decoding
│   │   ├── audio.h/.c      # Audio clip playback & mic capture
│   │   └── video.h/.c      # Video thumbnail & frame decoding
│   └── ui/                 # SDL3 + Clay presentation layer
│       ├── app.h/.c        # Top-level UI state & event dispatch
│       ├── theme.h         # Colors, spacing, font sizes
│       ├── text.h/.c       # Text measurement, HarfBuzz/emoji shaping (Part 4)
│       └── components/     # Modular Clay UI widgets
│           ├── sidebar.h/.c
│           ├── chat_feed.h/.c
│           ├── input_bar.h/.c
│           └── modals.h/.c
├── server/                 # Lightweight C relay/hub server (Part 2+)
│   ├── main.c
│   └── ...
├── tests/
│   ├── unit/               # Pure unit tests (arena, protocol, str, db)
│   ├── integration/        # Multi-client local network tests
│   └── fuzz/               # Fuzz targets for protocol & media parsers
├── docs/                   # Knowledge documentation required by project.md
│   ├── architecture.md
│   ├── protocol_v1.md
│   └── ...
└── third_party/            # Vendored single-header libs (e.g., clay.h)