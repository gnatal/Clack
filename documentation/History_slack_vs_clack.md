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
