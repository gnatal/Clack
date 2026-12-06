# Clack Architecture (Part 1: P2P Direct Messages)

## 1. Threads and ownership

Clack runs three threads. No mutable state is shared between them: they
exchange **messages** through bounded, mutex-protected queues
(`core/queue.c`). Each item is copied in by value, and any heap buffer it
carries changes owner with it.

```
                    ┌───────────────────────── Main thread ─────────────────────────┐
  SDL events ──────▶│ app_handle_sdl_event ─┐                                       │
                    │                       ▼                                       │
  NetEvent queue ──▶│ app_drain_net_events → AppState (sole owner) → ui_build_layout │──▶ GPU
                    │                       │                   (Clay, read-only)   │
                    └───────────┬───────────┴──────────────────────┬────────────────┘
                                │ NetCommand queue                 │ StoreCommand queue
                                ▼                                  ▼
               ┌──── Network thread (transport.c) ────┐   ┌── Store thread (store.c) ──┐
               │ poll() on wake-pipe + listen + peer  │   │ owns DbContext (SQLite)     │
               │ framing → handshake → decrypt → parse│   │ batches inserts in one txn  │
               └──────────────────────────────────────┘   └─────────────────────────────┘
```

| Thread  | Owns                                                       | Blocks on                         |
| ------- | ---------------------------------------------------------- | --------------------------------- |
| Main    | `AppState`, SDL window and renderer, fonts, Clay, arenas   | `SDL_WaitEventTimeout` only       |
| Network | Sockets, `CryptoSession`, 64 KiB RX and 256 KiB TX buffers | `poll()` (woken by a self-pipe)   |
| Store   | `DbContext` (SQLite handle and prepared statements)        | `queue_pop_wait`                  |

**The main thread never blocks on I/O.** It only uses the non-blocking
`queue_try_*` functions. The one exception is the history load at startup,
which reads the newest 500 rows before the window loop begins. After that, the
`DbContext` is handed to the store thread for good.

### Per-frame data flow

1. `SDL_WaitEventTimeout`: sleep until input or a network wake-up. An idle
   chat uses close to 0% CPU because nothing renders while nothing changes.
2. `app_drain_net_events`: pop every `NetEvent` and fold it into `AppState`
   (`app_apply_net_event` is the only reducer). Release owned buffers.
3. If `needs_redraw` is set: Clay lays out from `AppState` (read-only),
   `ui_render` draws, then the frame arena is reset.
4. User actions push a `NetCommand` (send text) and a `StoreCommand`
   (persist) and wake the target thread.

### Waking the UI

The network thread calls a `NetWakeFn` after it queues events. `main.c`
implements it with an atomic "already pending" flag and one `SDL_PushEvent`.
A burst of 1,000 messages therefore costs one SDL event, not 1,000. The net
module stays SDL-free because the callback is injected.

### Back-pressure (nothing is silently dropped)

* **UI → Net:** `transport_send` returns `ERR_QUEUE_FULL` and the UI keeps the
  draft and shows a notice. The network thread pops commands only while its TX
  buffer can hold a worst-case packet, so memory use stays bounded.
* **Net → UI:** if the event queue is full, the network thread waits in 100 ms
  slices (it gives up only on shutdown). TCP flow control then slows the peer.
* **UI → Store:** on a full queue, the message stays visible but is logged as
  not persisted.

## 2. Memory model

| Tier            | Implementation                    | Lifetime / reset                               | Holds                                         |
| --------------- | --------------------------------- | ---------------------------------------------- | --------------------------------------------- |
| Persistent      | `MainCtx.persistent` (`Arena`)    | Whole run                                      | Clay's internal memory                        |
| View / Channel  | `AppState.view_arena` (~8.3 MiB, derived from protocol limits) | **Compaction**: at 1,000 messages, the newest 500 move to a fresh arena and the old one is freed in one call | `ChatMessage[]` and every author/body string |
| Frame           | `MainCtx.frame` (1 MiB)           | `arena_reset` after each rendered frame        | Formatted timestamps, status strings, `UiCustom` payloads |
| Explicit heap   | `malloc`/`free`, single owner     | Ownership moves with the queue item            | `NetCommand`/`NetEvent`/`StoreCommand` text buffers |
| SQLite          | Owned by the store thread         | Whole run                                      | Durable history (`messages` table, WAL mode)  |

Arena rules (`core/arena.c`):

* One `calloc` per arena. It never grows, so pointers stay valid until reset.
* Allocation returns `NULL` on exhaustion (it never aborts), and size math is
  overflow-checked (`arena_alloc_array`).
* Memory is zeroed on allocation. Only bytes below the high-water mark are
  re-zeroed, so pages that were never used stay uncommitted (16 MiB reserved
  is not 16 MiB resident).

Clay is sized for the view cap: 8,192 elements and 32,768 cached words (~6 MiB).
Each message uses at most 5 elements.

The view arena size is the exact worst case: `APP_MAX_VIEW_MESSAGES` × (max
body + max author + NULs + one `ChatMessage`) + 4 KiB of alignment slack.
History rows loaded from the database that exceed the protocol limits are
skipped, so the bound also holds for a tampered file.

### Text rendering caches

| Cache | Owner | Key | Bound | What it saves |
| ----- | ----- | --- | ----- | ------------- |
| Glyph atlas | SDL_ttf renderer engine | (font, glyph index) | Grows with distinct glyphs | GPU upload: each glyph is rasterised and uploaded **once**. It is cleared only when a font's size changes (real DPI change). |
| `TextCache` (`ui/text_cache.c`) | `UiText` | (font id, exact bytes) | 64 sets × 4 ways = 256 entries, keys ≤ 512 B inline | Shaping (HarfBuzz) and the engine's per-text allocations: unchanged strings reuse their `TTF_Text`. Color is applied at draw time, so it is not in the key. |
| Clay measure cache | Clay | (text contents, config) | `CLAY_MAX_MEASURE_WORDS` | Text measurement during layout |

Measured with `--bench-frames 200` (Release, 5-message history): `TTF_CreateText`
calls drop from 3,201 to 15, user CPU drops ~18%, and GPU texture uploads stay
at ~91 because they are first-use glyph warm-up in both cases.

## 3. Module dependency graph

```
core  ◀── crypto ◀── net
  ▲                   ▲
  ├────── db (db.c, store.c)
  │                   │
  └── ui/input_edit   │      (pure, SDL-free, unit-tested)
          ▲           │
   ui/* (SDL3, Clay) ─┘── ui/app.c is the wiring layer: the only UI file
                          that includes transport.h, db.h and store.h.
   main.c, cli.c ──────── initialise and tear down everything
```

* `core/` depends only on the C standard library plus pthreads.
* `net/` uses `crypto/` and nothing else. `db/` uses only `core/`.
* UI components (`ui/components/*`) read `AppState` and never include db or
  socket headers.

## 4. Security posture (Part 1)

| Risk | Mitigation | Verified by |
| ---- | ---------- | ----------- |
| Huge or zero length prefix | Checked against 65536 before the body is buffered; fixed-size RX buffer | `test_protocol`, `test_p2p` (hostile peers) |
| Non-terminated or overlong strings | Explicit length fields; exact-consumption decoding; bounds-checked reader | `test_protocol` |
| Invalid UTF-8 or control characters | Strict validator (overlong, surrogates, > U+10FFFF); controls rejected | `test_str`, `test_protocol` |
| Eavesdropping or tampering | X25519 + XChaCha20-Poly1305 secretstream (libsodium) | `test_crypto`, `test_p2p` |
| MITM | Safety code shown in the UI for out-of-band comparison | Manual |
| SQL injection | Prepared statements and bound parameters only | `test_db` |
| Path traversal via the name | The display name becomes part of the default DB filename only if it is `[A-Za-z0-9_-]` | Code review |
| Slow handshake holding the slot | 10 s handshake deadline | Code review |
| Secrets in logs | Logs contain lengths and error names only, never bodies or keys | Code review |
| Key material in memory | Kept in `sodium_malloc` (guard pages, wiped on free); the X25519 secret is wiped right after derivation | Code review |

### Known limitations (deliberately deferred)

* IPv4 only, one peer at a time, no NAT traversal (localhost or LAN only).
* No delivery receipts: "sent" means "accepted by the local transport".
* Unauthenticated key exchange (see the safety code). Identity keys come in Part 5.
* The view shows the newest 1,000 messages. Virtualized scrolling over full
  history is Part 2.
* Copy and cut act on the whole input line (no text selection yet).
