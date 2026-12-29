# Clack Real-Time Media Architecture (Part 6: Voice & Video Calls)

This document covers the signaling flow, NAT traversal and IP-private relay
design, end-to-end encrypted UDP transport, audio DSP (AEC + noise
suppression), adaptive jitter buffer tuning, video codec pipeline, and
hardware lifetime invariants implemented in Part 6.

Implementation:
* Crypto: `src/crypto/media_crypto.h`, `src/crypto/media_crypto.c`
* Signaling & Jitter: `src/net/protocol.h/.c`, `src/net/call_wire.h`, `src/net/jitter.h/.c`
* Hub Signaling & UDP Relay: `server/features/calls/` (`hub_call.c`, `hub_huddle.c`, `hub_udp_relay.c`), `server/hub/hub_loop.c`
* DSP, Video & Call Engine: `src/media/call_dsp.h/.c`, `src/media/call_video.h/.c`, `src/media/call_engine.h/.c`
* Huddles: `src/media/huddle_media.h/.c`, `src/ui/app/calls/app_huddle.c`, `src/ui/app/calls/app_huddle_media.c`
* UI & Controls: `src/ui/app/calls/app_call.c`, `src/ui/components/panels/call_bar.h/.c`, `src/ui/components/dialogs/modals.c`

---

## 1. Signaling Flow (Over the Existing Encrypted Hub Link)

Calls reuse the authenticated, X25519 + XChaCha20-Poly1305 encrypted TCP chat
link (`protocol_v7.md`) as the signaling channel. No separate signaling server
is required.

```text
Caller (Alice)                      Hub (TCP + UDP Relay)                Callee (Bob)
  |                                        |                                  |
  |-- bind UDP, gen X25519 pubkey_A        |                                  |
  |-- CALL_START (chan, video, relay_only, |                                  |
  |               pubkey_A, ip_A, port_A) ->                                  |
  |                                        |-- verify membership & online     |
  |                                        |-- alloc call_id + 2x 16B tokens  |
  |<- CALL_RING (call_id, token_A, udp) ---|                                  |
  |                                        |-- CALL_RING (call_id, pubkey_A, ->
  |                                        |   peer_ip*, token_B, relay_udp)  |
  |                                        |        bind UDP, gen pubkey_B <--|
  |                                        |<- CALL_ACCEPT (call_id, pubkey_B,|
  |                                        |                relay_only, ...)  |
  |<- CALL_ANSWERED (pubkey_B, ip_B*,   ---|-- CALL_ANSWERED (pubkey_A, ...) ->
  |                  relay_only, token_A)  |                                  |
  |                                        |                                  |
  |  derive MediaCrypto(call_id, pubkey_B) |  derive MediaCrypto(call_id, pkA)|
  |  open mic/speaker/(cam)                |                open mic/spk/(cam)|
  |                                        |                                  |
  |<======= Encrypted UDP Media (Direct P2P or Zero-Knowledge Relay) ========>|
  |                                        |                                  |
  |-- CALL_HANGUP (call_id, reason) ------>|-- CALL_ENDED (call_id, reason) ->|
  |  close mic/speaker/cam, wipe keys      |      close mic/speaker/cam, wipe |
```

`*` **IP Privacy ("Relay Only" mode):** If *either* Alice or Bob enables
**Relay-Only Privacy Mode**, the hub zeros out `peer_ip` and `peer_udp_port`
in both `CALL_RING` and `CALL_ANSWERED`, and neither client ever advertises or
transmits to a direct peer address.

---

## 2. NAT Traversal, STUN-Lite, and Zero-Knowledge UDP Relay (TURN Equivalent)

The hub opens a non-blocking dual-stack (IPv4 and IPv6) UDP socket (`hub_call_open_udp`, preferring
the same port number as the TCP listener and falling back to an OS-assigned
port) polled directly in the hub's single `poll()` loop (`server/hub/hub_loop.c`).

1. **STUN-Lite Reflexive Probe (`0xC9` -> `0xCA`):**
   * Client sends `[0xC9][12-byte txn_id]`.
   * Hub replies `[0xCA][12-byte txn_id][observed_ipv4_be][observed_udp_port_be]`.
   * The address is `0` for a client seen over IPv6.
2. **Direct P2P + Automatic Relay Fallback (ICE-Lite):**
   * When neither participant enables Relay-Only mode, both endpoints transmit
     encrypted `MediaCrypto` datagrams (`0xC6...`) directly to the peer's UDP
     endpoint while also sending 17-byte relay registration keepalives every
     2 seconds to the hub.
   * The peer's address is the one its chat connection comes from, IPv4 or IPv6,
     with the UDP port the peer reported (`peer_ip`, [protocol v21](protocol_v21.md)).
     If this computer has no route to it (an IPv6 peer on an IPv4-only network),
     the call uses the relay from the start.
   * If no authenticated direct P2P datagram arrives for **1,500 ms**, at the start
     (for example behind symmetric NAT or restrictive firewalls) or later in the
     call (for example after a network change), the engine
     automatically fails over to the hub's UDP relay (`using_relay = true`).
   * If a direct authenticated packet arrives later (NAT hole-punch succeeds),
     the engine seamlessly upgrades back to direct P2P unless Relay-Only mode
     is enabled.
3. **Zero-Knowledge UDP Relay (`0xC8`):**
   * Envelope: `[u8 0xC8][u8 relay_token[16]][encrypted MediaCrypto datagram]`.
   * The hub matches the 16-byte random leg token in constant time
     (`crypto_bytes_equal`), records/updates the sender's `sockaddr_in`
     (supporting NAT rebinding), swaps in the peer leg's token, and forwards
     the ciphertext verbatim.
   * The hub **never** possesses call keys and cannot decrypt, inspect, or
     forge media payloads.

---

## 3. End-to-End Media Encryption (`MediaCrypto`)

All UDP media packets (audio, video fragments, ping/pong stats, keyframe
requests) are mandatorily encrypted using `libsodium` primitives only:

* **Key Exchange:** Fresh ephemeral X25519 keypairs per call (`crypto_kx`).
  Caller takes `CRYPTO_ROLE_CLIENT`, callee takes `CRYPTO_ROLE_SERVER`,
  yielding distinct directional `tx_key` and `rx_key`. X25519 secret keys are
  immediately zeroed after derivation.
* **Per-Datagram AEAD:** `crypto_aead_xchacha20poly1305_ietf` with:
  * **AAD (18 bytes):** `[0xC6][flags][call_id (BE 64)][seq (BE 64)]`.
  * **Nonce (24 bytes):** `[call_id (BE 64)][seq (BE 64)][direction_tag (64)]`.
    Because `seq` strictly increments from `1` and keys are per-call and
    per-direction, nonces never repeat.
  * **Tag:** 16-byte Poly1305 authentication tag.
* **Replay Protection:** 64-packet sliding bitmap window (`rx_highest_seq` +
  `uint64_t rx_window`), advanced **only after** AEAD verification succeeds.
  Duplicate packets and packets older than 63 behind the highest verified
  sequence number are rejected with `ERR_CRYPTO`.

---

## 4. Audio Pipeline, Echo Cancellation (AEC), and Jitter Buffer Tuning

### Capture, DSP & Opus Encoding
* **Format:** 48 kHz, mono, signed 16-bit PCM, fixed 20 ms frames (960 samples).
* **Capture/Playback:** SDL3 `SDL_OpenAudioDeviceStream` with hot-pluggable
  device selection.
* **DSP (`src/media/call_dsp.c`):**
  1. **80 Hz High-Pass Filter:** Strips DC offset and low-frequency fan rumble.
  2. **Acoustic Echo Cancellation (AEC):** 16 kHz sub-sampled 320-tap NLMS
     adaptive filter fed by far-end speaker playout (`call_dsp_feed_speaker`),
     with a double-talk detector (freezes adaptation when near-end speech
     exceeds `1.6x` far-end RMS) and gentle residual echo suppression. The
     16 kHz echo estimate is linearly interpolated back to 48 kHz and
     subtracted to preserve full-band voice clarity.
  3. **Noise Suppression:** Tracks ambient noise floor and applies a smooth
     soft-knee gain (up to -18 dB attenuation during pauses) with fast attack
     and slow release.
  4. **VAD:** Computes smoothed speech level and `is_speaking` with a 12-frame
     (240 ms) hangover timer for the UI's active speaker highlight.
* **Opus Codec:** `OPUS_APPLICATION_VOIP`, 32 kbps bitrate, in-band FEC
  enabled (`OPUS_SET_INBAND_FEC(1)`), expected loss hint 10%.

### Adaptive Jitter Buffer (`src/net/jitter.c`)
* **Capacity:** Fixed 32-slot ring (640 ms) with zero heap allocations during
  calls.
* **Jitter Estimator:** RFC 3550 §A.8 exponential moving average over packet
  transit time differences (`J += (|D| - J) / 16`).
* **Adaptive Target Depth:** `clamp(2 * jitter_ms + 20 ms, 40 ms, 240 ms)`.
  * Under clean LAN conditions: ~40 ms playout delay.
  * Under 150 ms jitter: automatically expands toward 200–240 ms to absorb
    bursts without starving playout.
* **Packet Loss Concealment (PLC):** Missing frames return `JITTER_POP_PLC`,
  driving `opus_decode(..., NULL, 0, ...)` to synthesize smooth concealed audio.
* **Drift Prevention:** When queued depth exceeds `target_frames + 4` (+80 ms),
  the oldest frame is smoothly dropped so latency never drifts upward after a
  network stall.

---

## 5. Video Pipeline (`src/media/call_video.c`)

* **Capture:** SDL3 camera API (`SDL_OpenCamera` / `SDL_AcquireCameraFrame` /
  `SDL_ReleaseCameraFrame`), scaled to 640×360 I420 via `libswscale` at 15 fps.
* **Codec:** VP8 (`libvpx` via FFmpeg `libavcodec`, `deadline=realtime`,
  `cpu-used=8`, `lag-in-frames=0`, 450 kbps, GOP = 30 frames).
* **MTU-Safe Fragmentation:** Encoded VP8 frames are split into fragments of at
  most 1,100 bytes (up to 64 fragments), encrypted per datagram, and
  reassembled by `CallVideoReasm`.
* **Fast Loss Recovery:** If a newer frame arrives while the previous frame is
  incomplete (or a decode fails), the receiver sends an encrypted
  `CALL_MEDIA_KEYFRAME_REQ`, forcing an immediate VP8 I-frame on the sender.
* **Screen or camera:** Screen frames carry `MEDIA_FLAG_SCREEN` next to `MEDIA_FLAG_VIDEO`,
  so the viewer knows when to offer drawing (see
  [`screen_sharing.md`](screen_sharing.md#drawing-on-a-shared-screen-11-calls)).
* **Safety Caps:** Decoded video dimensions are strictly bounded to 1280×720
  before buffer conversion.

---

## 6. Hardware Lifecycle & Hot-Plug Safety

* **Strict Hardware Binding:** Microphone (`SDL_AudioStream`) and webcam
  (`SDL_Camera`) handles are **only** opened inside `CALL_STATE_ACTIVE` (and
  camera only while `cam_enabled == true`). Ending a call (`call_engine_stop`)
  or clicking **Cam Off** closes the OS handle immediately.
* **Unmistakable UI Indicators:** The `MIC LIVE` and `CAM LIVE` badges in
  `call_bar.c` read `snap.is_mic_hw_open` (`mic_stream != NULL`) and
  `snap.is_cam_hw_open` (`camera != NULL`) directly — they cannot diverge from
  the real OS capture state.
* **Mid-Call Hot-Plug:** `SDL_EVENT_AUDIO_DEVICE_REMOVED` and
  `SDL_EVENT_CAMERA_DEVICE_REMOVED` close the unplugged handle under lock,
  notify the user via the status bar, and fall back to the system default audio
  device (or audio-only mode for a disconnected webcam) without segfaulting.

---

## Huddle Media

A huddle uses the same `CallEngine` as a 1:1 call, started with `call_engine_start_huddle()`. The differences:

- **Relay only:** all media goes through the hub's UDP relay. There is no direct path, so participants never learn each other's IP address. The engine starts when the hub sends this client its relay port and token.
- **Keys:** `HuddleMedia` seals with one sender key and opens with one key per participant (`GroupMediaCrypto`, [protocol_v17.md](protocol_v17.md)). The person who starts a huddle does not know its id yet, so the keypair is made first and tied to the id with `group_media_crypto_bind()` when the hub answers. The keypair must not change at that point: its public key was already sent.
- **Sound:** each participant has a jitter buffer and an Opus decoder. Every 20 ms one frame from each is added up, clipped to 16 bits and played. The loudest recent participant is the active speaker.
- **Video:** each participant has a VP8 decoder and a last frame. `MEDIA_FLAG_SCREEN` tells a shared screen from a camera. A picture with no new frame for 3 seconds is hidden.
- **Keyframes:** a receiver asks for one after a lost or undecodable frame, and a sender answers, each at most once per 500 ms. A sender also makes one when membership changes.
- **Captions:** when they are on, each participant's decoded sound also goes to a `CaptionEngine`. See [screen_sharing.md](screen_sharing.md#live-captions-huddles).
- **One conversation at a time:** joining a huddle ends a 1:1 call, and starting or accepting a call leaves the huddle. An incoming call still rings during a huddle.
- **If the relay cannot be reached:** the huddle panel says that there is no sound.
