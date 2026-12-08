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
  Apple Silicon's unified-memory GPU + 2× Retina `IOSurface` floor. See Part 13
  in `roadmap.md` for remaining CPU heap optimizations (`TTF_CopyFont`,
  dynamic `Directory`, lazy `dlopen` FFmpeg).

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
