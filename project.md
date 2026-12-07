# Anti-Electron C Chat Client — Implementation Plan

## Baseline Stack
* **Language:** C99 / C11
* **Windowing, Input, Audio & Camera:** SDL3
* **UI Layout Engine:** Clay (single-header flexbox layout)
* **Local Storage & Caching:** SQLite
* **Cryptography & TLS:** `libsodium` / `mbedTLS`
* **Memory Management:** Frame-level Arena Allocators for UI, explicit ownership for network/media buffers

---

## Phase 1: Only Text

### Part 1: Basic P2P Chat (Direct Messages)

#### Goals
* Establish the core C project architecture (build system, frame arena allocator, Clay + SDL3 render loop).
* Send and receive real-time UTF-8 text messages between two peers over a network.
* Persist chat history locally so messages survive app restarts.

#### Tests
* **Unit:** Arena allocator reset/bounds tests; message serialization/deserialization (length-prefixed framing) with malformed, empty, and oversized payloads.
* **Integration:** Two local client instances exchanging 1,000 rapid messages without dropped packets, deadlocks, or UI freezes.
* **Sanitizers:** Full run under AddressSanitizer (`-fsanitize=address,undefined`) and Valgrind/LeakSanitizer with zero memory leaks.

#### Tasks
1. Set up CMake/Makefile with strict warnings (`-Wall -Wextra -Werror`) and sanitizer build profiles.
2. Build the SDL3 + Clay window loop with a basic scrollable message list and single-line text input box (cursor, backspace, copy/paste).
3. Design a binary or JSON wire protocol (length-prefixed TCP frames) and run networking on a dedicated background thread communicating with the UI thread via a lock-free ring buffer or mutex-protected queue.
4. Implement peer discovery/connection (direct `IP:port` first, or a minimal signaling relay server for NAT traversal).
5. Store sent and received messages in a local SQLite database.

#### Knowledge Documentation
* `documentation/architecture.md`: Threading model (UI thread vs. Network I/O thread) and memory ownership rules (frame arena vs. heap/SQLite).
* `documentation/protocol_v1.md`: Exact byte layout of message packets, framing headers, and error codes.

#### Security Risks Assessment
* **Buffer Overflows / Untrusted Input:** A malicious peer sending a huge length prefix or non-null-terminated string could crash or hijack the client.
  * *Mitigation:* Enforce strict maximum frame sizes (e.g., 64 KB for text) before allocating, and validate UTF-8 sequences.
* **Plaintext Eavesdropping:** Raw TCP sockets expose messages on the network.
  * *Mitigation:* Wrap connections in TLS (`mbedTLS`) or use a Noise Protocol handshake via `libsodium` from day one.

#### Next Steps
* *Observation:* Avoid over-engineering NAT traversal (STUN/TURN) in Part 1—test on `localhost` or LAN first. If the UI feels sluggish when typing, verify that text is only re-measured when it changes rather than every frame. Once two instances reliably chat with low RAM overhead (typically under ~20 MB), move to Part 2.

---

### Part 2: Channels (Multi-User Chats & Management)

#### Goals
* Transition from 1-to-1 sockets to a multi-user architecture (either a lightweight central C server or a peer-mesh/gossip model).
* Support creating channels, inviting/adding users, switching channels in a sidebar, and tracking unread counts.

#### Tests
* **Load/Concurrency:** Simulate 50+ concurrent mock clients posting to 5 channels simultaneously; verify the UI maintains 60+ FPS and messages stay in deterministic order.
* **State Sync:** Disconnect a client for 60 seconds, send messages in a channel, reconnect, and verify missed messages backfill cleanly without duplicates.

#### Tasks
1. Build a lightweight central relay/hub server in C (using `epoll`/`kqueue`/`WSAPoll` or `libuv`) to handle channel state, fan-out broadcasting, and message ordering.
2. Expand the SQLite schema to include `users`, `channels`, `channel_members`, and `last_read_message_id`.
3. Build the Slack-style 3-pane Clay layout: Channel Sidebar, Active Chat Feed, and Member List.
4. Implement channel creation modals, user invitation flows, and real-time presence indicators (online/offline).
5. Add virtualized scrolling (only lay out and render visible messages in the viewport) so channels with 50,000+ messages stay fast.

#### Knowledge Documentation
* `documentation/server_architecture.md`: Event loop design, fan-out strategy, and message ID/timestamp ordering rules.
* `documentation/db_schema.md`: Entity-Relationship diagram for local SQLite cache and server state.

#### Security Risks Assessment
* **Unauthorized Channel Access:** Clients requesting history or posting to channels they do not belong to.
  * *Mitigation:* Enforce all membership checks server-side using authenticated session tokens; do not trust client-supplied user IDs.
* **SQL Injection:** Constructing SQLite queries with `snprintf`.
  * *Mitigation:* Strictly use parameterized prepared statements (`sqlite3_prepare_v2` + `sqlite3_bind_*`).
* **Denial of Service (Flooding):** A single user spamming a channel.
  * *Mitigation:* Implement per-user token-bucket rate limiting on the server.

#### Next Steps
* *Observation:* Shifting from P2P to a central server (or hybrid) is the largest architectural pivot in the project. Keep the server simple—a fast message router plus SQLite store—so backend operations do not stall work on the C client.

---

## Phase 2: Audios and Files

### Part 3: Sending Audio, Video, and Images to P2P Chats

#### Goals
* Allow users to attach, upload, download, and render images inline, play audio clips, and preview/play video files in chat.
* Keep the UI responsive during large file transfers and media decoding.

#### Tests
* **Fuzzing:** Feed corrupted/truncated PNG, JPEG, MP3, and MP4 files to the decoders to ensure graceful error handling rather than crashes.
* **Memory:** Send and scroll past 100 high-resolution images; verify GPU texture memory is evicted (LRU cache) and RAM returns to baseline.

#### Tasks
1. Separate binary file transfers from the text WebSocket/TCP stream (e.g., chunked transfer over a separate HTTP/REST endpoint or dedicated data stream with progress callbacks).
2. Integrate native file-picker dialogs (`SDL_ShowOpenFileDialog`) and drag-and-drop (`SDL_EVENT_DROP_FILE`).
3. **Images:** Decode on a worker thread (using `stb_image` or `libpng`/`libjpeg-turbo`), upload to an SDL3 texture on the main thread, and manage an LRU texture cache.
4. **Audio:** Decode audio clips (`miniaudio` or `libopus`/`dr_mp3`) and play them through SDL3's audio stream API with a simple play/pause/scrub bar widget.
5. **Video:** Use `FFmpeg` (`libavcodec`/`libavformat`) on a background thread to extract thumbnails and decode video frames into a streaming SDL3 YUV texture.

#### Knowledge Documentation
* `documentation/media_pipeline.md`: Worker-thread decoding architecture, GPU texture cache eviction policy, and supported codecs.

#### Security Risks Assessment
* **Image/Video Decoder Vulnerabilities:** Media parsers in C are a common attack surface (e.g., decompression bombs where a small PNG expands to gigabytes of RAM).
  * *Mitigation:* Check image dimensions before allocating pixel buffers, cap max resolution/file size, and prefer battle-tested libraries over custom parsers.
* **Path Traversal:** A malicious sender naming a file `../../../../.bashrc`.
  * *Mitigation:* Avoid using the sender's filename on disk; store local cached files by their SHA-256 content hash.

#### Next Steps
* *Observation:* Implement **images first**, then **audio**, and leave **video** for last. Video decoding with FFmpeg adds significant build complexity; if it slows progress, ship Part 3 with inline images, audio playback, and downloadable video attachments (opening in the OS default player) before adding an embedded video player.

---

### Part 4: Sending Emojis and Emotes to Chats

#### Goals
* Render standard Unicode color emojis inline with text.
* Support custom server/workspace emotes (e.g., `:party_parrot:`) and an emoji picker popup with `:shortcode:` autocomplete.

#### Tests
* **Text Shaping:** Verify complex Unicode sequences—multi-codepoint ZWJ emojis, skin-tone modifiers, and mixed RTL/LTR text—wrap and align properly without splitting characters.
* **Performance:** Render a message wall containing 500 animated/static emotes at 60+ FPS.

#### Tasks
1. Upgrade the text pipeline to **FreeType + HarfBuzz** (or `SDL3_ttf` with HarfBuzz enabled) to support font fallback (routing emoji codepoints to a color emoji font like Noto Color Emoji or Apple/Segoe UI Emoji).
2. Build a glyph/emote **texture atlas** so repeated emojis are drawn in batched GPU calls instead of individual texture swaps.
3. Implement a lightweight tokenizer that detects `:shortcode:` patterns in message text and substitutes inline Clay image elements for custom emotes.
4. Add a floating Clay popup for the Emoji/Emote Picker and inline autocomplete when typing `:`.
5. Add message reactions (clicking an emoji beneath a message to toggle a reaction count).

#### Knowledge Documentation
* `documentation/text_rendering.md`: Font fallback chain, HarfBuzz shaping flow, and texture atlas packing strategy.

#### Security Risks Assessment
* **Unicode Spoofing & Rendering DoS:** Malicious "Zalgo" text (hundreds of combining diacritics) or bidirectional override characters (`U+202E`) can freeze text layout or spoof UI text.
  * *Mitigation:* Cap combining marks per grapheme cluster and strip/isolate dangerous bidi control characters.
* **Animated Emote Abuse:** Maliciously crafted GIF/WebP emotes with huge frame counts exhausting RAM.
  * *Mitigation:* Enforce strict dimension (e.g., `128x128`) and frame-count limits on upload.

#### Next Steps
* *Observation:* Text rendering is typically the hardest part of custom UI engines. If HarfBuzz + color emoji fonts take too long to wire up, start with a sprite-sheet approach (such as Twemoji PNGs) for emojis and custom emotes for consistent cross-platform visuals and faster C implementation.

---

## Phase 3: Calls and Utilities

### Part 5: Profile Management and Pictures

#### Goals
* Allow users to register/authenticate, edit their display name, bio, status message, and upload a cropped profile picture (avatar).
* Propagate profile updates to other connected clients in real time with efficient local caching.

#### Tests
* **Cache Invalidation:** User A changes their avatar; verify User B's client updates the avatar across all past messages and the member list without re-downloading unchanged avatars.
* **Auth:** Verify expired/tampered session tokens are rejected and password hashing works as expected.

#### Tasks
1. Implement authentication (Argon2id password hashing via `libsodium` on the server, returning a signed session token stored securely on the client).
2. Build the Profile Settings modal in Clay (text inputs for name/status, avatar upload button, and a simple square-crop preview).
3. Server-side image normalization: resize uploaded avatars to fixed sizes (e.g., `64x64` for chat feed, `256x256` for profile modal) and strip EXIF metadata.
4. Cache avatars locally by content hash (ETag) and render circular avatars using a simple fragment shader or rounded-corner Clay image clipping.

#### Knowledge Documentation
* `documentation/auth_and_profiles.md`: Authentication lifecycle, token storage (OS keychain integration notes), and avatar caching protocol.

#### Security Risks Assessment
* **EXIF Privacy Leaks:** Raw user photos often contain GPS coordinates and camera metadata.
  * *Mitigation:* Re-encode and strip all EXIF/metadata on the server before serving avatars to other users.
* **Credential Storage:** Saving plaintext passwords or tokens in a readable config file.
  * *Mitigation:* Store session tokens in the OS keychain (Windows Credential Manager, macOS Keychain, Linux Secret Service).

#### Next Steps
* *Observation:* Adding a circular avatar shader in SDL3 GPU/2D takes very little code and immediately gives the client a polished, commercial look.

---

### Part 6: Calls (Voice & Video)

#### Goals
* Enable real-time, low-latency 1-to-1 (and eventually channel) voice and video calls directly inside the C client.
* Provide mute/unmute, camera toggle, device selection, and basic network quality indicators.

#### Tests
* **Network Degradation:** Simulate 5–10% packet loss and 150ms jitter (using Linux `tc netem` or Clumsy on Windows); verify audio remains intelligible without crashing or drifting out of sync.
* **Hardware Hot-Plug:** Unplug a microphone or webcam mid-call; verify the client gracefully falls back or notifies the user instead of segfaulting.

#### Tasks
1. Integrate a lightweight C-compatible WebRTC or RTP/DTLS stack (such as `libdatachannel` via its C API, or `libnice` + `libsrtp` + `Opus`) to handle ICE/STUN/TURN NAT traversal and encrypted media transport.
2. **Audio Pipeline:** Capture microphone input via SDL3 audio streams, encode with **Opus** (20ms frames), transmit over UDP/SRTP, decode on the receiver, and run through a jitter buffer.
3. **Echo Cancellation (AEC):** Integrate a lightweight AEC/noise-suppression library (`SpeexDSP` or `RNNoise`) so speakers do not feed back into the mic.
4. **Video Pipeline:** Capture webcam frames using SDL3's camera API (`SDL_OpenCamera`), encode (H.264/VP8), transmit, decode, and render into a Clay video grid.
5. Build the call UI bar (active speaker highlight, mute/cam/hangup buttons).

#### Knowledge Documentation
* `documentation/realtime_media.md`: Signaling flow (SDP offer/answer over the existing chat server), STUN/TURN setup, and audio jitter-buffer tuning.

#### Security Risks Assessment
* **IP Address Leakage:** Direct P2P WebRTC/ICE reveals users' real IP addresses to each other.
  * *Mitigation:* Offer a "Relay Only (TURN)" privacy mode for users who want to hide their IP.
* **Unencrypted Media / Eavesdropping:** Raw RTP streams can be sniffed.
  * *Mitigation:* Mandate DTLS-SRTP encryption for all audio/video packets.
* **Mic/Cam Hijacking:** Ensuring hardware capture devices are strictly closed when a call ends.
  * *Mitigation:* Tie capture device lifetimes to an explicit call state machine and display an unmistakable hardware-active indicator in the UI.

#### Next Steps
* *Observation:* Build **voice-only first**. Audio calls are much simpler than video calls and immediately test signaling, ICE/NAT traversal, and the jitter buffer. Once voice calls are solid with echo cancellation, layering video on top is mostly adding a second media track.

---

## Post-Part 6 Roadmap (Missing Features)

### Messaging & Formatting
* **Threads / Replies:** Nested side-panel conversations to keep busy channels readable.
* **Markdown & Syntax-Highlighted Code Blocks:** Bold, italics, inline code, blockquotes, and multi-line code blocks with language highlighting.
* **Message Editing, Deletion & Pinning:** Including edit history indicators.
* **Full-Text Search:** Instant local search across all channels using SQLite's `FTS5` extension (with filters like `from:@user` or `in:#channel`).
* **Link Previews (Unfurling):** Fetching OpenGraph metadata (title, description, thumbnail) for pasted URLs.

### Workspace & Collaboration
* **Screen Sharing:** Capturing desktop/window frames during calls (PipeWire on Linux, ScreenCaptureKit on macOS, DXGI on Windows).
* **Roles & Permissions:** Workspace admins, moderators, private channels, and kick/ban controls.
* **Mentions & Notifications:** `@user`, `@here`, `@channel` parsing, plus native OS desktop notifications, system tray icon, and unread badge counts.
* **Webhooks & Bot API:** A simple HTTP/WebSocket API so external tools (GitHub, CI/CD) can post automated messages into channels.

### Polish, Accessibility & Production Readiness
* **End-to-End Encryption (E2EE):** Double Ratchet / MLS (Messaging Layer Security) so even the central server cannot read channel messages.
* **Keyboard-First Navigation:** `Ctrl+K` quick-switcher to jump between channels/DMs without touching the mouse.
* **HiDPI / Fractional Scaling & Theming:** Crisp rendering on 4K/Retina displays and customizable dark/light themes.
* **Auto-Updater & Packaging:** Signed installers (`.dmg`, `.msi`, `.AppImage`/Flatpak) and a delta-update mechanism.
* **Accessibility:** Screen-reader integration (UI Automation on Windows, NSAccessibility on macOS, AT-SPI on Linux).