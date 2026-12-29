# Screen Sharing, Capture Permissions & Call Privacy (Part 19)

This document describes Clack's per-OS screen capture architecture (`src/media/screen_capture.h`), OS permission boundaries, and privacy/security invariants for Group Huddles.

---

## 1. Per-OS Capture Backends

Clack isolates OS-specific screen capture behind a single opaque C11 interface (`ScreenCapture`) so UI and networking code never touch platform headers:

| Platform | Implementation | Mechanism | Permission / Consent Model |
| :--- | :--- | :--- | :--- |
| **macOS** | `src/media/screen_capture_macos.m` | `ScreenCaptureKit` (`SCScreenshotManager`) display/window capture + `libswscale` BGRA→I420 | Checks `CGPreflightScreenCaptureAccess()` before opening any capture handle. If macOS Screen Recording permission is not granted in *System Settings → Privacy & Security → Screen Recording*, `screen_capture_open()` returns `ERR_UNAVAILABLE` and surfaces a clear notice to the user. |
| **Linux** | `src/media/screen_capture_linux.c` | PipeWire / XDG Desktop Portal abstraction | Detects active Wayland/X11 session (`WAYLAND_DISPLAY` / `DISPLAY`); never scrapes root windows silently without an explicit portal capture session. |
| **Windows** | `src/media/screen_capture_win32.c` | DXGI Desktop Duplication / GDI capture + `libswscale` BGRA→I420 | Enumerates primary display bounds via `GetSystemMetrics` and scales captured frames to bounded I420 dimensions (`<= CALL_VIDEO_MAX_W × CALL_VIDEO_MAX_H`). |

---

## 2. Security & Privacy Boundaries

1. **No Silent Capture:**
   - Capture handles (`ScreenCapture`, microphone, camera) are only opened while the user is actively in a call or huddle and has explicitly enabled the toggle.
   - Leaving a huddle or disconnecting closes `ScreenCapture` and `CallRecorder` immediately.
   - Whenever screen sharing is active, `PROTO_HUDDLE_SCREEN` is broadcast via `PACKET_HUDDLE_STATE` and an unmistakable `SCREEN SHARE LIVE` indicator is displayed.
2. **Mandatory Recording Disclosure:**
   - A recording holds the sound of the huddle: every participant plus your own microphone while it is not muted. It has no picture.
   - Starting local `.mkv` recording (`CallRecorder`, `src/media/call_recorder.c`) immediately sets `PROTO_HUDDLE_RECORDING` in `PACKET_HUDDLE_STATE`.
   - Every participant in the huddle sees a high-contrast `RECORDING IN PROGRESS` banner for the entire duration of the recording.
3. **End-to-End Encrypted Screen Frames & Annotations:**
   - In 1:1 calls, captured screen frames are scaled to 640×360, encoded, and encrypted with `MediaCrypto` (`MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN`).
   - In huddles, the same frames are encrypted with the sender's group key (`GroupMediaCrypto`) and relayed by the hub to every participant, who sees them as a large "…'s screen" tile. Drawing on a shared screen is only available in 1:1 calls.
   - Live viewer annotations (`src/media/screen_annotate.c`) use normalized `[0..65535]` coordinates, strict bounds checks (`<= 32` points per stroke, `<= 48` active strokes), and travel encrypted under `MEDIA_FLAG_ANNOTATE`.
4. **Local-Only Background Blur & Live Captions:**
   - Background blur (`src/media/video_blur.c`) runs purely on the local CPU on outgoing I420 camera frames before encryption.
   - Live captions (`src/media/captions.c`) are strictly opt-in (off by default) and strictly on-device — zero audio is ever transmitted to any cloud speech-to-text API. The audio reaches `whisper-cli` through a pipe and is never written to disk.
5. **Bounded Calendar `.ics` Import:**
   - `src/core/calendar.c` enforces a hard `512 KiB` file cap, `64` event cap, and extracts only `clack://` or `https://` meeting links without executing shell commands or fetching remote URLs automatically.

---

## Part 20 Updates: Linux PipeWire Portal & Interactive Annotations

- **Linux PipeWire + XDG Desktop Portal (`src/media/screen_capture_linux.c`):** When built with GIO (`CLACK_HAVE_GIO`), `screen_capture_open()` negotiates a user-consented `org.freedesktop.portal.ScreenCast` session (`CreateSession` -> `SelectSources` -> `OpenPipeWireRemote`) and manages the PipeWire remote file descriptor cleanly on `screen_capture_close()`.
- **Drawing on a shared screen (1:1 calls):** see the next section.
- **On-device captions:** see [Live Captions](#live-captions-huddles).

---

## Drawing on a Shared Screen (1:1 Calls)

While the other person shares their screen, the call bar shows a pencil. Turn it on, then drag on the picture.

- **Who can draw:** the viewer. The sharer sees the strokes on the "You (Screen)" preview in their own call panel. Clack does not draw over the sharer's real desktop.
- **When it is offered:** only while screen frames arrive. The sender marks them with `MEDIA_FLAG_SCREEN`, which is authenticated by the datagram's AEAD tag, so a camera picture never offers the pencil. A client older than this feature does not set the flag, so its share can be watched but not drawn on.
- **Live:** the stroke is sent as it grows. Each datagram carries the whole stroke under the same `stroke_id`, so the next one repairs a lost one.
- **Long strokes:** a stroke holds 32 points. A longer drag continues in a new stroke that starts at the last point.
- **Fading:** strokes fade out after 5 seconds. **Clear** removes them at once. When the viewer clears, the sharer's copy goes too; when the sharer clears, only their own view changes.
- **Limits on the receiver:** strokes are decoded with `annotate_decode()`, queued up to `CALL_ANNOTATE_QUEUE` (32) between frames, dropped beyond that, and ignored when this side is not sharing. The author is always the call peer, never a value from the network.

---

## Live Captions (Huddles)

The captions button in the huddle bar shows what the other participants say, as text. It is off by default.

**Setting it up**

1. Install whisper.cpp, which provides `whisper-cli` (macOS: `brew install whisper-cpp`). Clack looks in `PATH`, then in the Homebrew folders, because an app started from Finder does not get the shell's `PATH`.
2. Download a speech model in ggml format, such as `ggml-base.en.bin` (English) or `ggml-base.bin` (many languages, detected automatically).
3. Choose the file in **Settings > Audio & Video**, or in the huddle when captions ask for it.

If something is missing, the caption area says what.

**How it works**

- `huddle_media_mix()` hands each participant's decoded sound to `CaptionEngine` (`src/media/caption_engine.c`) before it is mixed, so every line has the right name.
- A clip ends after half a second of silence, or after 6 seconds of speech. Sounds shorter than a quarter of a second are dropped.
- One background thread runs `whisper-cli` once per clip, with the WAV on stdin and the text on stdout. A run is killed after 20 seconds, or at once when captions stop.
- If transcription is slower than the conversation, the oldest waiting clip is dropped (`CAPTION_MAX_CLIPS`, 8), so captions stay current.
- The last three lines are shown, each for 8 seconds. Nothing is saved.

**Limits**

- Huddles only, not 1:1 calls. Your own speech is not captioned.
- macOS and Linux only. The Flatpak sandbox cannot see a `whisper-cli` installed on the host.
- The other participants are not told that you turned captions on, because nothing is kept or sent.
