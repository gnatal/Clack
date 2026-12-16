# Screen Sharing, Capture Permissions & Call Privacy (Part 19)

This document describes Clack's per-OS screen capture architecture (`src/media/screen_capture.h`), OS permission boundaries, and privacy/security invariants for Group Huddles.

---

## 1. Per-OS Capture Backends

Clack isolates OS-specific screen capture behind a single opaque C11 interface (`ScreenCapture`) so UI and networking code never touch platform headers:

| Platform | Implementation | Mechanism | Permission / Consent Model |
| :--- | :--- | :--- | :--- |
| **macOS** | `src/media/screen_capture_macos.c` | CoreGraphics display/window enumeration + dynamic capture symbols + `libswscale` BGRA→I420 | Checks `CGPreflightScreenCaptureAccess()` before opening any capture handle. If macOS Screen Recording permission is not granted in *System Settings → Privacy & Security → Screen Recording*, `screen_capture_open()` returns `ERR_UNAVAILABLE` and surfaces a clear notice to the user. |
| **Linux** | `src/media/screen_capture_linux.c` | PipeWire / XDG Desktop Portal abstraction | Detects active Wayland/X11 session (`WAYLAND_DISPLAY` / `DISPLAY`); never scrapes root windows silently without an explicit portal capture session. |
| **Windows** | `src/media/screen_capture_win32.c` | DXGI Desktop Duplication / GDI capture + `libswscale` BGRA→I420 | Enumerates primary display bounds via `GetSystemMetrics` and scales captured frames to bounded I420 dimensions (`<= CALL_VIDEO_MAX_W × CALL_VIDEO_MAX_H`). |

---

## 2. Security & Privacy Boundaries

1. **No Silent Capture:**
   - Capture handles (`ScreenCapture`, microphone, camera) are only opened while the user is actively in a call or huddle and has explicitly enabled the toggle.
   - Leaving a huddle or disconnecting closes `ScreenCapture` and `CallRecorder` immediately.
   - Whenever screen sharing is active, `PROTO_HUDDLE_SCREEN` is broadcast via `PACKET_HUDDLE_STATE` and an unmistakable `SCREEN SHARE LIVE` indicator is displayed.
2. **Mandatory Recording Disclosure:**
   - Starting local `.mkv` recording (`CallRecorder`, `src/media/call_recorder.c`) immediately sets `PROTO_HUDDLE_RECORDING` in `PACKET_HUDDLE_STATE`.
   - Every participant in the huddle sees a high-contrast `RECORDING IN PROGRESS` banner for the entire duration of the recording.
3. **End-to-End Encrypted Screen Frames & Annotations:**
   - Captured screen frames are scaled to bounded even dimensions (`<= 1280×720`) before encoding and encrypted with `GroupMediaCrypto` (`MEDIA_FLAG_SCREEN`).
   - Live viewer annotations (`src/media/screen_annotate.c`) use normalized `[0..65535]` coordinates, strict bounds checks (`<= 32` points per stroke, `<= 48` active strokes), and travel encrypted under `MEDIA_FLAG_ANNOTATE`.
4. **Local-Only Background Blur & Live Captions:**
   - Background blur (`src/media/video_blur.c`) runs purely on the local CPU on outgoing I420 camera frames before encryption.
   - Live captions (`src/media/captions.c`) are strictly opt-in (off by default) and strictly on-device — zero audio is ever transmitted to any cloud speech-to-text API.
5. **Bounded Calendar `.ics` Import:**
   - `src/core/calendar.c` enforces a hard `512 KiB` file cap, `64` event cap, and extracts only `clack://` or `https://` meeting links without executing shell commands or fetching remote URLs automatically.

---

## Part 20 Updates: Linux PipeWire Portal & Interactive Annotations

- **Linux PipeWire + XDG Desktop Portal (`src/media/screen_capture_linux.c`):** When built with GIO (`CLACK_HAVE_GIO`), `screen_capture_open()` negotiates a user-consented `org.freedesktop.portal.ScreenCast` session (`CreateSession` -> `SelectSources` -> `OpenPipeWireRemote`) and manages the PipeWire remote file descriptor cleanly on `screen_capture_close()`.
- **Interactive Remote Screen-Share Annotations (`src/media/screen_annotate.h`):** `annotate_drag_begin`, `annotate_drag_move`, and `annotate_drag_end` convert viewport-normalized pointer drags directly into fading `ANNOTATE_FREEHAND` strokes transmitted over `GroupMediaCrypto`.
- **On-Device Captions (`src/media/captions.c`):** `captions_transcribe_wav_file` and `captions_transcribe_pcm_s16` invoke `whisper-cli` strictly via `plat_spawn` with an explicit argv array (never a shell) on bounded local PCM audio.
