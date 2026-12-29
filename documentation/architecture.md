# Clack Client Architecture (Part 7: Binary Wire Protocol & Arena Pipeline)

Overview diagrams: [client ↔ hub architecture](diagrams/architecture.svg),
[message protocol &amp; hub relay](diagrams/message.svg),
[hub database tables](diagrams/database.svg) and [libraries and tools](diagrams/stack.svg).
Every other diagram, from the wire protocol to backups, is listed in [`diagrams/README.md`](diagrams/README.md).

The hub is described in [`server_architecture.md`](server_architecture.md),
the wire format in [`wire_protocol_v2.md`](wire_protocol_v2.md) (Protocol v8,
extending [`protocol_v2.md`](protocol_v2.md)–[`protocol_v7.md`](protocol_v7.md)),
the arena and ring-buffer pipeline in [`memory_arenas.md`](memory_arenas.md),
accounts, the keychain, hub identity
pinning and avatar caching in [`auth_and_profiles.md`](auth_and_profiles.md),
real-time voice/video calls in [`realtime_media.md`](realtime_media.md),
both databases in [`db_schema.md`](db_schema.md), attachments (worker
decoding, caches, playback, codecs) in [`media_pipeline.md`](media_pipeline.md),
and emoji, emotes, bidi and the unified GPU glyph atlas in
[`text_rendering.md`](text_rendering.md).

Part 4 adds `app_emoji.c` to the wiring layer (emotes, reactions, picker,
autocomplete) and `rich_view.c`, which turns message bodies into rich-text
custom elements. It also adds pure, unit-tested modules: `core/unicode`,
`core/emoji_data`, `ui/model/text/rich_text`, `ui/model/layout/atlas_cache`, `ui/model/text/emoji_search` and
`ui/model/tables/emote_table`. `app_internal.h` holds the declarations that need store
types, so components including `app.h` never reach `db/` headers.

Part 5 adds two files to the wiring layer. `app_auth.c` handles the
sign-in dialog, the keychain token and hub identity pinning.
`app_profile.c` handles profile events, avatar textures and the profile
dialog. New modules: `crypto/auth` (Argon2id, signed tokens, Ed25519
hello), `crypto/keychain` (macOS Keychain, Linux Secret Service, Windows
Credential Manager, or a stub), `core/profile`
(shared validation), `media/avatar` (crop, normalize, circle mask) and the
pure `ui/model/tables/avatar_table`. Dialogs can now hold several fields
(`modal_inputs`, Tab moves between them), and a field can be masked
(passwords). The network starts only once there are credentials: a
keychain token at startup, or a password typed into the sign-in dialog.

## 1. Threads and ownership

The client runs four kinds of threads: main, network, store, and (Part 3)
two media workers plus one player thread while a file plays. No mutable
state is shared between them: they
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
| Main    | `AppState`, SDL window and renderer, fonts, Clay, arenas | `SDL_WaitEventTimeout(-1)` when idle (woken by `SDL_PushEvent`) |
| Network | Socket, `Link` (keys, power-of-two 128 KiB RX and 256 KiB TX `RingBuf`s), `SlabRing` text slabs, session token | `poll()` (woken by a self-pipe) |
| Store   | `DbContext` (SQLite handle and prepared statements), `SlabRing` text slab | `queue_pop_wait` |
| Media workers (2) | Nothing long-lived; each job's buffers | `queue_pop_wait` (jobs), file I/O |
| Player  | FFmpeg contexts of the playing file, picture slots | Its own mutex/condition variable |

The network thread also serves the **data link**, a second hub connection
for attachment bytes (`net/transfer.c`). It never hashes or touches the
disk: downloads are handed to a media worker for verification.

**The main thread never blocks on I/O.** The one exception is startup: before
the window loop, the client reads the directory (users, channels, memberships
and unread counts) from the local DB. After that the `DbContext` belongs to
the store thread for good.

### Per-frame data flow

1. `SDL_WaitEventTimeout`: sleep until input or a wake-up from the network or
   store thread. The wait is 0 when a redraw or an event backlog is pending.
2. `app_drain_events`: fold up to 2,048 `NetEvent`s into `AppState` (the rest
   wait for the next iteration, so a backfill burst cannot freeze a frame),
   then every finished `StorePage`, then media worker results (thumbnails
   become textures). The player is ticked, and idle textures are trimmed.
3. If `needs_redraw` is set: restore the feed anchor if one is set, then Clay
   lays out from `AppState` (read-only), `ui_render` draws, and the frame
   arena is reset.
4. After present: `ui_feed_layout_info` reports the real heights of the rows
   just drawn, and `app_feed_after_layout` caches them and requests the next
   history page when the viewport nears an edge of the loaded window. It also
   requests thumbnails for attachments just drawn and marks their textures
   as in use (LRU).

### Client state (`AppState`)

| Field | Module | What it is |
| ----- | ------ | ---------- |
| `dir` | `ui/model/tables/directory.c` (pure, unit-tested) | Users (by id), channels (sidebar order, with unread counts, last read id and sync state) and memberships. Fixed capacity |
| `window` | `ui/model/tables/message_window.c` (pure, unit-tested) | The loaded slice of the active channel: at most 1,000 **contiguous** messages, with `has_older` and `has_newer` flags |
| `media` | `ui/model/tables/media_table.c` (pure, unit-tested) | Per-attachment state and GPU texture, LRU-bounded to 96 MiB |
| `uploads`, `playback` | `ui/app/messaging/app_media.c` | Files being sent (progress) and the one file playing |
| `conn_status`, `modal`... | `ui/app/app.c` | Connection state and UI state |

### Reducer rules (`app.c`)

* **CHANNEL:** upsert it, then SYNC from `last_message_id` unless a SYNC for
  that channel is already in flight. If it is the channel just created
  (`pending_channel`), switch to it.
* **MESSAGE:** dropped if `id <= last_message_id` (duplicate). Otherwise it is
  persisted. In the active channel it is appended to the window (only if the
  window reaches the newest message) and marked read. In other channels it
  bumps the unread count, unless we wrote it.
* **MESSAGE_ACK (Part 7):** reconciles an optimistically rendered outgoing
  message (`client_nonce`) to its authoritative server `message_id` and
  `sent_at_ms` in `MessageWindow`, re-sorting in place and deduplicating if the
  broadcast `MESSAGE` arrived first.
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
| View / Channel | `MessageWindow`: two growable arenas (`64 KiB` initial each, up to worst-case cap) referenced via `ArenaSlice (offset, len)` | `mw_reset` on channel switch (`O(1)`). On trim, survivor slices compact into the spare arena and the old arena resets in one call | `ChatMessage[]`, every author and body string |
| Frame | `MainCtx.frame` (4 MiB lazy-committed) | `arena_reset` after each rendered frame | Formatted strings, row-height arrays, rich-text runs, `UiCustom` payloads |
| Cross-thread slabs | `SlabRing` (`Transport.event_slab` 256 KiB, `Store.text_slab` 256 KiB) | Single contiguous block per queue; entries reclaimed O(1) on release | Outbound/inbound message text without per-message `malloc`/`free` |
| Explicit heap | `malloc`/`free`, single owner | Ownership moves with the queue item | `StorePage` results (freed by the UI after merging), fallback if a slab saturates |
| Big buffers | `bigbuf_alloc`/`bigbuf_free` (`core/bigbuf.c`), single owner | Ownership moves with the queue item; pages return to the OS on free | Attachment bytes (uploads, downloads, cache reads, ≤ 25 MB each), decoded thumbnails, video picture slots, queue ring storage |
| Explicit heap / LRU | `MediaTable` (textures), `MediaPlayer` | 96 MiB texture budget, idle textures dropped after 30 s; player freed as soon as playback ends | GPU textures of thumbnails, the playing file and its decoders |
| SQLite | Owned by the store thread | Whole run | Durable cache (WAL mode) |

Why `bigbuf`: macOS's allocator keeps freed large blocks resident for reuse
(measured: a freed 30 MB `malloc` block still counted in the footprint), and
`malloc_zone_pressure_relief` released nothing. Buffers of 256 KiB or more
are therefore `mmap`ed directly, and `munmap` returns them at once. Smaller
ones, and every buffer under ASan (so bounds checks still apply), use
`calloc`. A header with a magic number makes a mismatched `free()` abort.

What the footprint is made of (1200x760 window, 2x display, macOS 27):

| State | Footprint | Mostly |
| ----- | --------- | ------ |
| Bare SDL window, idle | ~35 MB | AppKit, Metal device, one window surface |
| Clack, idle | ~92 MB | + window surfaces (28 MB), fonts and glyph atlases, heap |
| Any SDL window drawing continuously (vsync) | ~180–250 MB | Metal driver pools (100–180 MB), released ~5 s after drawing stops |

Clack only draws when something changes, so the driver pools appear while
scrolling, hovering, or playing a video, and fade once it stops.

Arena rules (`core/arena.c`): one allocation per arena, which never grows;
allocation returns `NULL` on exhaustion; size math is overflow-checked;
pages never touched stay uncommitted.

Clay is sized for 8,192 elements. With the feed virtualized, the member list
capped at 200 rows and the sidebar at 256 channels, a frame uses a few
hundred elements.

## 4. Module dependency graph

```
core  ◀── crypto (crypto, auth) ◀── net (protocol, link, transport, transfer)
  ▲         ▲    keychain (own library: client only)      ▲
  │         └── media_codec (sniff, ff_source, decode, emote_*, avatar; SDL-free)
  │                   ▲      ▲                               │
  │                   │      └── server/ (hub, hub_auth, hub_profile, hub_worker, server_db…)
  │         media (cache, worker, player; + SDL audio)
  ├────── db (db.c, store.c)
  │                   │
  └── ui/model/{text, tables, sync, personal, navigation, layout, settings}   (pure, SDL-free, unit-tested)
          ▲           │
   ui/* (SDL3, Clay) ─┘── ui/app/app.c and ui/app/**/app_*.c are the wiring layer:
                          the only UI files that use transport.h or store.h.
   main.c, cli.c ──────── initialise and tear down everything
```

* `core/` depends only on the C standard library plus pthreads.
* `media/` depends on `core/` and, as a deliberate exception, on `crypto/`
  for SHA-256 (the same rule as `net/` → `crypto/`): content addressing
  must use libsodium, never a hand-rolled hash.
* `ui/app/app.c` and the `ui/app/**/app_*.c` files are the wiring layer. Input is split
  by job: `app_input.c` (SDL events), `app_keyboard.c`, `app_shortcuts.c`,
  `app_text_input.c`, `app_composer.c`, `app_modal*.c` and `app_click*.c`.
* `media_codec` has no SDL dependency, so the hub can link it to normalize
  avatars on its worker threads.
* `crypto/keychain` is a separate library, so only the client links the
  macOS Security framework.
* `ui/components/**` and `ui/render/view.c` read `AppState` and never include db or
  socket headers.
* The hub reuses `net/link.c` and `net/protocol.c`. Encoding and validation
  are the same code on both ends.

## 5. Security posture (Parts 2–5)

| Risk | Mitigation | Verified by |
| ---- | ---------- | ----------- |
| Impersonation | Password accounts (Argon2id on the hub), signed expiring session tokens (only a hash of their secret is stored); the user id comes from the authenticated session, never from the client | `test_auth`, `test_hub` (register/login, tampered and expired tokens) |
| Password guessing | 5 free failures, then a doubling per-account lockout (≤ 15 min); hub-wide registration budget; hashing on worker threads | `test_hub` (lockout) |
| Stolen session | Tokens expire (30 days), are revocable (sign-out closes every connection of that session), and live in the OS keychain (this device only, unlocked only), never in the DB file | `test_hub` (sign-out), `test_keychain` |
| Hub impersonation (MITM) | Ed25519-signed hello; hub identity pinned on first use; a changed key stops the client before any credential is sent | `test_auth`, `test_hub` (identity pinning) |
| Display-name spoofing | Display names never identify: the `@name` is shown beside them; bidi and control characters refused everywhere | `test_auth`, `test_protocol` |
| Avatar privacy (EXIF GPS) | Re-encoded from pixels on the client and again on the hub: all metadata dropped | `test_media_decode`, `test_hub` |
| Avatar bombs | Dimension and size caps before decoding on both ends; hub decodes on a worker, still images only | `test_media_decode` (bomb), `test_hub` (junk refused) |
| Reading or posting outside your channels | Membership checked on the hub for SEND, SYNC and INVITE; `FORBIDDEN` hides whether a channel exists | `test_hub` (membership enforcement) |
| Flooding | Per-user token bucket shared across connections | `test_rate_limit`, `test_hub` |
| Hostile packets | Length cap before buffering, exact-consumption decoding, direction check, strict UTF-8, ASCII names | `test_protocol`, `test_hub` (packets before AUTH, garbage) |
| Hub memory exhaustion | Fixed tables and buffers, read back-pressure, slow consumers dropped | Code review, `test_hub` load test |
| Hostile hub config file | 64 KiB / 1024-byte-line caps, strict UTF-8, unknown or repeated keys refused, every value range-checked into fixed buffers | `test_server_config`, `fuzz_server_config` replay |
| Hostile SCIM requests | Bearer token checked (hashed, constant time) before any handler; bounded `Content-Length`, URL decoding and JSON token count; owners never changed | `fuzz_scim` replay (unauthenticated requests must get 400/401) |
| Torn or corrupt segment files | Every record CRC-checked at boot; the file is cut after the last valid record; leftover compaction `.tmp` files removed | `test_segment_log`, `test_seglog_crash` (cut at every byte), `fuzz_segment_log` replay |
| SQL injection | Prepared statements only, on both sides | `test_db` |
| Path traversal | Default DB file name built only from validated `[A-Za-z0-9._-]` names and host | Code review |
| Secrets in logs | Tokens and bodies never logged; tokens wiped after use | Code review |
| Tampered local DB | Rows re-validated when read; a DB bound to another account or server is refused | `test_db`, manual |
| Hostile media files | Sandboxed FFmpeg input (memory only, deny-all `io_open`), demuxer/codec whitelists, dimension caps before allocation, stream cap | `test_media_decode`, `test_media_player`, fuzz replays |
| Decompression bombs | 16384 px per side / 40 Mpx checked before decoding; 25 MB file cap before allocating | `bomb.png` fixture |
| Path traversal via file names | Blobs stored by SHA-256 hex only; display names validated (no separators, no `..`) | `test_attachment`, `test_protocol` |
| Substituted downloads | Digest verified before anything is cached or decoded | `test_hub` (forged upload), `test_media_decode` (cache) |
| Reading others' files | Hub serves a blob only to its owner or members of a channel it was posted in (or registered as an emote); same error as "unknown" | `test_hub` (blob access control) |
| Bidi spoofing (`U+202E`) | Bidi controls stripped from displayed text and from typed or pasted input; reordering is computed by the client per word | `test_unicode`, `test_input_edit`, `test_rich_text` |
| "Zalgo" rendering DoS | ≤ 4 combining marks and ≤ 16 code points per grapheme cluster at display time | `test_unicode` |
| Animated emote bombs | 256 KiB, 128 × 128 px (header and every frame), 64 frames; enforced before upload and by every decoder | `test_media_decode` (oversize, too many frames, bomb), fuzz replay |
| Reaction abuse | Closed vocabulary (shortcodes or registered emotes), 20 names per message, membership and rate limit, message must be in the channel | `test_hub` (reactions) |

### Known limitations (deliberately deferred)

* Without an OS keychain (a Linux desktop with no Secret Service, or
  `--no-keychain`), the session token and local database key are kept in
  memory, so the password is asked for and the local cache starts empty on
  every launch (shown on the welcome screen and in Account settings).
* Trust on first use: the very first connection to a hub is not
  authenticated unless the fingerprint is compared out of band.
* The hub's identity and token keys sit in `hub.db` (mode 0600), not in a
  hardware key store.
* Signing out revokes one session, not all of them. Changing the password
  signs out the other devices.
* The avatar crop editor pans with the pointer only (zoom also has buttons)
  and does not rotate: EXIF orientation is dropped with the rest of the
  metadata.
* The hub knows one address per person, IPv4 or IPv6: the one their chat
  connection uses. A call where neither side can reach the other's address goes
  through the relay, even if another address would have worked.
* Text selection is per field: the input line and the feed each keep their
  own, and starting one clears the other. There is no word-wise movement
  (Alt/Ctrl+arrows) yet.
* The client shows at most 256 channels.
