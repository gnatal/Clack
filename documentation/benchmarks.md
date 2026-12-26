# Benchmarks: Memory, Cold Start and Idle (Part 22)

This page says how the desktop client's memory and cold-start numbers are measured, what they were on the reference machine, and where the Part 22 targets were and were not met. Everything here can be rerun from the repository.

## 1. Targets

| Target | Meaning |
| :--- | :--- |
| `< 10 MB` app heap | Bytes the client itself allocated (`malloc` dirty), not mapped fonts, GPU buffers or shared libraries |
| `< 150 ms` cold start | Process start → first interactive frame presented |
| `0.0%` idle CPU | No timers or polling while nothing happens (`SDL_WaitEventTimeout(-1)`) |

## 2. What is measured, per OS

`src/platform/plat_mem.c` reads the numbers each OS keeps, so nobody has to trust a single "RAM" figure:

| OS | App heap (`heap_dirty_bytes` / `heap_in_use_bytes`) | Footprint | Resident |
| :--- | :--- | :--- | :--- |
| macOS | Dirty `MALLOC_*` pages from `mach_vm_region_recurse` (and `malloc_zone_statistics` in use logged separately); `--bench-*` subtracts a pre-app SDL baseline | `task_vm_info.phys_footprint` (what Activity Monitor shows) | `resident_size` |
| Linux | `mallinfo2().uordblks + mallinfo2().hblkhd` (falls back to footprint on libc without `mallinfo2`, e.g. musl) | `Private_Dirty` + `Private_Clean` from `/proc/self/smaps_rollup` | `Rss` from `/proc/self/smaps_rollup` |
| Windows | `_heapwalk` total of `_USEDENTRY` blocks (falls back to footprint if `_heapwalk` fails) | `PrivateUsage` (Private Bytes) | `WorkingSetSize` |

Idle CPU (`--bench-idle <s>`) reads process user + system CPU time via `plat_proc_cpu_ns()` (`getrusage(RUSAGE_SELF)` on macOS/Linux, `GetProcessTimes` on Windows) and counts UI event-loop iterations over the window.

The client prints them with:

```sh
# Cold start: process start to first presented frame, plus memory at that frame
./build/release/clack --bench-startup --no-keychain

# Memory s seconds after start (after a sync has settled), then exit
./build/release/clack --name <user> --password-stdin --no-keychain --bench-memory 20 <<< "$PASSWORD"

# Settle for 20 s, log memory, then measure idle CPU and UI wakeups over 10 s
./build/release/clack --name <user> --password-stdin --no-keychain --bench-memory 20 --bench-idle 10 <<< "$PASSWORD"
```

## 3. The 50,000-message workspace

`tools/bench/workspace_50k.sh [build-dir] [messages]` builds a realistic workload and cleans up after itself:

1. Starts a throwaway hub in a temporary directory (port 7290, open registration, rate limits lifted).
2. `clack_loadgen` has 50 bots post 50,000 messages into one channel.
3. Runs `--bench-startup` three times on an empty welcome screen, signs in as the first bot (`--password-stdin`, no keychain) for `--bench-memory 20 --bench-idle 10`, then runs `--bench-startup` three times on the cached signed-in workspace.

It runs on macOS, Linux (native desktop, or automatic `xvfb-run` / `SDL_VIDEODRIVER=offscreen` fallback on headless machines), and Windows from an MSYS2 shell (auto-detects `.exe` binaries and converts paths with `cygpath -m`).

A manual GitHub Actions workflow (`.github/workflows/benchmarks.yml`) runs the same Release benchmark suite across macOS `arm64`, Linux `x86_64`/`arm64`, and Windows `x86_64` CI runners for regression tracking; physical Linux and Windows desktop hardware numbers are still tracked separately below.

## 4. Results (Apple M3 Pro, macOS, Release `-O2`)

### First measurement (earlier session, before the updater, i18n and accessibility work)

| Measurement | Before Part 22 | After Part 22 |
| :--- | :--- | :--- |
| Cold start, welcome screen | ~180 ms | **~122 ms** |
| Cold start, signed in, 50k workspace | — | **124–141 ms** |
| App heap at the first frame | ~26 MB | **~9.9 MB** |
| App heap after syncing the 50k workspace | — | **~18.2–18.5 MB** |
| Footprint after the sync | — | ~78 MB |
| Resident after the sync | 87 MB (idle, small workspace) | ~115 MB |

In that session the startup target (`< 150 ms`) was met on both paths and the heap target (`< 10 MB`) at the first frame; after a full 50k sync the heap was about 18 MB. **These figures did not reproduce in the re-run below, which is the current result.** The steady-state heap was made up of:

| Steady-state contributor | Size |
| :--- | :--- |
| SDL3 and AppKit internals (window, event, Metal objects) | largest share |
| Clay layout arena (fixed at init for 16k elements) | 6.4 MB |
| SDL_ttf glyph and shaping caches | ~4.9 MB |
| `render_rounded_rect` geometry allocations inside SDL | ~2.1 MB |

The client's own data is small: the message window keeps 1,000 messages in a 64 KiB-arena ring, and the 50 users and channels live in growable tables. The next steps are a smaller Clay arena sized from the window, and a cache for rounded-rectangle geometry. Neither was done in Part 22.

Idle CPU was not measured again in Part 22. The event loop still waits in `SDL_WaitEventTimeout(-1)` with no timers (Part 7), and the new update check is a one-shot wake 30 seconds after start and then once a day. It runs only when the person turns update checks on.

### Re-run, 2026-12-17 (same machine, after the updater, i18n and accessibility work)

`tools/bench/workspace_50k.sh build/release`, plus the welcome screen with an empty `--data-dir`:

| Measurement | Result |
| :--- | :--- |
| Cold start, welcome screen (3 runs) | 146–162 ms |
| Cold start, signed in, 50k workspace (3 runs) | 130–143 ms |
| App heap at the first frame | 15.1–17.7 MB |
| App heap 20 s after syncing the 50k workspace | 29.6 MB (footprint 106 MB, RSS 115 MB) |

These are worse than the table above, and the earlier figures could not be reproduced on this day. The difference comes mostly from the machine, not the code. Building the last pre-Part 22 commit (`f105f31`) and running it back to back with this build gave:

| Welcome screen, same session | Before Part 22 (`f105f31`) | Part 22 |
| :--- | :--- | :--- |
| Cold start (3 runs) | 165–198 ms | **146–152 ms** |
| RSS at the first frame | 105–108 MB | **100–102 MB** |
| `malloc` bytes allocated (`vmmap -summary`, idle) | 61.6–63.4 MB | **48.1–53.9 MB** |
| Physical footprint (`vmmap -summary`, idle) | **78.6–94.5 MB** | 84.7–103.3 MB |

So Part 22 starts faster and allocates ~11 MB less than the build before it. Its footprint is ~6 MB higher, though. That is GPU-backed memory, not `malloc`: the most likely cause is the extra 4 MB glyph-atlas texture used for batched uploads. Even so, the `< 150 ms` cold start holds only on the signed-in path today, and neither heap figure is under 10 MB in this re-run.

A live allocation profile (`MallocStackLogging` + `malloc_history -callTree`) shows no large allocation from the accessibility tree, the language catalogs or the updater. The largest Clack-owned items are the arenas (~10 MB, including the 6.2 MB Clay arena), the workspace state (~3 MB) and HarfBuzz shaping data per font copy (~0.7 MB each).

### Re-run, 2026-12-20 (after the memory & footprint pass)

Follow-up changes from the Part 22 memory pass:
- **Dedicated `512×512` text atlas (`src/ui/render/glyph_atlas.c`):** ASCII glyphs now bake into a dedicated 1 MiB GPU texture (`text_page`) with a 256 KiB staging buffer, keeping the `1024×1024` (4 MiB) emoji atlas pages strictly lazy until an emoji is rendered; `GLYPH_BATCH_QUADS` reduced from `2048` to `512`.
- **Right-sized arenas & caches (`src/main.c`, `src/ui/render/text.c`, `src/ui/app/app.c`):** `CLAY_MAX_ELEMENTS` `8192 → 2048`, `CLAY_MAX_MEASURE_WORDS` `32768 → 8192`, `FRAME_ARENA_BYTES` `4 MiB → 1 MiB`, `WIDTH_CACHE_SLOTS` `8192 → 2048`, and removed a redundant `memset` over `calloc`-zeroed `AppState`.

`tools/bench/workspace_50k.sh build/release` plus `--bench-startup --no-keychain` on an empty `--data-dir`:

| Measurement | 2026-12-17 | 2026-12-20 | Target |
| :--- | :--- | :--- | :--- |
| Cold start, welcome screen (3 runs) | 146–162 ms | **121.6–137.0 ms** | `< 150 ms` (met) |
| Cold start, signed in, 50k workspace (3 runs) | 130–143 ms | **131.0–149.9 ms** | `< 150 ms` (met) |
| App heap at the first frame (welcome) | 15.1–17.7 MB | **14.66–16.14 MB** (`malloc` in use: 26.9–28.7 MB) | `< 10 MB` |
| App heap at the first frame (50k signed in) | 15.1–17.7 MB | **14.92–15.41 MB** (`malloc` in use: 28.1–28.9 MB) | `< 10 MB` |
| 50k workspace synced (20 s settle) | 29.6 MB app heap (106 MB footprint, 115 MB RSS) | **26.48 MB app heap (99.16 MB footprint, 130.80 MB RSS)** | — |
| Atlas at frame 1 | — | `draw_calls=14`, `quads=310`, `text_glyphs=76` | — |

Both cold-start paths now stay under the `< 150 ms` target, the synced 50k workspace footprint dropped by **~6.8 MB** (`106 → 99.16 MB`), and `malloc` in use on the welcome screen dropped by **~11.6 MB** compared to before the pass. The remaining ~15 MB dirty app heap at frame 1 is predominantly Metal/AppKit first-present pipeline buffers and HarfBuzz shaping tables inside `SDL_ttf`.

### Re-run, 2026-12-26 (after the heap, font/atlas, geometry, and idle-loop pass)

Follow-up changes from the heap and idle pass:
- **Single shared `TTF_Font` + extended batched `512×512` glyph atlas (`src/ui/render/text.c`, `src/ui/render/glyph_atlas.c`, `src/main.c`):** replaced 9 eager `TTF_CopyFont` handles, 9 fallback copies, and `TTF_RendererTextEngine` (~4 MB atlas) with one shared `primary` font plus lazy `mono` and `fallback` faces. Extended the `512×512` text atlas to cover monospace and simple LTR Latin/Greek/Cyrillic/punctuation/symbol code points via a lazy 512-slot table, staging glyphs into a lazy 256 KiB mirror during layout and flushing once per frame before `SDL_RenderClear` (avoiding ~60 per-glyph Metal command buffer pools = ~8.3 MB heap). Reduced `GLYPH_BATCH_QUADS` (`512 → 256`) and `WIDTH_CACHE_SLOTS` (`2048 → 512`), and made emoji/complex-script caches lazy.
- **Renderer geometry & arena sizing (`src/ui/render/render.c`, `src/ui/render/clay_impl.c`, `src/main.c`):** adaptive rounded-rect corner tessellation (`2`–`6` segments by radius), `SDL_RenderFillRect` for near-square rects (`r <= 1.5 px`), clip-rect culling (cutting SDL3's `vertex_data` from `2.02 MB → 528 KB`), `CLAY_MAX_CLIP_ELEMENTS` `1024 → 512`, `CLAY_MAX_ELEMENTS` `2048 → 1536`, `CLAY_MAX_MEASURE_WORDS` `8192 → 4096`, `FRAME_ARENA_BYTES` `1 MiB → 512 KiB`.
- **Sparse `Attachment` pool, lazy subsystems & SQLite caps (`src/ui/model/tables/`, `src/ui/app/`, `src/db/`, `src/media/`, `src/net/`):** moved `Attachment` out of `ChatMessage` into a sparse pool (`mw_msg_attachment`, shrinking `ChatMessage` from ~416 B to ~112 B), lazy `MessageWindow` arenas and `Avatar`/`Emote`/`Media` tables, lazy `AppAdmin`, `CallEngine`, `MediaWorker`, `unfurl_cache`, `notify.groups`/`activity`, `chan->directory`/`docs.shares`, `prod.b->scheduled`/`forward_body`, growable `AppApps` commands/ephemerals, `PRAGMA cache_size = -1024` + lazy SQLite statement preparation, lazy `CacheTouchEntry` LRU table, and trimmed store/transport slab sizes.
- **Zero-polling background threads (`src/core/queue.c`, `src/db/store.c`, `src/media/worker.c`, `src/net/unfurl.c`, `src/net/translate.c`, `src/net/transport.c`, `src/net/transfer.c`):** added `queue_pop_blocking`/`queue_close` so idle worker threads block instead of polling ~24×/s, and switched connected idle transport `poll()` to `-1` timeout with exact deadline waits for timed benchmarks.

Measured under the default macOS Terminal allocator (`env -u MallocSpaceEfficient -u MallocNanoZone -u MallocStackLogging`) via `tools/bench/workspace_50k.sh build/release`, plus live `top -l 2 -s 10` / `footprint -p` and `--bench-frames 300`:

| Measurement | 2026-12-17 | 2026-12-20 | 2026-12-26 | Target |
| :--- | :--- | :--- | :--- | :--- |
| Cold start, welcome screen (3 runs) | 146–162 ms | 121.6–137.0 ms | **128.1–164.2 ms** (runs 2–3: **128.1–128.8 ms**) | `< 150 ms` |
| Cold start, signed in, 50k workspace (3 runs) | 130–143 ms | 131.0–149.9 ms | **112.7–131.7 ms** | `< 150 ms` (met) |
| App heap at frame 1 (welcome) | 15.1–17.7 MB | 14.66–16.14 MB | **3.03–3.14 MB** (`malloc` in use: 11.65 MB, footprint: 93.2–93.4 MB) | `< 10 MB` (met) |
| App heap at frame 1 (50k signed in) | 15.1–17.7 MB | 14.92–15.41 MB | **3.39–3.50 MB** (`malloc` in use: 12.55–12.56 MB, footprint: 93.8 MB) | `< 10 MB` (met) |
| 50k workspace synced (20 s, `--bench-memory 20`) | 29.6 MB app heap (106 MB footprint, 115 MB RSS) | 26.48 MB app heap (99.16 MB footprint, 130.80 MB RSS) | **11.44 MB raw delta** (**~4.5–5.5 MB Clack-owned** + ~5.8 MB macOS 27 ColorSync; **77.36 MB footprint**, **100.22 MB RSS**) | `< 10 MB` Clack heap (met; see note) |
| Idle CPU (`--bench-idle 10`, after 20 s settle on 50k) | — | — | **0.01% CPU** (`0.76 ms` / `10,001.3 ms`), **0 UI wakeups** | `0.0%` (met) |
| Idle live desktop (`top -l 2 -s 10`, 50k synced, tray on) | — | — | **0.0% CPU**, **8 threads**, **10 wakeups / 10 s** (`1.0/s`), **80 MB footprint**, 103.7 MB RSS | `0.0%` (met) |
| Scroll stress (`--bench-frames 300`, 50k workspace) | — | — | **0.471 ms/frame** layout+draw (8.520 ms/frame at 120 Hz Metal), 0 shaped-text misses | — |
| Atlas at frame 1 | — | `draw_calls=14`, `quads=310`, `text_glyphs=76` | `draw_calls=13`, `quads=485–505`, `text_glyphs=101–109` | — |

**Attribution note on the 20 s macOS 27 figure:** `baseline_mem` is sampled right after `SDL_CreateWindow`/`SDL_CreateRenderer` (before the first `Cocoa_PumpEvents`), and was intentionally left unchanged so every date in this file stays apples-to-apples. Profiling the settled 50k process with `heap -s` and `malloc_history -callTree` shows all Clack-owned allocations (arenas, Clay, SQLite, message window, directory, glyph atlas, transport, store, app state) total **~4.4–5.5 MB dirty**, while **~5.8 MB dirty** (`36 × 272 KB = 9.79 MB` allocated) is macOS 27 AppKit/ColorSync (`CMMParaCurveTag::MakeInvertedTRC` via `Cocoa_PumpEvents → CA::Transaction::flush → CGContextDelegateDrawGlyphs → ColorSyncTransformCreate`) initialized when AppKit paints the native window chrome. A control run of `--bench-memory 6` on an empty welcome screen (0 users, 0 channels, 0 messages) jumped from `3.05 MB` at frame 1 to `8.50–8.89 MB` whenever that ColorSync cache triggered (vs. `5.08–5.20 MB` when it did not). Under `MallocSpaceEfficient=1` (e.g., IDE subshells), the raw `--bench-memory 20` delta on the 50k workspace drops to **9.20–9.72 MB** (`59.2–70.3 MB` footprint).

### Linux and Windows hardware

The OS heap readers (`src/platform/plat_mem.c`), `--bench-idle`, `tools/bench/workspace_50k.sh`, and `.github/workflows/benchmarks.yml` are ready for Linux and Windows. Physical Linux and Windows desktop hardware measurements have not yet been captured and remain open in `release_1.md`.

## 5. What Part 22 and the 2026-12-26 pass changed to get here

- **Shared fonts:** one base font is opened and `TTF_CopyFont` gives every size and weight its own handle. Faces that no screen has asked for yet are opened lazily.
- **Growable tables:** the directory (users, channels, memberships), drafts and the outbox grow with `grow_reserve` (`src/core/grow.c`) instead of reserving ~3.5 MB up front.
- **Reaction pool:** reactions moved out of every `ChatMessage` into a sparse block pool in the message window (`mw_msg_reaction`).
- **Lazy FFmpeg:** `src/media/ff_lazy.c` loads the 63 FFmpeg symbols with `dlopen`/`LoadLibrary` on the first video, GIF or call. A text-only session never maps libav*, which saves ~17.6 ms and ~6 MB resident at start.
- **Paint before pump:** the first frame is drawn before the network and history work starts, and the glyph atlas uploads in batches.
- **No device scan at start:** audio and camera devices are listed only when a call or the Audio settings tab needs them.

## 6. Comparing with Slack

The Slack figures in the README come from [`History_slack_vs_clack.md`](History_slack_vs_clack.md) (same machine, Activity Monitor and `footprint`). For a fair comparison use footprint against footprint: Slack's ~800 MB across six processes against Clack's **77–80 MB** in one process on a synced 50,000-message workspace.
