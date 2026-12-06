# Clack Client Architecture (Part 2: Channels)

The hub is described in [`server_architecture.md`](server_architecture.md),
the wire format in [`protocol_v2.md`](protocol_v2.md), and both databases in
[`db_schema.md`](db_schema.md).

## 1. Threads and ownership

The client runs three threads. No mutable state is shared between them: they
exchange **messages** through bounded, mutex-protected queues
(`core/queue.c`). Each item is copied in by value, and any heap buffer it
carries changes owner with it.

```
                    ┌──────────────────────────── Main thread ────────────────────────────┐
  SDL events ──────▶│ app_handle_sdl_event / app_handle_click ──┐                         │
                    │                                            ▼                         │
  NetEvent queue ──▶│ app_drain_events ─▶ AppState (sole owner) ─▶ ui_build_layout (Clay) │──▶ GPU
  StorePage queue ─▶│   (reducer)          Directory, MessageWindow   read-only            │
                    │                ◀── app_feed_after_layout (row heights, paging) ─────│
                    └──────────┬─────────────────────────────────────────┬────────────────┘
                               │ NetCommand queue                         │ StoreCommand queue
                               ▼                                          ▼
              ┌──── Network thread (transport.c) ────┐   ┌──── Store thread (store.c) ─────┐
              │ poll() on wake pipe + hub socket      │   │ owns DbContext (SQLite)          │
              │ Link: framing, handshake, decrypt     │   │ batches writes in one txn        │
              │ AUTH, reconnect with saved token      │   │ serves message pages, in order   │
              └───────────────────────────────────────┘   └──────────────────────────────────┘
```

| Thread  | Owns | Blocks on |
| ------- | ---- | --------- |
| Main    | `AppState`, SDL window and renderer, fonts, Clay, arenas | `SDL_WaitEventTimeout` only |
| Network | Socket, `Link` (keys, 64 KiB RX and 256 KiB TX buffers), session token | `poll()` (woken by a self-pipe) |
| Store   | `DbContext` (SQLite handle and prepared statements) | `queue_pop_wait` |

**The main thread never blocks on I/O.** The one exception is startup: before
the window loop, the client reads the directory (users, channels, memberships
and unread counts) from the local DB. After that the `DbContext` belongs to
the store thread for good.

### Per-frame data flow

1. `SDL_WaitEventTimeout`: sleep until input or a wake-up from the network or
   store thread. The wait is 0 when a redraw or an event backlog is pending.
2. `app_drain_events`: fold up to 2,048 `NetEvent`s into `AppState` (the rest
   wait for the next iteration, so a backfill burst cannot freeze a frame),
   then every finished `StorePage`.
3. If `needs_redraw` is set: restore the feed anchor if one is set, then Clay
   lays out from `AppState` (read-only), `ui_render` draws, and the frame
   arena is reset.
4. After present: `ui_feed_layout_info` reports the real heights of the rows
   just drawn, and `app_feed_after_layout` caches them and requests the next
   history page when the viewport nears an edge of the loaded window.

### Client state (`AppState`)

| Field | Module | What it is |
| ----- | ------ | ---------- |
| `dir` | `ui/directory.c` (pure, unit-tested) | Users (by id), channels (sidebar order, with unread counts, last read id and sync state) and memberships. Fixed capacity |
| `window` | `ui/message_window.c` (pure, unit-tested) | The loaded slice of the active channel: at most 1,000 **contiguous** messages, with `has_older` and `has_newer` flags |
| `conn_status`, `notice`, `modal`... | `ui/app.c` | Connection state and UI state |

### Reducer rules (`app.c`)

* **CHANNEL:** upsert it, then SYNC from `last_message_id` unless a SYNC for
  that channel is already in flight. If it is the channel just created
  (`pending_channel`), switch to it.
* **MESSAGE:** dropped if `id <= last_message_id` (duplicate). Otherwise it is
  persisted. In the active channel it is appended to the window (only if the
  window reaches the newest message) and marked read. In other channels it
  bumps the unread count, unless we wrote it.
* **SYNC_DONE:** `has_more` means request the next page; otherwise the
  channel is in sync.
* **DISCONNECTED:** every channel goes back to "not synced" and every user to
  offline. The transport reconnects with the saved token, and the CHANNEL
  bootstrap restarts backfill.

## 2. Virtualized feed (50,000+ messages per channel)

Two layers keep both memory and per-frame cost independent of channel size:

1. **Paging (`MessageWindow` + store pages).** Only up to 1,000 messages are
   in memory. Scrolling within 40 rows of an edge asks the store thread for
   200 more (`DB_PAGE_BEFORE` / `DB_PAGE_AFTER`, an index range scan). The
   window trims 250 rows from the far end in one step. The window is always
   a contiguous id range, and a live message that would leave a gap is not
   inserted: it is already in SQLite and is paged in on scroll.
2. **Virtualization (`virtual_list.c` + `chat_feed.c`).** Of the loaded rows,
   only those within the viewport ± 400 pt become Clay elements. Two
   fixed-height spacers stand in for the rest, so the scroll container keeps
   its full height.

Row heights are cached per message (`ChatMessage.height`, valid for the feed
width it was measured at). Unmeasured rows use an estimate from text length.
When real heights replace estimates, or a page is inserted above the
viewport, the **feed anchor** (the first visible message and its offset)
is captured before the change and restored before the next layout, so the
text under the reader does not jump.

Measured on a 50,000-message channel while scrolling 60 pt per frame through
history (`--bench-frames 3000`, macOS, 120 Hz display):

| Build | Frame interval | Layout + draw per frame |
| ----- | -------------- | ----------------------- |
| Debug (ASan/UBSan) | 8.33 ms (display cap) | 2.10 ms |
| Release | 8.33 ms (display cap) | **0.44 ms** |

## 3. Memory model

| Tier | Implementation | Lifetime / reset | Holds |
| ---- | -------------- | ---------------- | ----- |
| Persistent | `MainCtx.persistent` (`Arena`) | Whole run | Clay's internal memory |
| Directory | `Directory` tables, one `calloc` each at full capacity | Whole run | Users (4,096), channels (256), memberships (32,768) |
| View / Channel | `MessageWindow`: two arenas sized for 1,000 maximum-size messages | `mw_reset` on channel switch. On trim, survivors are copied to the other arena and the old one is reset in one call | `ChatMessage[]`, every author and body string |
| Frame | `MainCtx.frame` (1 MiB) | `arena_reset` after each rendered frame | Formatted strings, row-height arrays, `UiCustom` payloads |
| Explicit heap | `malloc`/`free`, single owner | Ownership moves with the queue item | `NetCommand`/`NetEvent` text, `StorePage` results (freed by the UI after merging) |
| SQLite | Owned by the store thread | Whole run | Durable cache (WAL mode) |

Arena rules (`core/arena.c`): one allocation per arena, which never grows;
allocation returns `NULL` on exhaustion; size math is overflow-checked;
pages never touched stay uncommitted.

Clay is sized for 8,192 elements. With the feed virtualized, the member list
capped at 200 rows and the sidebar at 256 channels, a frame uses a few
hundred elements.

## 4. Module dependency graph

```
core  ◀── crypto ◀── net (protocol, link, transport)
  ▲                   ▲            ▲
  ├────── db (db.c, store.c)       └── server/ (hub, server_db, rate_limit)
  │                   │
  └── ui/{directory, message_window, virtual_list, input_edit}   (pure, SDL-free, unit-tested)
          ▲           │
   ui/* (SDL3, Clay) ─┘── ui/app.c and ui/app_input.c are the wiring layer:
                          the only UI files that use transport.h or store.h.
   main.c, cli.c ──────── initialise and tear down everything
```

* `core/` depends only on the C standard library plus pthreads.
* `ui/components/*` and `ui/view.c` read `AppState` and never include db or
  socket headers.
* The hub reuses `net/link.c` and `net/protocol.c`. Encoding and validation
  are the same code on both ends.

## 5. Security posture (Part 2)

| Risk | Mitigation | Verified by |
| ---- | ---------- | ----------- |
| Impersonation | Hub-issued 32-byte session tokens, stored hashed on the hub; the user id comes from the authenticated session, never from the client | `test_hub` (tokens protect names, wrong token refused) |
| Reading or posting outside your channels | Membership checked on the hub for SEND, SYNC and INVITE; `FORBIDDEN` hides whether a channel exists | `test_hub` (membership enforcement) |
| Flooding | Per-user token bucket shared across connections | `test_rate_limit`, `test_hub` |
| Hostile packets | Length cap before buffering, exact-consumption decoding, direction check, strict UTF-8, ASCII names | `test_protocol`, `test_hub` (packets before AUTH, garbage) |
| Hub memory exhaustion | Fixed tables and buffers, read back-pressure, slow consumers dropped | Code review, `test_hub` load test |
| SQL injection | Prepared statements only, on both sides | `test_db` |
| Path traversal | Default DB file name built only from validated `[A-Za-z0-9._-]` names and host | Code review |
| Secrets in logs | Tokens and bodies never logged; tokens wiped after use | Code review |
| Tampered local DB | Rows re-validated when read; a DB bound to another account or server is refused | `test_db`, manual |

### Known limitations (deliberately deferred)

* **The session token sits in the local DB file** (mode 0600). Moving it to
  the OS keychain is Part 5.
* No passwords: whoever registers a name first owns it. Accounts come in
  Part 5.
* The hub's key is not pinned, so a MITM is detectable only by comparing the
  safety code.
* IPv4 only; TLS certificates and identity keys come with Part 5.
* Copy and cut act on the whole input line (no text selection yet).
* Channels cannot be left or deleted, and the client shows at most 256
  channels.
