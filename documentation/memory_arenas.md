# Clack Memory Arenas & Ring-Buffer Pipeline

Clack eliminates per-message heap allocations across both client and server by
organizing memory into lifetime-bounded arenas, offset-based string slices, and
power-of-two circular buffers.

Implementation: `src/core/arena.h/.c`, `src/core/ringbuf.h/.c`,
`src/core/slab_ring.h/.c`, `src/ui/model/tables/message_window.h/.c`, `src/net/link.c`,
`src/net/transport.c`, `src/db/store.c`.

---

## 1. Client 3-Tier Arena Lifecycle

| Tier | Backing Type | Initial / Max Size | Reset Trigger | Usage |
| :--- | :--- | :--- | :--- | :--- |
| **Persistent Arena** | Fixed `Arena` (`arena_init`) | `Clay_MinMemorySize()` (~2–3 MiB) | App shutdown | Clay layout engine backing memory |
| **View / Channel Arena** | Growable double-buffered `Arena` (`arena_init_growable`) | `64 KiB` initial × 2, grows up to `MW_ARENA_BYTES` on demand | Channel switch (`mw_reset`) or trim (`mw_trim`) | Loaded channel messages (`ChatMessage` author & body text) |
| **Frame Scratch Arena** | Fixed `Arena` (`arena_init`) | `4 MiB` (`calloc` lazy-committed) | End of every rendered frame (`arena_reset`) | Clay per-frame strings, formatted timestamps, rich-text run arrays |

### Why `ArenaSlice (uint32_t offset, uint32_t len)`?

Storing raw `const char *` pointers inside `ChatMessage` previously forced
`MessageWindow` to pre-reserve two worst-case `8.23 MiB` blocks (`16.46 MiB`
total) upfront so pointers could never move.

By referencing strings with `ArenaSlice { uint32_t offset; uint32_t len; }`:
* `MessageWindow` starts with **two 64 KiB contiguous blocks (`128 KiB` total)**
  and only doubles via `realloc` if a channel actually contains unusually long
  messages. Growth never invalidates any `ChatMessage` slice.
* Switching channels (`mw_reset`) simply sets `used = 0` on both arenas in
  `O(1)` time (nanoseconds, sub-millisecond channel switching).
* Trimming (`mw_trim`) compacts surviving `ArenaSlice` strings into the spare
  arena and bulk-resets the old arena—zero per-message `free()` calls and zero
  heap fragmentation even across 50,000+ streamed messages.

---

## 2. Zero-Malloc Cross-Thread Text Slabs (`SlabRing`)

Background threads (`Transport`, `Store`) communicate with the UI thread via
bounded fixed-size `Queue` rings. Rather than calling `malloc`/`free` for every
message string crossing a thread boundary:

* `Transport.cmd_slab` (`128 KiB`): holds outbound `NET_CMD_SEND_TEXT` payloads
  pushed via `transport_send_text`.
* `Transport.event_slab` (`256 KiB`): holds inbound `NET_EVT_MESSAGE` bodies
  pushed by the network thread and released in `net_event_release`.
* `Store.text_slab` (`256 KiB`): holds queued `STORE_CMD_INSERT_MESSAGE` bodies
  waiting for the SQLite batch transaction.

Each slab entry is 8-byte aligned with an 8-byte header (`total_len`, `state`).
Both FIFO and out-of-order releases mark the slot `SLAB_STATE_FREED` and
immediately advance `tail` past contiguous freed entries (and wrap sentinels).
If a burst temporarily saturates a slab, callers cleanly fall back to heap
allocation so no message is ever dropped.

---

## 3. Socket Ring Buffers (`RingBuf`) & Sizing Guidelines

Every `Link` (client transport and hub server connections) replaces linear
`memmove` byte arrays with two power-of-two `RingBuf` instances:

| Direction | Capacity | Notes |
| :--- | :--- | :--- |
| **Ingress (`rx`)** | `128 KiB` (`LINK_RX_RING_BYTES`) | Holds a maximum `64 KiB` frame + `24 B` header + pipelined frames. `recv()` writes directly into `ringbuf_write_span`; `proto_ringbuf_read_frame` yields a **zero-copy** `ByteSlice` whenever a frame does not straddle the wrap boundary (and uses `rx_wrap` only when wrapping). |
| **Egress (`tx`)** | Power-of-two `>= tx_capacity` (`256 KiB` client; `512 KiB` server) | `link_encrypt_queue` encrypts directly into `ringbuf_write_span` when contiguous; `link_flush` calls `send()` directly from `ringbuf_read_span` and advances `head` in `O(1)` with zero `memmove`. |

### Server Sizing Guidelines (`clack_server`)

* Each active client `Link` uses `128 KiB` RX ring + `tx_capacity` TX ring +
  `~160 KiB` wrap/plaintext scratch (`~800 KiB` total per connection at default
  `512 KiB` TX budget).
* At 250 concurrent clients on a `$5` VPS, total socket ring-buffer memory stays
  bounded at `~200 MiB` with zero per-message heap churn. Slow consumers whose
  TX ring fills past capacity are cleanly disconnected with `ERR_SLOW_CONSUMER`
  so one stalled socket cannot exhaust server RAM.
