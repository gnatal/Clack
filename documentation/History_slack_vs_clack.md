# Slack vs Clack: performance history

A running log of how Clack compares with Slack on the same machine. Add a new
entry at the top of **Entries** after each milestone or optimization pass.
Use the method below so the numbers stay comparable.

## Method

**Machine:** Apple M3 Pro, 18 GB RAM, macOS 27.0.1, 2x (Retina) display.
Note any change of machine or OS in the entry.

**Idle** means:
* The app has been open for at least 15 s.
* The window is not being hovered, scrolled or typed into.
* No media is playing or paused.
* CPU is at 0% in `top`.

**Launch:** start Clack from a normal Terminal (not the VS Code terminal,
which sets `MallocNanoZone=0` and changes the allocator):

```sh
./build/release/clack_server --port 7200 --local
./build/release/clack --name bob --server 127.0.0.1:7200
```

**Measurements:**

| Metric | Command |
| ------ | ------- |
| Memory | `footprint -p <pid>`, the "Footprint:" line. This is the number Activity Monitor shows as "Memory". For Slack, add up every process under `/Applications/Slack.app` (`pgrep -f /Applications/Slack.app`) |
| CPU, threads, wakeups | `top -l 2 -s 10 -stats pid,command,cpu,th,idlew -pid <pid> ...`. Use the second sample; IDLEW is wakeups over the 10 s interval |
| Install size | `du -sh /Applications/Slack.app`; for Clack, the release binary plus the non-system libraries from `otool -L` |

**Caveats to keep in mind:**
* A blank SDL window on macOS already costs ~35 MB at idle. That is the
  floor for any app built this way.
* Any window that draws continuously (scrolling, hover, video) gains
  100–180 MB of Metal driver memory, which drains ~5 s after drawing stops.
  Measure idle only once CPU is back at 0%.
* Do not run a once-per-second `footprint` sampler during CPU or wakeup
  measurements: inspecting the process wakes it.

## Entries

### 2026-12-26: Heap, font/atlas & idle-loop pass (50,000-message synced workspace)

**Clack state:** Part 22 + bots (`PROTO_VERSION = 20`) plus the heap and idle-loop
pass: single shared `TTF_Font` + lazy `mono`/`fallback` faces, batched `512×512`
glyph atlas with simple LTR Unicode support, adaptive rounded-rect tessellation
and clip culling, sparse `Attachment` pool in `MessageWindow`, lazy app
subsystems and SQLite statement preparation (`PRAGMA cache_size = -1024`), and
blocking background worker queues (`queue_pop_blocking`) + infinite-timeout idle
transport `poll(-1)`. Measured under the default macOS Terminal allocator
(`env -u MallocSpaceEfficient -u MallocNanoZone -u MallocStackLogging`) on a
**50,000-message synced workspace** (50 users, 2 channels, 1,000-message feed
window).
**Slack:** Same reference measurement on this machine (Apple M3 Pro, macOS 27.0.1,
2× Retina display).

| Idle (after Metal drain, 50k synced workspace) | Slack | Clack |
| ---- | ----- | ----- |
| Memory (`footprint -p` / Activity Monitor) | **~800.3 MB** | **80 MB** (`77.4 MB` in `--bench-memory 20`) |
| RSS (`ps`) | **536.3 MB** | **103.7 MB** (`100.2 MB` in `--bench-memory 20`; `82–83 MB` at frame 1) |
| Non-GPU / App CPU heap | **~514 MB** | **~4.5–5.5 MB Clack-owned** (`3.0–3.5 MB` at frame 1; `11.44 MB` raw `--bench-memory 20` delta with ~5.8 MB macOS 27 AppKit/ColorSync cache) |
| Processes | 6 | 1 |
| Threads | ~134 | 8 |
| CPU (`top -l 2 -s 10` / `--bench-idle 10`) | ~3.2% (main) | **0.0%** (`0.01%`, `0.76 ms` CPU over `10.0 s` in `--bench-idle 10`) |
| Idle wakeups (`IDLEW` / UI loop) | ~67/s | **0 UI wakeups** (`10` total / 10 s = `1.0/s` in `top` with tray & OS notifications active) |
| Cold start to interactive UI (50k cached) | 2–5 s | **112.7–131.7 ms** (welcome screen: `128.1–164.2 ms`, runs 2–3: `128.1–128.8 ms`) |
| Scroll stress (`--bench-frames 300`, 50k) | — | **0.471 ms/frame** layout+draw (`8.520 ms/frame` at 120 Hz Metal) |

**What changed vs. 2026-12-20 (`documentation/benchmarks.md`):**
* **Frame-1 app heap:** `14.7–16.1 MB → 3.03–3.50 MB` (`-78%`), via single shared
  `TTF_Font`, batched pre-`SDL_RenderClear` `512×512` atlas upload, adaptive
  rounded-rect geometry + clip culling, and smaller Clay/frame arenas.
* **50k synced app heap & footprint:** `26.48 MB → 11.44 MB` raw delta (`-57%`;
  `~4.5–5.5 MB` Clack-owned after separating macOS 27's post-pump ColorSync
  window-chrome cache), `99.16 MB → 77.36 MB` footprint (`-22%`), `130.80 MB →
  100.22 MB` RSS (`-23%`).
* **Idle CPU & wakeups:** eliminated ~24 wakeups/s of background worker polling
  (`store`, `media/worker`, `unfurl`, `translate`, `transport`) and verified
  `0.01%` CPU / `0` UI wakeups over 10 s with `--bench-idle 10` and `0.0%` CPU
  in `top`.

---

### 2026-12-08: Part 8 done — Append-only `mmap` storage, zero-copy fan-out & Alice/Bob 1,000-msg benchmark

**Clack state:** Parts 1–8 complete (`TCP_NODELAY` on all client and server
sockets, per-channel append-only binary `SegmentLog` with `mmap` sparse-index
reads and IEEE CRC-32 `SIGKILL` tail recovery, zero-copy single-encode fan-out
with scatter-gather `sendmsg` flushes, and per-user byte quotas enforced prior
to disk append). Release binaries: `651 KB` `clack` + `258 KB` `clack_server`
(`11.45 MiB` live RSS after 2,000 persisted messages).

**Alice ↔ Bob live messaging benchmark (`1,000` messages × `250` characters each, Release `-O2`, loopback `clack_server`):**

| Benchmark | Clack (Measured) | Slack (Documented Architecture & API Limits) |
| --------- | ---------------- | -------------------------------------------- |
| **Sequential round-trip (`1,000 × 250 B`, Alice → Hub → Bob)** | **`48.43 ms` total** (`20,648 msgs/sec`, `4.92 MB/s`); Alice ACK `p50 = 34.0 µs`, **`p99 = 91.0 µs`**; Alice→Bob `p50 = 38.0 µs`, **`p99 = 98.0 µs`** | `~16.7 min` at documented `chat.postMessage` Special Tier limit (`~1 msg/sec/channel` sustained); typical cloud HTTP/WebSocket RTT `~100–300 ms`/msg |
| **Pipelined bidirectional burst (`1,000 × 250 B`: 500 Alice + 500 Bob)** | **`16.55 ms` total** (**`60,419 msgs/sec`**, `120,839` encrypted deliveries/sec, `14.41 MB/s` persisted + `28.81 MB/s` delivered, `0` errors) | Throttled with `HTTP 429 Too Many Requests` (`Retry-After`) past short bursts |
| **Cold reconnect + `mmap` scrollback `SYNC` (`2,000 × 250 B = 488.3 KiB`)** | **`6.89 ms` total** (`290,192 msgs/sec` over encrypted TCP including handshake + token auth); **`1.35 µs`** server-side 256-msg `mmap` sparse-index read | Cloud `conversations.history` HTTP JSON pagination (`~100–300 ms`/page); 90-day history cap on Free |
| **250 concurrent clients × 20 active channels (`10,360` deliveries)** | **`p99 = 4.331 ms`** (`p50 = 1.412 ms`, `p95 = 3.638 ms`, `max = 4.713 ms`) on 1 single-threaded `258 KB` binary (`11.45 MiB` RSS) | Multi-tier cloud fleet (Gateway, Channel & Presence servers); `$8.75–$15+/user/mo` |
| **50 concurrent clients × 5 channels (`125,000` deliveries, `test_hub`)** | **`76 ms`** Release (`148 ms` Debug ASan/UBSan) — down from `180 ms` in Part 5 | — |
| **`SIGKILL` mid-burst crash recovery (`clack_server` + torn tail)** | `100%` of ACKed messages intact in strict order; torn tail truncated via CRC-32 | Managed cloud persistence |

*Caveat:* Messaging throughput and latency compare Clack's self-hosted loopback
`clack_server` against Slack's multi-tenant cloud SaaS over internet hops and
documented API rate limits. Over a WAN/VPS, Clack adds one raw TCP RTT between
client and VPS, while server-side processing remains sub-millisecond (`< 100 µs`
for 2-party chat, `4.33 ms` p99 at 250 concurrent clients).

---

### 2026-12-08: Part 7 done — Binary wire protocol, arena slices & event-driven loop

**Clack state:** Parts 1–7 complete (channels, DMs, media, emoji/emotes,
accounts/profiles, encrypted voice/video calls, 24-byte fixed binary framing
over `RingBuf`, growable `ArenaSlice` `MessageWindow`, zero-malloc `SlabRing`,
unified GPU glyph/emoji atlas, optimistic send + async `MESSAGE_ACK`, and
`SDL_WaitEventTimeout(-1)` idle loop).
**Slack:** Live desktop instance signed into a real workspace on the same
machine (Apple M3 Pro, macOS 27.0.1, 2× Retina display).

| Idle (after Metal drain) | Slack | Clack |
| ---- | ----- | ----- |
| Memory (`top` `MEM` / `phys_footprint`) | **~800.3 MB** | **87 MB** |
| RSS (`ps`) | **536.3 MB** | **101.9 MB** (startup peak) |
| Non-GPU / App CPU heap | **~514 MB** | **~26 MB** (`DefaultMallocZone`, `0%` frag) |
| Processes | 6 | 1 |
| Threads | ~134 | 8 |
| CPU | ~3.2% (main) | **0.0%** |
| Idle wakeups (`IDLEW`) | ~67/s | **0** (`SDL_WaitEventTimeout(-1)`) |
| On disk | 503 MB app bundle | 651 KB `clack` + 240 KB `clack_server` |

Slack's live memory by process (`top` `MEM` / `phys_footprint`):

| Process | RSS (`ps`) | `phys_footprint` (`MEM`) |
| ------- | ---------: | -----------------------: |
| Renderer (JS/DOM) | 239.1 MB | **363 MB** |
| GPU Helper | 61.0 MB | **286 MB** |
| Main | 136.5 MB | **117 MB** |
| Network / other helpers (3) | 99.7 MB | **34.3 MB** |

**Part 7 microbenchmarks & stress tests (Release & ASan/UBSan):**

| Benchmark | Result | Target |
| --------- | ------ | ------ |
| Wire framing encode + RingBuf + decode (Release, single-threaded) | **6,495,953 frames/sec** (1M frames in 153.94 ms) | `> 1,000,000 frames/sec` |
| 10,000 rapid channel switches (`mw_reset`, Release / Debug ASan) | **0.37 ms** (`0.037 µs`/sw) / **3.94 ms** (`0.394 µs`/sw) | `< 1 ms`/switch |
| 50,000 incoming messages + optimistic ACK (Release / Debug ASan) | **12.82 ms** / **74.45 ms**; **128 KiB** window arenas | Zero leaks/UB, `< 15 MB` |
| 50 concurrent clients, 125,000 hub deliveries (`test_hub`, Release) | **81 ms** (`282 ms` under ASan) | Deterministic order |
| Cold start to interactive UI (`--bench-startup`, macOS) | **~180 ms** (down from 801 ms; 11 draw calls / 400 quads) | `< 150 ms` (see Part 13) |

**What changed:**
* **Lazy subsystem init:** deferred `SDL_INIT_AUDIO`, `SDL_INIT_CAMERA`,
  fallback fonts, and the 187 MB `Apple Color Emoji.ttc` font until first use,
  cutting cold start from 801 ms to ~180 ms and idle footprint to **87 MB**.
* **True event-driven sleep:** `IDLE_WAIT_MS = -1` eliminates the 1 Hz idle
  timer so an idle window hits `0` wakeups and `0.0%` CPU.
* **Growable `ArenaSlice` arenas:** `MessageWindow` starts at `64 KiB × 2`
  (`128 KiB`) instead of pre-reserving `16.46 MiB` upfront.
* **macOS unified-memory note:** Both Slack's GPU Helper (`286 MB`) and Clack's
  initial Metal draw spike (`~220 MB` before draining to `87 MB` idle) reflect
  Apple Silicon's unified-memory GPU + 2× Retina `IOSurface` floor. The CPU heap
  work still open then (`TTF_CopyFont`, dynamic `Directory`, lazy `dlopen`
  FFmpeg) was done in Part 22.

---

### 2026-12-06: Part 3 done, first memory pass (commit `e5bc888`)

**Clack state:** text, channels, images, audio and video (roadmap Part 3).
Test data: 3 users, 3 channels, a few attachments.
**Slack:** 4.53.292, signed into a real workspace.

| Idle | Slack | Clack |
| ---- | ----- | ----- |
| Memory | **538 MB** | **110 MB** |
| Processes | 6 | 1 |
| Threads | ~134 | 8 |
| CPU | 0.0% | 0.0% |
| Wakeups per second | ~67 (all processes) | ~15 |
| On disk | 503 MB app bundle | 380 KB binary + ~16 MB shared libraries |

Slack's memory by process:

| Process | Memory |
| ------- | ------ |
| Renderer (the page) | 314 MB |
| Main | 106 MB |
| GPU | 89 MB |
| Network service | 11 MB |
| Video capture service | 11 MB |
| Audio service | 7 MB |

**Clack before and after this pass** (idle, default 1200x760 window, same
database, several runs each):

| | Before | After |
| - | ------ | ----- |
| Memory | 103–108 MB | 91–98 MB |
| Freed large blocks kept by the allocator | 13 MB | 3 MB |
| Video player after playback ends | Kept until another file played | Freed at once |

What changed:
* **`core/bigbuf`:** buffers of 256 KiB or more (files, downloads, decoded
  pictures, video frames, queue storage) use `mmap`, so freeing them returns
  the memory to the OS. macOS `malloc` keeps freed large blocks counted
  against the app.
* **Player:** freed as soon as playback ends; Play reloads the file from the
  disk cache.
* **Decoding:** thumbnails and video are decoded at their on-screen size
  (≤ 800 px on a 2x display); the video decoder uses 1 thread.
* **Network event queue:** 4096 → 1024 slots (the producer waits when full,
  so nothing is dropped).

Tried and dropped (no measurable effect):
* Capping the Metal layer at 2 drawables.
* `malloc_zone_pressure_relief`.

**Notes and open items:**
* A paused video keeps the player and the macOS audio device open: about
  +15 MB, ~2% CPU and ~82 wakeups/s (measured on alice). Fix: release the
  audio device while paused.
* While a video plays, ~76 MB of driver memory comes from uploading each
  frame to the GPU. Possible fix: decode with VideoToolbox and hand frames
  to SDL without copying.
* Re-measure when Clack holds a realistic amount of data (thousands of
  messages, many channels), so the comparison with Slack's real workspace
  is closer to like-for-like.
