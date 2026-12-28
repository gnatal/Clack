# Clack Media Pipeline (Part 3: images, audio and video)

This document covers how attachments travel from disk to the hub to another
user's screen. It explains where each step runs, how memory stays bounded,
and which formats are decoded. The wire format is in
[`protocol_v3.md`](protocol_v3.md).

Code: `src/media/` (decoding, cache, worker pool, player),
`src/net/transfer.c` (the data link), `server/features/media/hub_blob.c` and
`server/storage/blob_store.c` (the hub side), and `src/ui/app/messaging/app_media.c`,
`src/ui/model/tables/media_table.c` and `src/ui/components/chat/chat_feed.c` (the UI side).

## 1. Principles

* **Content addressing.** A file is a *blob* named by its SHA-256 digest:
  on the hub (`<blob-dir>/<hex>`) and in the client cache
  (`<db>-media/<hex>`). The file name the sender chose is only ever
  displayed. It is validated UTF-8 with no `/`, `\`, control characters,
  `.` or `..`, and it never becomes part of a path (path traversal).
* **Nothing hostile reaches a decoder unchecked.** Downloads are hashed and
  compared with the digest in the message before they are cached or decoded.
  Every file is then decoded as if it were an attack (section 5).
* **The UI thread never waits.** Reading, hashing, verifying, caching and
  decoding run on worker threads. Network I/O runs on the network thread.
  The UI thread only uploads finished pixels to the GPU.
* **Bytes and chat are separate.** Blob bytes go over a second encrypted
  connection (the *data link*), so a 25 MB upload never delays chat messages.

## 2. Threads

```
 UI thread (AppState)        network thread           worker pool (2)       player thread
 ─────────────────────       ──────────────           ───────────────       ─────────────
 file dialog / drop  ──job──────────────────────────► PREPARE_UPLOAD
                     ◄──result: Attachment + bytes──  read, SHA-256,
 NET_CMD_UPLOAD ───────────► data link: PUT/CHUNK      classify, cache
                             chat link: SEND_ATTACHMENT
 row drawn ─────────job──────────────────────────────► LOAD (disk cache)
                     ◄──thumbnail RGBA────────────────  decode + scale
   └ ERR_NOT_FOUND ─ NET_CMD_FETCH_BLOB ─► BLOB_GET
                     ◄── NET_EVT_BLOB_FETCHED (unverified bytes)
                     ──job──────────────────────────► STORE: verify digest,
                     ◄──thumbnail────────────────────  cache, decode
 Play ──────────────job──────────────────────────────► READ ──► bytes ─────► media_player_open
 every frame: media_player_update ◄──────── YUV pictures + PCM to SDL audio stream
```

* **Worker pool** (`media/worker.c`). Two threads share one bounded job
  queue and one bounded result queue. Submitting never blocks
  (`ERR_QUEUE_FULL` is reported). A worker blocks on a full result queue, so
  a UI that falls behind slows the workers down rather than losing results.
  Job and result buffers have one owner at every step. On shutdown,
  everything still queued is freed. `PREPARE_UPLOAD` and `PREPARE_MEMORY`
  always echo `channel_id` and `stage_token` even when reading or encrypting
  fails; the UI removes the unusable card from the staging tray and shows a
  dismissible error notice above the main or thread composer (covering files
  over 25 MB, empty files, unreadable/permission-denied or missing files,
  non-regular paths such as directories, staging more than 10 files at once,
  and server upload refusals such as storage quota).
* **Data link** (`net/transfer.c`). It runs in the existing network
  thread's `poll` loop. It connects on demand once the chat link is signed
  in, and closes after 15 s idle. A dropped transfer is retried up to 3
  times. Progress events are throttled to one every 100 ms.
* **Player** (`media/player.c`). One decoder thread per playing file
  (section 4).

## 3. Images and thumbnails

1. **Kind detection** (`media/sniff.c`). The kind comes from the file's magic
   bytes, never from its name or from what the sender claims:
   PNG / JPEG / GIF / WebP → image; MP3 (ID3 or frame sync) / AAC (ADTS) /
   Ogg / FLAC / WAV / M4A → audio; MP4 / MOV (`ftyp`) / Matroska / WebM →
   video; anything else → file.
2. **Confirmation** (`media_classify`). A probe must open the file and find a
   matching stream, or the attachment is downgraded to a plain *file*. A
   corrupt "image" is therefore offered for saving, never decoded.
3. **Thumbnail** (`media_decode_thumbnail`). The worker decodes the first
   picture (images and videos) and scales it to RGBA with `swscale`. The
   longest side is at most the chat box size on screen
   (`APP_MEDIA_BOX_MAX_POINTS` = 400 pt, times the display density: 800 px
   on a 2x display), so one texture is at most 2.5 MiB there.
4. **Texture** (UI thread). `SDL_CreateTexture` + `SDL_UpdateTexture`. The
   decoded pixels are freed immediately afterwards.

Row heights stay stable while pictures load. The sender includes a
width/height hint (capped at 16384) and the duration in the attachment, so
the feed reserves the right box size before any byte is downloaded.

### Cache eviction (LRU)

There are two cache tiers, both bounded:

| Tier | Where | Bound | Eviction |
| ---- | ----- | ----- | -------- |
| Blob files | `<db>-media/<hex>` on disk | 1 GiB in total by default (`--cache-max-mb`), files ≤ 25 MB each | Least recently used first, after each new file is stored |
| GPU textures | `MediaTable` (`ui/model/tables/media_table.c`) | 96 MiB of textures, 512 entries | LRU by last frame drawn, plus 30 s idle trim |

`MediaTable` records each attachment's state (`NONE`, `LOADING`, `FETCHING`,
`READY` or `FAILED`) and its texture. After each frame, the rows just drawn
are *touched*.

* When a new texture pushes the total over the budget, the least recently
  drawn textures are released first. Textures drawn in the current frame
  are never released.
* Textures not drawn for 30 s are released even under budget, so memory
  returns to its baseline after scrolling through a media-heavy channel.
* An evicted entry goes back to `NONE`. It is reloaded from the disk cache
  (no network traffic) if it is scrolled back into view.

`tests/unit/test_media_table.c` scrolls past 100 4K images (real 33 MB
buffers). It checks that memory stays within budget at every step and that
every buffer is freed once they are off screen.

## 4. Audio and video playback

`MediaPlayer` streams one attachment at a time:

* **Decoder thread.** It demuxes the in-memory file through the hardened
  source (section 5).
  * Audio is decoded, resampled with `swresample` to S16 stereo 48 kHz, and
    pushed into an `SDL_AudioStream`. SDL streams are thread-safe; the
    device pulls from them.
  * Video is decoded (1 codec thread: frame threading keeps reference
    pictures per thread) and converted to I420 at the chat box size on
    screen (≤ 800 px on a 2x display, never above 1280) into a pool of 4
    picture slots.
* **UI thread.** It calls `media_player_update` once per frame. That picks
  the latest picture whose timestamp has passed and uploads it to a
  streaming `SDL_PIXELFORMAT_IYUV` texture with `SDL_UpdateYUVTexture`. A
  picture handed to the UI (`SHOWN`) is never written by the decoder until
  the next one replaces it.
* **Clock.**
  * Audio is the master clock: `written samples − samples still queued`,
    converted to milliseconds.
  * Without audio, or once a shorter audio track has run out, a wall clock
    takes over from the same position.
  * Pausing pauses the audio device, which also freezes the clock.
* **Backpressure.**
  * The demuxer reads *compressed* packets into one queue per stream.
    Containers often store audio in chunks a second or more apart, so
    reaching the next audio packet can mean reading 30+ video packets first.
    Packets are small, and the whole file is at most 25 MB.
  * Audio is decoded while less than about 0.5 s is queued for the device.
  * Video is decoded only while one of the 4 picture slots is free, so a
    decoded picture is never thrown away to make room.
  * Only if the video packet queue fills up (4096 packets) while queued
    audio drops below 100 ms are video packets decoded and dropped, so the
    sound keeps going. Pictures that come due late are skipped at display
    time.
  * `tests/fixtures/media/chunked.mp4` (video up to 1 s ahead of audio in
    file order) guards this. An earlier design decoded straight into the
    picture slots and showed only the first frame of such files.
* **Seeking.** Clicking the progress bar bumps a generation counter. The
  decoder thread seeks backwards to a keyframe, flushes the decoders, clears
  the audio stream, and discards output before the target. The displayed
  time jumps immediately.
* Without an audio device (or with `SDL_AUDIO_DRIVER=dummy`), audio plays
  silently against the wall clock.
* **Memory.** When playback ends (or fails), the UI closes the player at
  once: file bytes, decoders, packet queues and picture slots are freed, and
  only the status and the last picture's texture are kept. Pressing Play
  again reads the file back from the disk cache.

## 5. Hardening against hostile files

FFmpeg parsers are a classic attack surface. All decoding goes through
`media/ff_source.c`:

| Threat | Defence |
| ------ | ------- |
| Demuxer opens other files or URLs (HLS, concat, MOV references) | Input comes from memory through a custom AVIO reader; `io_open` is a deny-all callback; `protocol_whitelist=none` |
| Rarely used, less audited parsers | `format_whitelist`: `png_pipe, jpeg_pipe, gif, webp_pipe, mp3, aac, ogg, wav, flac, mov, matroska`. `codec_whitelist` for decoders, also applied to the decoders `avformat_find_stream_info` opens |
| Decompression bomb (e.g. a PNG header claiming 100000×100000) | Dimensions are checked against 16384 px per side and 40 Mpx **before** a decoder opens; FFmpeg's own `max_pixels` is a second guard. `tests/fixtures/media/bomb.png` checks this |
| Stream-count blowup | At most 8 streams (`max_streams`, checked again after probing) |
| CPU exhaustion | A first video frame must appear within 600 packets; thumbnails are decoded single-threaded |
| Oversized inputs | 25 MB file cap, checked before every allocation (disk reads, network transfers, protocol size fields) |
| Cache poisoning / wrong file | Downloads are hashed and must equal the digest before they are cached (`ERR_INTEGRITY`); cache files are opened with `O_NOFOLLOW` |
| Malicious save target | Exports open the chosen path with `O_NOFOLLOW`; the dialog's default is only the sanitized display name |
| FIFO / device picked as upload | `O_NONBLOCK` open, regular files only |

FFmpeg's own logging is turned off. Failures are reported as `ErrCode`s.

### Tests

* `test_media_decode` decodes every fixture. It then feeds truncated prefixes
  (every length up to 64 bytes, then about 40 cuts) and 48 rounds of
  deterministic bit flips of each PNG, JPEG, GIF, MP3, WAV and MP4 to every
  entry point. Each must fail with an `ErrCode` or return a well-formed
  image under ASan/UBSan. It also covers the disk cache and `media_read_file`
  error codes (oversized, empty, missing, unreadable, directory).
* `test_attachment_errors` stages oversized, empty, unreadable, missing,
  directory, and overflow (> 10) files through a real `MediaWorker` in both
  the main and thread composers, plus simulated server upload failures,
  verifying that failed cards do not hang or vanish silently and that the
  error notice renders and dismisses cleanly.
* `test_media_player` plays, pauses, seeks and restarts real files, plays
  truncated and corrupted ones, and closes players while they are still
  loading.
* `tests/fuzz/fuzz_media.c` and `fuzz_protocol.c` are libFuzzer targets
  (`-DCLACK_FUZZ=ON`, needs an LLVM clang with libFuzzer). Their replay
  drivers always run in `ctest` over `tests/fixtures/`.

## 6. Supported formats

| Kind | Containers | Codecs | Shown as |
| ---- | ---------- | ------ | -------- |
| Image | PNG, JPEG, GIF (first frame), WebP | png, mjpeg, gif, webp | Inline picture |
| Audio | MP3, AAC (ADTS), Ogg, FLAC, WAV, M4A | mp3, aac, vorbis, opus, flac, PCM s16/s24/s32/f32/u8 | Player card (play/pause, seek bar, time) |
| Video | MP4 / MOV, Matroska / WebM | h264, hevc, vp8, vp9, av1, mpeg4 (+ any of the audio codecs) | Thumbnail; plays inline |
| File | Anything else (or a media file that fails to probe) | none | Name, size and **Save** |

Codec availability depends on how the local FFmpeg was built (Homebrew's
build includes all of the above).

## 7. Known limitations

* The partial file of an upload that is never finished stays in the hub's
  blob directory: storage cleanup removes unreferenced blobs, not partial
  files.
* Downloads restart from the beginning after a dropped connection (uploads
  resume). They are held in memory until verified (at most 25 MB each).
* One file plays at a time.
* Seeking is by click on the bar, or with the Left and Right keys (5 s) in
  the media viewer. The bar cannot be dragged yet.
