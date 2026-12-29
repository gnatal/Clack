# `src/media/` Notes

Extracted code comments for `src/media/`, anchored by file and nearby symbol.

## `avatar.c`
- **File overview:** Profile pictures: square crop, scaling, PNG re-encode, circle mask.
- `static ErrCode avatar_scale_square_region(const MediaImage *image, AvatarCrop crop, uint32_t out_px,` — Scales the square chosen by `avatar_crop_rect` to out_px. The float rect is truncated, then clamped again as integers, so the source pointer can never leave the image.
- `size_t bytes = (size_t)out_px * (size_t)out_px * 4u;` — out_px <= MEDIA_MAX_THUMB_SIDE: no overflow.
- `static ErrCode avatar_check_source(ByteSlice source, size_t max_bytes, uint32_t max_side) {` — Sniff and probe before decoding: only images, and only within the side limit, ever reach a pixel buffer.
- `float dx = (float)x + 0.5f - radius;` — Distance from the pixel centre to the circle centre.
- `float coverage = radius - sqrtf(dx * dx + dy * dy) + 0.5f;` — 1 inside, 0 outside.

## `avatar.h`
- **File overview:** Profile pictures (Part 5), client side. The hub's half is `avatar_normalize.c`.
- **File overview:** Both ends crop and re-encode: the client so that it uploads a small square PNG instead of a 10 MB photo, the hub because it never trusts what a client sends. Re-encoding from decoded pixels is also what strips EXIF and every other metadata block (GPS position, camera serial, ...): only the pixels survive. CPU-heavy: worker threads only.
- `ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out...` — Decodes a still image (PNG, JPEG, GIF, WebP: sniffed, never trusted by name), at most max_bytes and max_side pixels on each side (checked before any pixel buffer exists), takes the largest centered square and scales it to out_px x out_px. ERR_UNSUPPORTED_FORMAT for anything else.
- `ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, AvatarCrop crop,` — `media_avatar_crop` with the pan and zoom chosen in the crop editor.
- `ErrCode media_avatar_decode(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t preview_side,` — The whole picture, for the crop editor, behind the same sniff, probe and size checks as the crop itself.
- `ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len);` — Encodes RGBA pixels as a PNG in memory. *out_bytes is owned (bigbuf_free).
- `void media_image_mask_circle(MediaImage *image);` — Makes everything outside the inscribed circle transparent, with a one-pixel anti-aliased edge (avatars are drawn as circles). Square only.

## `avatar_normalize.c`
- **File overview:** The hub's side of a profile picture: PNG in, two square PNGs out. It is the only media decoding the hub does. libpng alone (no FFmpeg) keeps the attack surface small and lets the server link statically on stock Alpine.
- `static ErrCode avatar_check_source(ByteSlice source) {` — PNG only: every Clack client crops and re-encodes to PNG before uploading (`worker_prepare_avatar`).
- `if (png->width > AVATAR_MAX_SOURCE_SIDE || png->height > AVATAR_MAX_SOURCE_SIDE) {` — Checked from the header before the pixel buffer exists. At most 2048 x 2048 x 4 bytes, so the size cannot overflow.
- `static PixelSpan avatar_source_span(uint32_t out_index, uint32_t out_px, uint32_t side) {` — The source pixels one output pixel covers. Clients upload AVATAR_UPLOAD_PX (512), so both renditions are exact 2x2 and 8x8 averages. A smaller source repeats pixels.
- `static void avatar_average(const SquareView *view, PixelSpan cols, PixelSpan rows, uint8_t ou...` — Colors are weighted by alpha, so transparent pixels do not darken the edges.
- `if (png_image_write_to_memory(&png, bytes, &len, 0, pixels, 0, NULL) == 0) {` — Fails when the PNG does not fit AVATAR_MAX_BYTES; even noise at AVATAR_LARGE_PX does (`test_worst_case_fits_the_cap`).

## `avatar_normalize.h`
- `typedef struct {` — The two sizes the hub serves (AVATAR_LARGE_PX, AVATAR_SMALL_PX), as owned (bigbuf) PNGs.
- `ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out);` — Source of at most AVATAR_MAX_SOURCE_BYTES / AVATAR_MAX_SOURCE_SIDE. ERR_UNSUPPORTED_FORMAT for anything but a valid PNG. Only pixels survive, so metadata is stripped. Worker threads only.

## `cache.c`
- `static ErrCode cache_write_all(int fd, const uint8_t *data, size_t len) {` — Small file helpers
- `return ERR_IO;` — Shorter than fstat said: changed underneath us.
- `static ErrCode cache_read_fd(int fd, uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len) {` — Reads an already opened regular file of at most max_bytes.
- `return ERR_TOO_LARGE;` — Checked before allocating.
- `ErrCode media_cache_open(const char *dir, MediaCache **out_cache) {` — Cache
- `if (ea->touch_seq != eb->touch_seq) {` — Untouched files (touch_seq == 0) are older than touched ones; tie-break by mtime then seq.
- `cache_record_touch((MediaCache *)(uintptr_t)cache, sha256);` — Logical touch for LRU eviction (cast away const for cache metadata only); the 1024-entry `touches` table is allocated lazily on the first touch so text-only workspaces pay 0 bytes.
- `int fd = plat_open(dest_path, O_WRONLY | O_CREAT | O_TRUNC | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,` — The user chose this path in a save dialog (which asks before replacing a file). Never follow a symlink planted at that name.
- `int fd = plat_open(path, O_RDONLY | PLAT_O_CLOEXEC | PLAT_O_NONBLOCK, 0);` — O_NONBLOCK: opening a FIFO the user picked must not hang the worker. `plat_open` failures map `EACCES`/`EPERM` to `ERR_FORBIDDEN` and `ENOENT`/`ENOTDIR` to `ERR_NOT_FOUND` so the UI explains why a file could not be read; `cache_read_fd` takes `empty_err` so `media_read_file` reports 0-byte user files as `ERR_FRAME_EMPTY` while `media_cache_read` keeps `ERR_NOT_FOUND` for an empty cache file.

## `cache.h`
- `#define MEDIA_CACHE_PATH_BYTES 1024u` — Local disk cache of attachment blobs: one file per blob in a private directory (mode 0700), named by the lowercase hex SHA-256 of its content. Remote file names never become paths (CLAUDE.md §1, path traversal).
- `#define MEDIA_CACHE_PATH_BYTES 1024u` — Files are written to a temporary name and renamed into place, so a reader never sees a partial file. A blob from the network is only written after its digest matches (media_cache_put).
- `#define MEDIA_CACHE_PATH_BYTES 1024u` — Blocking file I/O: call from worker threads only, never the UI thread.
- `#define MEDIA_CACHE_DEFAULT_MAX_MB 1024u` — Part 18: default client disk cache LRU cap (1 GiB).
- `void media_cache_set_max_bytes(MediaCache *cache, uint64_t max_bytes);` — Part 18: configurable LRU disk cache cap (0 = unlimited).
- `ErrCode media_cache_evict(MediaCache *cache, uint64_t *out_bytes_after, uint32_t *out_evicted...` — Evicts least-recently-used blobs until total cached bytes <= max_bytes. Optional out-pointers receive remaining bytes and number of evicted files.
- `ErrCode media_cache_total_bytes(const MediaCache *cache, uint64_t *out_bytes);` — Computes total bytes currently stored in the cache directory.
- `ErrCode media_cache_path(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],` — "<dir>/<hex digest>".
- `bool media_cache_has(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], uint...` — True when the blob is cached with exactly `size` bytes.
- `ErrCode media_cache_put(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], ByteSli...` — Hashes `bytes` and writes them only if the digest matches (ERR_INTEGRITY otherwise). For data from the network.
- `ErrCode media_cache_put_trusted(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Writes bytes whose digest the caller just computed itself (local uploads).
- `ErrCode media_cache_read(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Reads a cached blob into a new buffer (release with bigbuf_free). ERR_NOT_FOUND if absent, ERR_TOO_LARGE above max_bytes.
- `ErrCode media_cache_export(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],` — Copies a cached blob to a destination the user picked in a save dialog.
- `ErrCode media_read_file(const char *path, uint64_t max_bytes, uint8_t **out_bytes, size_t *ou...` — Reads a regular file the user chose (upload source) into a new buffer (release with bigbuf_free). Returns `ERR_TOO_LARGE` above `max_bytes`, `ERR_FRAME_EMPTY` for 0-byte files, `ERR_FORBIDDEN` on permission denied, `ERR_NOT_FOUND` when missing, and `ERR_IO` for directories, devices, or other read errors.

## `call_dsp.c`
- `#define HP_ALPHA            0.9895f` — ~80 Hz cutoff at 48 kHz.
- `#define NLMS_MU             0.35f` — Adaptation step size.
- `#define NLMS_EPS            1e-4f` — Regularization floor.
- `#define NLMS_MIN_REF_ENERGY 2e-4f` — Skip adapting during far-end silence.
- `#define DTD_RATIO           1.6f` — Freeze AEC when near-end >> far-end.
- `#define NS_MIN_GAIN         0.12f` — -18 dB noise floor attenuation.
- `#define VAD_THRESHOLD       0.018f` — RMS threshold for active speech.
- `#define VAD_HANGOVER        12u` — 240 ms hold so indicator stays steady.
- `float energy = 0.0f;` — 3:1 boxcar decimation (48 kHz -> 16 kHz) into the speaker reference ring.
- `float near_sq = 0.0f;` — Compute near-end RMS for double-talk detection.
- `uint32_t frame_start = (dsp->ref_write + CALL_DSP_REF_HIST - CALL_DSP_SUB_SAMPLES) %` — Start index in ref_ring corresponding to the start of the most recent speaker frame (CALL_DSP_SUB_SAMPLES samples behind ref_write).
- `float echo_est = 0.0f;` — FIR dot product & reference energy over CALL_DSP_AEC_TAPS.
- `if (far_active && !double_talk && ref_power > NLMS_MIN_REF_ENERGY) {` — Adapt weights when far-end is active and near-end isn't shouting over it.
- `mic_48k[base + 0u] -= prev_echo + (echo_est - prev_echo) * (1.0f / 3.0f);` — Linearly interpolate 16 kHz echo estimate back to 48 kHz and subtract.
- `if (far_active && !double_talk) {` — Gentle residual echo suppression when far-end is loud and error is small.
- `if (rms < dsp->noise_floor) {` — Track ambient noise floor quickly downwards, slowly upwards during quiet.
- `float snr = rms / (dsp->noise_floor + 1e-6f);` — Soft-knee gain based on SNR above noise floor.
- `float g = dsp->ns_gain;` — Smooth gain attack (fast open) / release (gentle close) per sample.
- `float sq = 0.0f;` — Measure post-processed RMS for VAD and write back to S16.

## `call_dsp.h`
- `#define CALL_AUDIO_RATE          48000u` — Lightweight voice DSP pipeline for Part 6 real-time calls (48 kHz mono, 20 ms = 960 samples per frame). Pure C11, zero heap allocations per frame: 80 Hz DC/rumble high-pass filter. Acoustic Echo Cancellation (AEC): 16 kHz sub-sampled NLMS adaptive filter (320 taps = 20 ms direct + delay alignment) with double-talk detection and residual echo suppression, subtracted cleanly from the full-band 48 kHz mic signal. Adaptive noise-floor estimation and soft-knee noise suppression. Voice Activity Detection (VAD) with hangover for UI speaker highlight.
- `#define CALL_AUDIO_FRAME_SAMPLES 960u` — 48000 * 20 / 1000
- `#define CALL_DSP_DECIM           3u` — 48 kHz -> 16 kHz for AEC filter.
- `#define CALL_DSP_SUB_SAMPLES     (CALL_AUDIO_FRAME_SAMPLES / CALL_DSP_DECIM)` — 320
- `#define CALL_DSP_AEC_TAPS        320u` — 20 ms adaptive impulse response at 16 kHz.
- `float hp_prev_in;` — High-pass filter state (80 Hz @ 48 kHz).
- `float ref_ring[CALL_DSP_REF_HIST];` — NLMS adaptive echo canceller (16 kHz domain).
- `float noise_floor;` — Adaptive noise suppressor.
- `float speech_level;` — Voice activity detection (VAD).
- `float speech_level;` — Smoothed 0..1 amplitude for UI meter.
- `void call_dsp_feed_speaker(CallDsp *dsp, const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);` — Feed one 20 ms frame (960 samples) of far-end audio just sent to speakers.
- `void call_dsp_process_mic(CallDsp *dsp, int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);` — Process one 20 ms frame (960 samples) captured from the microphone in place. Updates dsp->is_speaking and dsp->speech_level.
- `float call_dsp_frame_level(const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);` — Computes smoothed RMS level (0..1) for a raw 20 ms frame (used for remote speaker activity highlight without altering playback audio).

## `call_engine.c`
- `static ErrCode call_grab_screen(CallEngine *e, int64_t now_ms) {` — A share is live (`screen_enabled`) only once a frame was captured. Until then the snapshot says `is_screen_starting` and the camera keeps sending, so nobody is told about a share that the system dialog may still refuse.
- `static bool annotate_queue_push(AnnotateQueue *q, const AnnotateStroke *stroke) {` — A growing stroke is sent whole each time, so a newer copy replaces the queued one. When the queue is full, new strokes are dropped: a flooding peer costs fixed memory.
- `static void call_flush_annotations(CallEngine *e, int64_t now_ms) {` — Runs on the call thread, the only one that may seal datagrams (`MediaCrypto` keeps a send counter). The UI only fills the queue.
- `e->is_remote_screen = (flags & MEDIA_FLAG_SCREEN) != 0;` — The flag is in the authenticated header, so only the peer can set it.
- `uint32_t pref_mic_id;` — Preferred devices (0 = system default). Guarded by lock.
- `CallState state;` — Active state (guarded by lock).
- `MediaCrypto *crypto;` — Crypto & codecs (owned by engine; destroyed on stop).
- `SDL_AudioStream *mic_stream;` — Hardware handles (guarded by lock; strictly NULL when CALL_STATE_IDLE).
- `VideoBuf local_video;` — Shared video buffers (guarded by lock).
- `bool is_local_speaking;` — Telemetry (guarded by lock).
- `uint32_t audio_seq;` — Worker-only counters.
- `static void be_put_u16(uint8_t *out, uint16_t v) {` — Small helpers
- `static ErrCode call_open_udp_locked(CallEngine *e) {` — UDP socket & sending
- `static bool call_resolve_relay(const CallEngine *e, const char *host, uint16_t port, PlatUdpAdd...` — The socket is opened before the hub's address is known, so it is dual-stack and an IPv4 relay is reached through a mapped address.
- `static void call_close_mic_locked(CallEngine *e) {` — Hardware device lifecycle (lock held)
- `e->camera = SDL_OpenCamera(target, NULL);` — Accept native camera format.
- `static void call_handle_audio_capture(CallEngine *e, int64_t now_ms) {` — Worker thread: audio, video, UDP receive, pings
- `int max_queued = needed * 4;` — Drain excess buildup so latency never creeps up.
- `decoded = opus_decode(e->opus_dec, NULL, 0, pcm, (int)CALL_AUDIO_FRAME_SAMPLES, 0);` — Opus native Packet Loss Concealment keeps speech intelligible.
- `static bool call_camera_is_approved(SDL_Camera *camera) {` — SDL 3.4 turned the permission result into an enum; 3.2 (Debian trixie) returns 1 for approved.
- `return;` — ~10 fps screen share.
- `e->last_direct_rx_ms = now_ms;` — Direct P2P packet authenticated! Keep using direct path (even if NAT remapped).
- `if (!e->relay_only && !e->using_relay && e->has_relay_addr && call_direct_is_silent(e, now)) {` — Fallback to hub UDP relay if direct P2P hole-punching hasn't answered.
- `static bool call_direct_is_silent(const CallEngine *e, int64_t now_ms) {` — Also true when a direct path stops mid-call. Both sides send a ping every second, so silence means the path is gone. If only one direction works, the side that hears nothing moves to the relay, and its peer follows once the direct packets stop.
- `static bool call_find_direct(const CallEngine *e, const CallActiveParams *params, PlatUdpAddr *out) {` — The route check avoids 1.5 s of silence when the peer is on an IP version this computer cannot reach. It runs on the unmapped address, because a new IPv6 socket may refuse mapped ones (Windows).
- `for (int ticks = 0; ticks < 3 && (now - e->last_audio_tick_ms) >= (int64_t)CALL_AUDIO_FRAME_MS;` — Catch up audio ticks in 20 ms steps (cap at 3 ticks to prevent burst spirals).
- `ErrCode call_engine_create(CallWakeFn wake_fn, void *wake_userdata, CallEngine **out_engine) {` — Public API (UI thread)
- `call_close_camera_locked(e);` — Strict hardware lifetime invariant: mic, speaker, camera ALWAYS closed on stop.
- `}` — Privacy mitigation: never advertise IP or port when relay_only is enabled.
- `(void)call_video_enc_create(CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H, &e->vid_enc);` — Video codecs are optional: voice calls still succeed even without VP8.
- `call_open_mic_locked(e);` — Open hardware strictly now that state == CALL_STATE_ACTIVE.
- `call_close_camera_locked(e);` — Immediately release camera hardware so the OS indicator light turns off.
- `static void call_add_device(CallDeviceInfo *list, uint32_t *count, uint32_t id, const char *n...` — Device enumeration & hot-plug
- `CallSnapshot call_engine_snapshot(const CallEngine *e) {` — Telemetry & video frame access

- `static void call_send_huddle(CallEngine *e, uint8_t flags, const uint8_t *plain, size_t len) {` — Huddle media always takes the relay.
- `HuddleMedia *huddle;` — Borrowed from the app and set only while a huddle runs. The owner must stop the engine before destroying it.
- `pthread_mutex_t recorder_lock;` — Separate from `lock`, so a slow disk write never blocks the UI. The engine owns the recorder once `call_engine_start_recording` takes it, and closes it on stop.
- `static void call_record_frame(CallEngine *e, const int16_t heard[CALL_AUDIO_FRAME_SAMPLES]) {` — Records what is heard plus our microphone; nothing of ours while muted.
- `#define CALL_HUDDLE_RX_BATCH       256u` — Up to 15 senders share one socket.

## `call_engine.h`
- `ErrCode call_engine_send_annotation(CallEngine *engine, const AnnotateStroke *stroke);` — Queues one stroke for the peer. `ERR_UNAVAILABLE` outside an active call, `ERR_QUEUE_FULL` when the call thread is behind.
- `uint32_t call_engine_take_annotations(CallEngine *engine, AnnotateStroke *out, uint32_t cap);` — Moves out the strokes received since the last call. `sender_id` is 0: the caller sets it.
- `#define CALL_MAX_DEVICES       16u` — Real-time voice & video call engine (Part 6).
- `#define CALL_MAX_DEVICES       16u` — Security & lifecycle guarantees: Hardware capture devices (microphone and webcam) are ONLY opened while in CALL_STATE_ACTIVE (and webcam only while cam_enabled is true). Ending a call or disabling the camera closes the OS hardware handle immediately. All audio, video, and ping/pong UDP datagrams are end-to-end encrypted with MediaCrypto (X25519 + AEAD XChaCha20-Poly1305 + replay window). When relay_only is enabled, no direct P2P datagrams are ever sent, preventing peer IP address disclosure. Hardware hot-plug events (unplugging mic, speaker, or webcam mid-call) close the dead device cleanly and fall back without crashing.
- `CALL_STATE_OUTGOING,` — Dialing peer; UDP socket open, mic/cam still closed.
- `CALL_STATE_INCOMING,` — Ringing; no media hardware open.
- `CALL_STATE_ACTIVE,` — Encrypted media streaming.
- `uint32_t id;` — SDL_AudioDeviceID or SDL_CameraID (0 = system default).
- `typedef struct {` — Read-only telemetry snapshot copied safely to the UI thread.
- `bool is_mic_hw_open;` — Direct truth of whether OS capture handles are currently open.
- `typedef struct {` — Parameters passed when transitioning to CALL_STATE_ACTIVE.
- `uint8_t peer_ip[PROTO_IP_BYTES];` — All zeros if relay_only.
- `uint16_t peer_udp_port;` — 0 if relay_only.
- `const char *hub_host;` — Hub hostname/IP for UDP relay.
- `ErrCode call_engine_prepare_outgoing(CallEngine *engine, bool relay_only,` — Step 1 for caller: binds local UDP socket, generates ephemeral X25519 keypair, enters CALL_STATE_OUTGOING, and returns the public key + local UDP port to send in PACKET_CALL_START. (If relay_only is true, out_udp_port is set to 0.)
- `ErrCode call_engine_prepare_answer(CallEngine *engine, bool relay_only,` — Step 1 for callee accepting an incoming call: binds UDP socket, generates ephemeral X25519 keypair, and returns the public key + UDP port for PACKET_CALL_ACCEPT.
- `ErrCode call_engine_start_active(CallEngine *engine, const CallActiveParams *params);` — Starts encrypted audio (+ optional video) streaming.
- `void call_engine_stop(CallEngine *engine);` — Ends any active or prepared call, immediately closing mic, speaker, camera, UDP socket, and wiping ephemeral call keys.
- `void call_engine_set_muted(CallEngine *engine, bool is_muted);` — Mid-call controls (UI thread).
- `void call_engine_list_devices(CallDeviceList *out_list);` — Device enumeration & selection (UI thread).
- `void call_engine_on_audio_device_removed(CallEngine *engine, uint32_t device_id);` — Hardware hot-plug notifications from SDL events (UI thread).
- `CallSnapshot call_engine_snapshot(const CallEngine *engine);` — Telemetry and notices (UI thread).
- `bool call_engine_copy_video_frame(CallEngine *engine, bool is_local, uint32_t last_gen,` — Copies the latest local or remote I420 video frame if generation != last_gen. Returns true when a newer frame was copied.

## `call_recorder.h`
- `typedef struct CallRecorder CallRecorder;` — Local call & huddle recorder (Part 19). Writes mixed 48 kHz mono PCM audio (and optional I420 video) to a local Matroska (.mkv) container via FFmpeg libavformat.
- `typedef struct CallRecorder CallRecorder;` — Security invariant: callers MUST broadcast PROTO_HUDDLE_RECORDING in PACKET_HUDDLE_STATE whenever a CallRecorder is open so all participants see an unmistakable recording indicator.
- `ErrCode call_recorder_open(const char *path, uint32_t sample_rate, uint32_t video_w,` — Opens a local .mkv recording at `path`. Set video_w = video_h = 0 for audio-only.

## `call_video.c`
- `void call_video_reasm_reset(CallVideoReasm *r) {` — Fragment reassembler
- `return false;` — Stale fragment from an older frame.
- `return false;` — Inconsistent fragment count.
- `return false;` — Duplicate fragment.

## `call_video.h`
- `#define CALL_VIDEO_ENC_W           640u` — Real-time VP8 video encoder, decoder, and UDP fragment reassembler for Part 6 video calls. SDL-free so it compiles into clack_media_codec and can be unit tested headlessly.
- `#define CALL_VIDEO_ENC_W           640u` — Security bounds: Maximum decoded resolution capped at CALL_VIDEO_MAX_W x CALL_VIDEO_MAX_H before allocating pixel buffers (prevents decompression bombs). Reassembled frame payload capped at CALL_VIDEO_MAX_FRAME_BYTES.
- `ErrCode call_video_enc_encode_i420(CallVideoEnc *enc, const uint8_t *y, const uint8_t *u,` — Encodes one I420 frame (y_plane: w*h, u_plane: (w/2)*(h/2), v_plane: same). Writes compressed VP8 bitstream into out_buf. Sets *out_len = 0 if encoder buffered the frame.
- `ErrCode call_video_dec_decode(CallVideoDec *dec, const uint8_t *data, size_t len,` — Decodes one VP8 packet into caller-owned I420 buffer `out_i420` (must be at least CALL_VIDEO_MAX_W * CALL_VIDEO_MAX_H * 3 / 2 bytes).
- `ErrCode call_video_scale_to_i420(int av_pix_fmt, const uint8_t *const src_planes[4],` — Converts any pixel buffer (ABGR8888 / RGBA / BGRA / NV12 / YUY2 / I420) into a scaled I420 frame via libswscale. `av_pix_fmt` is an FFmpeg AVPixelFormat cast to int to keep FFmpeg headers out of this header.
- `typedef struct {` — UDP video fragment reassembler (zero heap allocations).
- `uint64_t frag_mask;` — Supports up to 64 fragments.
- `bool call_video_reasm_push(CallVideoReasm *r, uint32_t frame_id, uint16_t frag_idx,` — Pushes one fragment. Returns true when a complete frame is assembled into `out_frame` (out_cap >= CALL_VIDEO_MAX_FRAME_BYTES). Sets *out_dropped_prev true if an incomplete older frame had to be abandoned (caller should request a keyframe).

## `caption_engine.c`
- **File overview:** Cuts each speaker's sound into clips and transcribes them on one thread, so a slow `whisper-cli` never delays the call. `lock` guards everything except `whisper_bin` and `model_path`, which never change.
- `#define CAPTION_VOICE_LEVEL       0.08f` — On silence whisper invents words such as "you", so only sound at the level the call bar counts as speaking starts a clip.
- `#define CAPTION_PADDED_FRAMES` — Whisper gives poor text or none for clips under a second. The clip buffer is zeroed, so padding is just a longer length.
- `static CaptionClip *caption_start_speaking(` — Memory is held only while someone speaks (192 KB each). The buffer moves to the queue with the clip, which frees the slot for anyone.
- `clip_free(&e->clips[0]);` — In `caption_queue_clip`: drops the oldest clip when whisper is too slow. A late caption is worth less than a current one.

## `caption_engine.h`
- `void caption_engine_push(CaptionEngine *engine, uint64_t speaker_id, const int16_t *frame);` — One 20 ms frame (`CALL_AUDIO_FRAME_SAMPLES`), or NULL for silence. Call it for every tick, silent ones too: silence is what ends a clip. Never blocks on whisper.
- `void caption_engine_end_speaker(CaptionEngine *engine, uint64_t speaker_id);` — For someone who left mid-sentence: no more silence will come to end their clip.
- `void caption_engine_destroy(CaptionEngine **engine);` — Kills a running `whisper-cli`, so it returns within a few tens of milliseconds.

## `captions.c`
- `while (w > 0 && !utf8_is_valid(dst, w)) {` — Ensure we didn't split a multibyte UTF-8 sequence on truncation.
- `static bool captions_path_is_safe(const char *path) {` — A path starting with `-` would be read as an option.
- `static bool captions_is_sound_note(StrSlice text) {` — Whisper describes sounds that are not speech: `[BLANK_AUDIO]`, `(music)`.
- `const char *argv[] = {transcriber->whisper_bin,` — No shell. `-f -` reads the WAV from stdin, so call audio never touches the disk. `-of captions` without an output format writes no file, but it is needed: in newer versions `-f -` alone implies `-of -`, which prints no text. `-l auto` is ignored by English-only models.

## `captions.h`
- `#define CAPTIONS_MAX_LINES      6u` — Opt-in on-device live captions buffer (Part 19). Off by default; audio never leaves the device. Stores a bounded rolling window of recent lines.
- `bool captions_prune(CaptionBuffer *buf, int64_t now_ms);` — True when a line expired, so the caller redraws.
- `#define CAPTIONS_MAX_PCM_SAMPLES (CAPTIONS_SAMPLE_RATE * 30u)` — At most 30 seconds per clip.

## `decode.c`
- `#define DECODE_MAX_PACKETS 600` — A video whose first picture is not decoded within this many packets is treated as broken (bounds the work a hostile file can cause).
- `ErrCode media_probe(ByteSlice data, MediaInfo *out_info) {` — Probe
- `static ErrCode decode_first_frame(AVFormatContext *fmt, AVCodecContext *ctx, int stream,` — Thumbnail
- `static ErrCode decode_first_frame(AVFormatContext *fmt, AVCodecContext *ctx, int stream,` — Pulls one decoded frame, feeding packets of `stream` as needed.
- `break;` — Decoder error, or flushed without a picture.
- `avcodec_send_packet(ctx, NULL);` — End of input: flush the decoder.
- `avcodec_send_packet(ctx, pkt);` — Bad packets are reported by receive.
- `size_t bytes = (size_t)w * (size_t)h * 4u;` — w, h <= MEDIA_MAX_THUMB_SIDE, so this cannot overflow.

## `decode.h`
- `typedef struct {` — Probing and thumbnail decoding of attachment bytes with FFmpeg (via the hardened source in ff_source.c). Every input is treated as hostile: a corrupted, truncated or malicious file yields an ErrCode, never a crash (see tests/unit/test_media_decode.c and tests/fuzz/).
- `typedef struct {` — CPU-heavy: call from worker threads only.
- `bool has_video;` — A real picture stream (not MP3 cover art).
- `uint32_t width;` — Of the video stream, when has_video.
- `uint32_t duration_ms;` — 0 when unknown.
- `typedef struct {` — RGBA8888 pixels, rows packed (pitch = width * 4). Owned (bigbuf): media_image_free.
- `#define MEDIA_MAX_THUMB_SIDE 2048u` — Largest thumbnail side we produce, whatever the caller asks for.
- `void media_init(void);` — Once at startup, before any other media function: keeps FFmpeg's own logging down to real errors (it would otherwise describe every file).
- `ErrCode media_decode_thumbnail(ByteSlice data, uint32_t max_side, MediaImage *out_image);` — First picture of an image or video, scaled down (never up) to fit within max_side x max_side, aspect ratio kept.
- `AttachKind media_classify(ByteSlice data, MediaInfo *out_info);` — The kind to present an attachment as: what the bytes look like (media_sniff), confirmed by a successful probe; ATTACH_KIND_FILE otherwise. Fills *out_info when not NULL.
- `#define MEDIA_EMOTE_MAX_FRAMES 64u` — --- Custom emotes (Part 4) ---------------------------------------------
- `#define MEDIA_EMOTE_MAX_FRAMES 64u` — Matches EMOTE_MAX_FRAMES.
- `typedef enum {` — All frames of an emote, each scaled into a frame_px square (centered, transparent margins), side by side in one RGBA strip: width = frame_px * frame_count, height = frame_px, packed rows. Which emote limit a file broke, so the person adding it can be told exactly what to fix (media_decode_emote fills it on failure).
- `EMOTE_REJECT_FILE_SIZE,` — Empty or over the byte limit (EMOTE_MAX_[SOURCE_]BYTES).
- `EMOTE_REJECT_DIMENSIONS,` — Over the side limit: width/height say how big.
- `EMOTE_REJECT_FRAMES,` — Over the frame limit.
- `EMOTE_REJECT_FORMAT,` — Not a decodable PNG, APNG, JPEG, GIF or WebP.
- `EMOTE_REJECT_TOO_COMPLEX,` — Still over EMOTE_MAX_BYTES after shrinking.
- `uint32_t width;` — EMOTE_REJECT_DIMENSIONS only.
- `uint8_t *pixels;` — Owned (bigbuf): media_emote_free.
- `EmoteReject reject;` — Why decoding failed; kind NONE on success.
- `ErrCode media_decode_emote(ByteSlice data, uint32_t frame_px, MediaEmote *out_emote);` — Decodes a still or animated emote (PNG, APNG, GIF, WebP). The bytes are hostile: they must be at most EMOTE_MAX_BYTES, at most EMOTE_MAX_SIDE pixels on each side (checked before the decoder opens) and have at most EMOTE_MAX_FRAMES frames, else ERR_TOO_LARGE. Frame delays under 20 ms are shown as 100 ms (what browsers do; stops "0 ms" busy animations). On failure out_emote->reject says which limit was broken.
- `ErrCode media_prepare_emote(ByteSlice source, uint8_t **out_bytes, size_t *out_len, EmoteReje...` — Turns an image the user picked (PNG, APNG, JPEG, GIF or WebP, at most EMOTE_MAX_SOURCE_BYTES, EMOTE_MAX_SOURCE_SIDE and EMOTE_MAX_SOURCE_FRAMES) into emote bytes every client accepts: fitted into EMOTE_MAX_SIDE (never upscaled), at most EMOTE_MAX_FRAMES frames evenly picked, re-encoded as PNG or APNG of at most EMOTE_MAX_BYTES, and verified with media_decode_emote. *out_bytes is owned by the caller (bigbuf_free). On failure out_reject says why. Slow (decode + encode): worker threads only.
- `void media_fit_size(uint32_t w, uint32_t h, uint32_t max_side, uint32_t *out_w, uint32_t *out...` — Fits (w, h) inside max_side x max_side without upscaling; never returns 0.

## `emote_decode.c`
- **File overview:** Custom emote decoding (Part 4): every frame of a small still or animated image, scaled into cells (one RGBA strip for display).
- **File overview:** Two sets of rules share one decoder: Emotes from the hub are hostile like any attachment. On top of the ff_source hardening (memory-only input, demuxer/decoder whitelists, pixel caps) they get much tighter limits, checked before any pixel buffer is allocated: EMOTE_MAX_BYTES of input, EMOTE_MAX_SIDE pixels per side (stream header AND every decoded frame) and EMOTE_MAX_FRAMES frames. A GIF with thousands of frames is refused, not truncated, so every client shows the same thing. An image the user picks to *add* an emote may be bigger (up to EMOTE_MAX_SOURCE_* limits): it is scaled down and, past the frame cap, thinned out, then re-encoded by emote_encode.c to fit the rules above.
- `uint32_t max_side;` — Stream header and every frame, in pixels.
- `uint32_t max_frames;` — Source frames read before refusing.
- `bool should_thin;` — Over MEDIA_EMOTE_MAX_FRAMES: thin out instead of refusing.
- `uint32_t stride;` — One source frame in `stride` is kept (1 until thinning).
- `uint32_t source_index;` — Source frames seen so far.
- `return (size_t)cells->cell_w * cells->cell_h * 4u;` — <= 128 * 128 * 4.
- `static uint16_t emote_merge_delay(uint16_t a, uint16_t b) {` — A frame that was dropped still takes its time: its delay goes to the frame shown before it.
- `static ErrCode emote_scale_into(EmoteCells *cells, uint32_t index, const AVFrame *frame) {` — Scales one frame into cell `index` (up or down, aspect kept), centered on a transparent background.
- `int flags = ((uint64_t)w < fw) ? SWS_AREA : SWS_BILINEAR;` — Area averaging when shrinking a big picture: bilinear would alias.
- `memset(cell, 0, emote_cell_bytes(cells));` — Margins stay transparent.
- `static ErrCode emote_store_frame(EmoteDecoder *dec, const AVFrame *frame) {` — Keeps one source frame in `stride`. When the cells are full, either refuses (hostile rules) or halves them and doubles the stride, so the kept frames stay evenly spread over the whole animation.
- `cells->delays_ms[cells->count - 1u] = emote_merge_delay(cells->delays_ms[cells->count - 1u],...` — Frame 0 is always kept, so there is a previous cell.
- `static ErrCode emote_decode_all(AVFormatContext *fmt, AVCodecContext *ctx, int stream, EmoteD...` — Feeds packets and collects frames until the input ends.
- `uint32_t max_packets = dec->rules->max_frames * 4u + 16u;` — Frames plus a margin for headers and side data.
- `break;` — End of stream (or a decoder error after some frames).
- `return ERR_TOO_LARGE;` — Before the decoder allocates anything.
- `static void emote_pick_cell_size(EmoteDecoder *dec, const AVCodecParameters *par, uint32_t si...` — Cell size: a square of `side` (display: every emote the same box), or the picture fitted inside it without upscaling (source: no wasted margins).
- `dec.cells.cells = bigbuf_alloc(emote_cell_bytes(&dec.cells) * MEDIA_EMOTE_MAX_FRAMES);` — Cells are at most 128 x 128 and 64 of them: 4 MiB, no overflow.
- `static ErrCode emote_build_strip(const EmoteCells *cells, MediaEmote *out) {` — Copies the (square) cells side by side into the display strip.

## `emote_encode.c`
- **File overview:** Turning an image the user picked into an emote every client accepts (Part 4). Runs on a media worker thread.
- **File overview:** The picked file is decoded under the source rules (emote_decode.c), fitted into 128 x 128 (never upscaled) and re-encoded as PNG, or APNG when animated, entirely in memory. If the result is over EMOTE_MAX_BYTES it is redone smaller (96, then 64 pixels), then with fewer frames. The final bytes go through media_decode_emote, the exact check every receiving client applies, so an upload is never accepted here and refused there.
- `#define EMOTE_ENCODE_MAX_BYTES (4u * 1024u * 1024u)` — An encode growing past this could never be uploaded: stop it early.
- `#define EMOTE_MIN_FRAMES_TRIED 8u` — Animations are thinned down to this many frames at most before giving up.
- `typedef struct {` — A growable in-memory file. It must be seekable: the APNG muxer writes a placeholder frame count in its header and seeks back to fix it at the end.
- `uint8_t *data;` — malloc'd.
- `size_t len;` — Bytes written (the file size).
- `size_t pos;` — Write position, <= len.
- `bool is_full;` — Passed EMOTE_ENCODE_MAX_BYTES: the encode was abandoned.
- `size_t cap = (buf->cap > 0) ? buf->cap : 64u * 1024u;` — Bounded by EMOTE_ENCODE_MAX_BYTES * 2: no overflow.
- `static int64_t encode_seek(void *opaque, int64_t offset, int whence) {` — Seeks within what was written (never past the end: no holes).
- `ctx->compression_level = 9;` — Smallest output: these are tiny pictures.
- `static AVFrame *encode_make_frame(const EmoteCells *cells, uint32_t index, int64_t pts_ms) {` — Cell `index` as an RGBA frame shown at `pts_ms` for its delay.
- `static ErrCode encode_still(const EmoteCells *cells, EncodeBuf *out) {` — A PNG encoder packet is a complete PNG file.
- `static ErrCode apng_drain(ApngWriter *w) {` — Moves every packet the encoder has ready into the muxer.
- `if (av_interleaved_write_frame(w->oc, w->pkt) < 0) {` — Takes the packet.
- `av_free(io_buf);` — Not owned by an AVIO context yet.
- `return ERR_OUT_OF_MEMORY;` — apng_close frees the AVIO buffer.
- `w->oc->pb = w->io;` — Memory only: FFmpeg never opens a file here.
- `av_opt_set_int(w->oc->priv_data, "plays", 0, 0);` — Loop forever, and keep the last frame's own delay.
- `avformat_free_context(w->oc);` — Custom pb: not closed by FFmpeg.
- `static ErrCode encode_cells(const EmoteCells *cells, EncodeBuf *out, bool *out_fits) {` — Encodes the cells; *out_fits says whether the result can be uploaded.
- `err = ERR_OK;` — Just too big; a smaller try may fit.
- `static ErrCode prepare_at_side(ByteSlice source, uint32_t side, bool may_thin, EncodeBuf *out,` — One size: encode, thinning the animation if allowed, until it fits.
- `static ErrCode prepare_finish(const EncodeBuf *buf, uint8_t **out_bytes, size_t *out_len) {` — The same check every receiving client makes, then a bigbuf copy.
- `return ERR_INTEGRITY;` — Our own output refused: a bug, never uploaded.
- `ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len) {` — Any RGBA picture as a PNG (avatars, Part 5): the still encoder above, on a one-cell view of the image.
- `bool is_last_side = i + 1u == EMOTE_TRY_SIDE_COUNT;` — Fewer frames only as a last resort.

## `emote_internal.h`
- **File overview:** Internal to media/: shared by emote_decode.c (decoding) and emote_encode.c (turning a picked image into an uploadable emote).
- `typedef struct {` — Decoded frames, each scaled into a cell_w x cell_h RGBA cell (aspect kept, centered, transparent margins), cells packed one after another.
- `uint8_t *cells;` — Owned (bigbuf): MEDIA_EMOTE_MAX_FRAMES cells, zeroed.
- `ErrCode emote_decode_source(ByteSlice data, uint32_t max_side, EmoteCells *out_cells, EmoteRe...` — Decodes an image the user picked (still or animated, any size up to EMOTE_MAX_SOURCE_SIDE and FfSource's pixel cap) into cells that fit within max_side x max_side, never upscaled. More than MEDIA_EMOTE_MAX_FRAMES frames are evenly thinned out, their delays merged, so the animation keeps its length. On failure `out_reject` says why.
- `void emote_cells_halve(EmoteCells *cells);` — Halves the frame count (keeps every other frame, merging delays).

## `ff_compat.h`
- **File overview:** Types for the few FFmpeg prototypes that changed between FFmpeg 6 and 7, so the same code builds against both. Linux distributions still ship 6.x (Alpine 3.21, used by deploy/Dockerfile, has 6.1), while Homebrew and the bundled Windows libraries are 7.x.
- `#if LIBSWRESAMPLE_VERSION_MAJOR >= 5` — FFmpeg 7 (swresample 5) made `swr_convert`'s plane arrays `uint8_t *const *` / `const uint8_t *const *`.
- `#if LIBAVFORMAT_VERSION_MAJOR >= 61` — FFmpeg 7 (avformat 61) made the `avio_alloc_context` write callback take `const uint8_t *`. ff_lazy.c redefines both functions, so its wrappers must match whichever headers are installed exactly, or the build fails with conflicting types.

## `ff_lazy.c`
- **File overview:** Part 22: FFmpeg on demand (see ff_lazy.h). Linked into the desktop client in place of the FFmpeg libraries (CMake property CLACK_FFMPEG_LAZY).
- **File overview:** Each wrapper below has exactly FFmpeg's prototype: this file includes the FFmpeg headers, so the compiler rejects any wrapper whose signature drifts from the installed FFmpeg. The pointer each wrapper calls is declared with __typeof__ of the real function for the same reason.
- `#include "media/ff_lazy.h"` — To call a new FFmpeg function from media code: add its pointer, its row in FF_SYMBOLS and a wrapper here; the client's link fails until you do.
- `typedef struct {` — Base names and the ABI major version this build was compiled against: a library with another major has another ABI, so it is never loaded.
- `void *slot;` — Address of the s_* pointer to fill.
- `static atomic_int g_ff_log_level = AV_LOG_QUIET;` — av_log_set_level before the load is remembered, not a reason to load.
- `static bool ff_lib_file_name(FfLib lib, char *out, size_t out_size) {` — The file name of one library on this OS, e.g. libavcodec.62.dylib, libavcodec.so.62 or avcodec-62.dll.
- `static bool ff_open_lib(FfLib lib, const char *exe_dir) {` — Search order: libraries shipped with the app first (Clack.app's Contents/libs, an AppImage's usr/lib, the Windows install folder), then the OS search path, then the directory FFmpeg was found in at build time (Homebrew's prefix, which dlopen does not search by itself).
- `memcpy(sym->slot, &fn, sizeof(fn));` — Every s_* pointer is a function pointer like PlatDlFn: copy the representation (a cast between function pointer types would also do, but cannot be written once for the whole table).
- `s_av_log_set_level(atomic_load(&g_ff_log_level));` — Hostile files make FFmpeg log; keep it as quiet as media_init asked.
- `static bool ff_lazy_ensure(void) {` — Called by every wrapper, possibly from several worker threads at once: pthread_once runs the load exactly once and makes the others wait for it.
- `void av_log_set_level(int level) {` — Wrappers (FFmpeg's own prototypes)

## `ff_lazy.h`
- **File overview:** Part 22: FFmpeg loaded on first use (desktop client only).
- `#include <stdbool.h>` — The client does not link libavcodec & co. at build time. ff_lazy.c defines every FFmpeg function Clack calls; the first call loads the libraries with plat_dl_open (from the app bundle, the folder next to the executable, the OS search path, then the build-time FFmpeg directory) and resolves all symbols at once. Before that nothing of FFmpeg is mapped, so a cold start that shows no media never pays for it.
- `#include <stdbool.h>` — When the libraries cannot be loaded every wrapper fails the way FFmpeg itself reports failure (NULL or AVERROR(ENOSYS)), and the media code already turns those into ErrCodes: attachments then show as plain files.
- `bool ff_lazy_is_loaded(void);` — True once FFmpeg is loaded (false before the first media call or when loading failed). For tests and the --bench-startup report.
- `bool ff_lazy_load(void);` — Loads FFmpeg now if it is not loaded yet. True when it is available.

## `ff_source.c`
- `#define FF_MAX_STREAMS     8` — Real attachments have one or two streams. A file declaring dozens is refused before FFmpeg opens a decoder for each of them.
- `static const char FF_FORMAT_WHITELIST[] =` — Demuxers we let FFmpeg pick when it probes the bytes (names as in `ffmpeg -demuxers`; "mov" covers mp4/m4a, "matroska" covers webm). Notably absent: hls, concat, image2 with patterns, and anything that can reference other files or URLs.
- `static const char FF_CODEC_WHITELIST[] =` — Decoders (codec->name) we let FFmpeg run.
- `av_log_set_level(AV_LOG_QUIET);` — FFmpeg describes every malformed file it meets, including hostile ones; our ErrCodes already report failures, so its log stays silent.
- `if ((offset > 0 && offset > size - base) || (offset < 0 && -offset > base)) {` — Overflow-safe bounds check (offset is attacker-influenced via the file).
- `static int ff_io_open_denied(struct AVFormatContext *s, AVIOContext **pb, const char *url, in...` — Refuses every attempt by a demuxer to open another file or URL.
- `static ErrCode ff_find_stream_info(AVFormatContext *fmt) {` — avformat_find_stream_info may decode a few frames, so every stream's decoder gets the same whitelist and pixel cap as ours.
- `return (rc < 0 || fmt->nb_streams > FF_MAX_STREAMS) ? ERR_UNSUPPORTED_FORMAT : ERR_OK;` — Streams discovered while probing count too.
- `err = ERR_UNSUPPORTED_FORMAT;` — avformat_open_input freed fmt on failure.
- `avformat_close_input(&src->fmt);` — Does not free a custom pb.
- `return ERR_TOO_LARGE;` — Checked before the decoder allocates anything.

## `ff_source.h`
- **File overview:** Internal to media/: the one place FFmpeg is pointed at untrusted bytes. Shared by decode.c (thumbnails, probing) and player.c (playback).
- `#include <libavcodec/avcodec.h>` — Hardening (media parsers are a classic attack surface): Input comes from memory through a custom reader: FFmpeg never opens a path or URL, and every nested open (HLS segments, concat lists, MOV external references...) is refused by a deny-all io_open callback. Only whitelisted demuxers and decoders may run. Dimensions are checked before any decoder opens, and FFmpeg's own max_pixels guard is set as a second line of defence.
- `#define FF_MAX_SOURCE_PIXELS (40u * 1000u * 1000u)` — Largest picture we agree to decode (about a 40-megapixel photo) and the longest side. A decompression bomb is refused before allocation.
- `ErrCode ff_source_open(ByteSlice data, FfSource **out_source);` — `data` must stay valid (and unchanged) until ff_source_close.
- `int ff_find_video_stream(AVFormatContext *fmt);` — Best non-cover-art video stream, or -1.
- `ErrCode ff_open_decoder(const AVStream *stream, int threads, AVCodecContext **out_ctx);` — Opens a whitelisted decoder for one stream. threads: 1 for thumbnails.
- `uint32_t ff_duration_ms(const AVFormatContext *fmt);` — Container duration in ms (0 when unknown), clamped to a sane range.

## `huddle_media.c`
- **File overview:** Keys, decoders, sound mixing and last pictures of everyone else in a huddle. No sockets or devices: `CallEngine` feeds it.
- `struct HuddleMedia {` — `lock` guards the crypto, the published frames and the peer slots. Decoders, reassembly, jitter buffers and scratch buffers belong to the call thread alone.
- `bool is_leaving;` — The UI thread wipes the key at once but cannot free a decoder that the call thread may be using, so the call thread frees it on its next pass.
- `if (needs_keyframe && now_ms - m->keyframe_asked_ms >= HUDDLE_KEYFRAME_GAP_MS) {` — Broken frames from one participant must not flood the others with requests.
- `out->is_keyframe_wanted = true;` — Rate limited too: keyframes are large and anyone in the huddle can ask.
- `void huddle_media_set_captions(HuddleMedia *m, CaptionEngine *captions) {` — Borrowed. Frames are pushed under `lock`, so once this returns the call thread no longer uses the previous engine and it can be destroyed.
- `#define HUDDLE_LEVEL_TO_RMS     0.2f` — `call_dsp_frame_level` returns RMS × 5; the active-speaker threshold is in RMS.

## `player.c`
- `#define PLAYER_BYTES_PER_SAMPLE 4` — S16 stereo.
- `#define PLAYER_AUDIO_LOW_MS   100u` — Below this much queued audio, video that blocks the demuxer is decoded and thrown away (frame drop) so the sound keeps going.
- `#define PLAYER_MAX_PACKETS    4096` — Compressed packets read ahead per stream. Containers interleave audio and video in chunks (a second or more apart is common), so reaching the next audio packet can mean reading many video packets first. Packets are small and the whole file is at most 25 MB, so this costs little memory.
- `#define PLAYER_MAX_OUT_SAMPLES (PLAYER_RATE * 2)` — One decoded audio frame never legitimately converts to more than this.
- `SLOT_FILLING,` — Decoder thread is writing it (outside the lock).
- `SLOT_READY,` — Decoded, waiting for its time.
- `SLOT_SHOWN,` — Handed to the UI: never written until replaced.
- `uint8_t *pixels;` — I420, PlayerShared.width x height.
- `typedef struct {` — FIFO of compressed packets for one stream (decoder thread only).
- `uint8_t *bytes;` — The file (owned); FFmpeg reads it in place.
- `uint32_t max_side;` — Output picture bound, <= MEDIA_PLAYER_MAX_SIDE.
- `SDL_AudioStream *audio;` — SDL streams are thread-safe; NULL = silent.
- `bool should_stop;` — --- Guarded by lock ---
- `bool needs_first_frame;` — Show a picture even before its time (open, seek).
- `uint32_t audio_base_ms;` — Position of the first sample written since the last reset.
- `uint64_t audio_written;` — Samples (per channel) written since then.
- `FfSource *src;` — --- Decoder thread only ---
- `bool is_audio_flushed;` — End of input sent to the audio decoder.
- `static uint64_t player_queued_samples(const MediaPlayer *p) {` — Clock (lock held)
- `return p->seek_target_ms;` — Scrubbing feels immediate.
- `static void player_maybe_leave_audio_clock(MediaPlayer *p) {` — Audio shorter than the video: keep time with the wall clock afterwards.
- `static ErrCode player_open_audio(MediaPlayer *p) {` — Opening (decoder thread)
- `return ERR_OK;` — The device starts paused; see player_publish_ready.
- `ErrCode err = ff_open_decoder(ff_source_format(p->src)->streams[p->vstream], 1, &p->vctx);` — One thread: frame threading keeps a set of reference pictures per thread, and pictures are small enough here for one core to keep up.
- `w = (w < 2u) ? 2u : (w & ~1u);` — I420 needs even sides.
- `size_t bytes = (size_t)w * h + 2u * ((size_t)(w / 2u) * (h / 2u));` — w, h <= 1280.
- `p->vstream = -1;` — Still worth playing the sound.
- `static uint32_t player_frame_ms(const AVFrame *frame, AVRational time_base) {` — Decoding (decoder thread)
- `return;` — Before the seek target.
- `static bool packet_queue_push(PacketQueue *q, AVPacket *pkt) {` — Packet queues
- `static AVPacket *packet_queue_pop(PacketQueue *q) {` — Caller frees the packet (av_packet_free).
- `static bool player_has_free_slot(MediaPlayer *p) {` — Decoding
- `static void player_push_video(MediaPlayer *p, const AVFrame *frame) {` — Writes one picture into a free slot. Only called when a slot is free: a picture that is decoded is never thrown away to make room.
- `static bool player_feed_audio(MediaPlayer *p) {` — Decodes one queued audio packet (or flushes at the end) while less than PLAYER_AUDIO_AHEAD_MS is waiting in the device queue.
- `return false;` — Waiting for the demuxer.
- `avcodec_send_packet(p->actx, pkt);` — NULL = end of input. Bad packets are skipped.
- `static bool player_feed_video(MediaPlayer *p) {` — Fills free picture slots, feeding the decoder queued packets as it asks.
- `player_mark_eof(p, false);` — AVERROR_EOF after the flush, or a dead decoder.
- `return did_work;` — Waiting for the demuxer.
- `static void player_drop_video_packet(MediaPlayer *p) {` — The video queue is full but audio is about to run dry: decode the oldest video packet and drop its pictures, so the demuxer can reach more audio.
- `static bool player_demux(MediaPlayer *p) {` — Reads one packet into its stream's queue when a decoder is waiting for one.
- `return false;` — Let playback catch up first.
- `p->demux_eof = true;` — End of file, or a broken file: play what we have.
- `av_packet_unref(p->pkt);` — No-op after a successful push (the ref moved).
- `pthread_mutex_lock(&p->lock);` — Buffers are full (or the file is done): sleep until the UI frees a picture slot, a seek or stop arrives, or audio drains.
- `ErrCode media_player_open(uint8_t **bytes, size_t len, uint32_t max_side, bool start_paused,` — Public API (UI thread)
- `p->bytes = NULL;` — Still the caller's.
- `SDL_DestroyAudioStream(p->audio);` — NULL-safe; also closes the device.
- `static bool player_pick_frame_locked(MediaPlayer *p, uint32_t clock_ms) {` — Shows the latest picture that is due, freeing the ones it supersedes.
- `pthread_cond_signal(&p->cond);` — Slots were freed.

## `player.h`
- `typedef struct MediaPlayer MediaPlayer;` — Streaming playback of one audio or video attachment.
- `typedef struct MediaPlayer MediaPlayer;` — A decoder thread demuxes and decodes the (in-memory, untrusted) file with the hardened FFmpeg source, pushes PCM into an SDL3 audio stream and fills a small pool of YUV420P picture slots. The UI thread calls media_player_update once per frame: it picks the picture due at the current playback time and hands it over for a streaming YUV texture.
- `typedef struct MediaPlayer MediaPlayer;` — Clock: audio is the master (samples actually consumed by the device); without audio, or once the audio has run out, a wall clock takes over. Backpressure: the demuxer reads compressed packets into one queue per stream (containers interleave audio and video in chunks, often a second apart). Audio is decoded while less than ~0.5 s is queued for the device; video only while a picture slot is free, so a decoded picture is never discarded to make room. If the video queue fills up while audio is about to starve, video packets are decoded and dropped so sound keeps going.
- `typedef struct MediaPlayer MediaPlayer;` — Requires SDL_INIT_AUDIO for sound (without a device it plays silently).
- `MEDIA_PLAYER_LOADING,` — Decoder thread is opening the file.
- `MEDIA_PLAYER_PLAYING,` — Ready (also while paused).
- `typedef struct {` — One decoded picture, YUV420P (I420). Valid until the next media_player_update or media_player_close.
- `ErrCode error;` — When FAILED.
- `uint32_t width;` — Output picture size, when has_video.
- `uint32_t duration_ms;` — 0 when unknown.
- `bool has_new_frame;` — `frame` changed since the previous update.
- `#define MEDIA_PLAYER_MAX_SIDE 1280u` — Largest output picture side (larger videos are scaled down).
- `ErrCode media_player_open(uint8_t **bytes, size_t len, uint32_t max_side, bool start_paused,` — Takes ownership of *bytes (len bytes, from bigbuf_alloc) and sets it to NULL on success. Pictures are scaled to fit max_side (pass the on-screen size: decoding bigger only costs memory); 0 or anything above MEDIA_PLAYER_MAX_SIDE means MEDIA_PLAYER_MAX_SIDE. Playback starts immediately unless start_paused.
- `void media_player_toggle_pause(MediaPlayer *player);` — Restarts from the beginning when the player has ended.
- `MediaPlayerStatus media_player_update(MediaPlayer *player);` — UI thread, once per frame.

## `screen_annotate.c`
- `uint32_t slot = ANNOTATE_MAX_STROKES;` — Replace existing stroke with same (sender_id, stroke_id) if present, otherwise reuse a free slot or evict the oldest stroke.
- `int64_t fade_start = (ANNOTATE_FADE_MS * 3) / 5;` — Full opacity for the first 60%, linear fade over the last 40%.
- `if (dx * dx + dy * dy < 160000) {` — ~0.6% movement threshold to avoid point flooding. 64-bit: a jump across the whole screen squares to more than `INT32_MAX`.

## `screen_annotate.h`
- `#define ANNOTATE_MAX_POINTS    32u` — Live screen-share drawing & annotation overlay (Part 19).
- `#define ANNOTATE_MAX_POINTS    32u` — Coordinates are normalized to [0..65535] across the shared screen viewport so annotations align identically across HiDPI and resized viewer windows. Strokes travel inside the 1:1 call's end-to-end encrypted MediaCrypto datagrams (CALL_MEDIA_ANNOTATE) and fade out automatically after ANNOTATE_FADE_MS.
- `#define ANNOTATE_WIRE_HDR_BYTES 11u` — kind(1)+stroke_id(4)+color(4)+width(1)+count(1)
- `ANNOTATE_FREEHAND = 1,` — Polyline of 2..ANNOTATE_MAX_POINTS vertices.
- `ANNOTATE_ARROW    = 2,` — Directed arrow from points[0] to points[1].
- `ANNOTATE_CLEAR    = 3,` — Clears all active strokes from sender_id (0 points).
- `uint16_t x;` — Normalized 0..65535 (0 = left, 65535 = right).
- `uint16_t y;` — Normalized 0..65535 (0 = top, 65535 = bottom).
- `uint32_t color_rgba;` — 0xRRGGBBAA
- `uint8_t width_px;` — 1..ANNOTATE_MAX_WIDTH_PX
- `uint8_t point_count;` — 0..ANNOTATE_MAX_POINTS
- `ErrCode annotate_canvas_apply(AnnotateCanvas *canvas, const AnnotateStroke *stroke, int64_t n...` — Adds or updates a stroke on the canvas. ANNOTATE_CLEAR removes all strokes belonging to stroke->sender_id.
- `uint32_t annotate_canvas_prune(AnnotateCanvas *canvas, int64_t now_ms);` — Removes strokes older than ANNOTATE_FADE_MS. Returns count of remaining strokes.
- `float annotate_stroke_alpha(const AnnotateStroke *stroke, int64_t now_ms);` — Returns opacity in [0.0f..1.0f] for rendering a fading stroke.
- `ErrCode annotate_encode(const AnnotateStroke *stroke, uint8_t *out, size_t out_cap, size_t *o...` — Validates and serializes one stroke into wire bytes (<= ANNOTATE_WIRE_MAX_BYTES).
- `ErrCode annotate_decode(ByteSlice wire, uint64_t sender_id, int64_t now_ms, AnnotateStroke *o...` — Decodes and strictly validates one wire stroke; assigns sender_id and created_ms.
- `typedef struct {` — Part 20: interactive mouse-drag drawing helpers for annotating directly on a decoded remote screen-share texture. Maps pixel coordinates within a viewport rect into normalized [0..65535] coordinates.

## `screen_capture.h`
- `#define SCREEN_MAX_SOURCES      16u` — Native screen & window capture abstraction (Part 19). Backends: macOS : CoreGraphics / ScreenCaptureKit (screen_capture_macos.m) Linux : PipeWire / XDG Desktop Portal (screen_capture_linux.c) Windows : DXGI Desktop Duplication / GDI (screen_capture_win32.c)
- `#define SCREEN_MAX_SOURCES      16u` — Security: never captures silently — callers must check permission and display an unmistakable screen-sharing indicator whenever an instance is open.
- `bool screen_capture_has_permission(void);` — Returns true if the OS currently grants screen recording permission.
- `bool screen_capture_request_permission(void);` — Triggers the OS screen recording permission prompt if not yet granted. Returns true if permission is immediately granted, false if user approval/restart is needed.
- `ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,` — Enumerates shareable displays and top-level windows.
- `ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w,` — Opens a capture handle scaled to target_w x target_h (even dimensions, <= CALL_VIDEO_MAX_W/H).
- `ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap,` — Captures one frame into the caller's I420 buffer. `ERR_BUSY`: no picture yet, for example while the system dialog is open. `ERR_PEER_CLOSED`: the share is over (refused, stopped by the system or the source closed); close the handle. Any other error: no picture this time.

## `screen_capture_linux.c`
- **File overview:** Linux screen capture: one thread per share, which runs the portal dialog (`screen_portal.c`) and then keeps the PipeWire stream (`screen_stream.c`) until the share ends. Built as "not available" without GIO or PipeWire headers.
- `static ErrCode capture_run(ScreenCapture *cap) {` — The dialog can stay open for minutes, so nothing here may run on the main or the call thread.
- `static void capture_on_stream_ended(void *userdata) {` — Runs on PipeWire's thread with its loop locked: it only wakes the capture thread, which does the closing.
- `capture_publish_stream(cap, NULL);` — Under the lock, before closing: `screen_capture_grab_i420` may be using the stream.
- `static uint32_t capture_source_types(uint64_t source_id, bool is_window) {` — Id 0 means the user chooses in the system dialog, so screens and windows are both offered.
- `void screen_capture_close(ScreenCapture **cap) {` — Cancels a dialog that is still open. The join is short: every wait in the thread is cancellable.

## `screen_portal.c`
- **File overview:** The `org.freedesktop.portal.ScreenCast` conversation over D-Bus. Everything but `create`, `wake` and `cancel` runs on the capture thread, with its own `GMainContext`.
- `static ErrCode portal_request(ScreenPortal *portal, const char *method, const char *token, GVariant *params,` — A portal method returns at once and answers later with a `Response` signal. The signal's path is computed from our bus name and token, and subscribed before the call, so a fast answer is not missed.
- `err = (answer.code == 1u) ? ERR_FORBIDDEN : ERR_UNAVAILABLE;` — 1: the user closed the dialog. 2: anything else.
- `uint32_t types = source_types & portal_read_uint(portal, "AvailableSourceTypes");` — Asking for a type the desktop does not offer makes `SelectSources` fail.
- `g_dbus_connection_set_exit_on_close(portal->bus, FALSE);` — GIO ends the process by default when the session bus goes away.
- `(void)g_dbus_connection_flush_sync(portal->bus, NULL, NULL);` — Ours can be the last reference to the bus connection; dropping it would lose the `Close` message.
- `void screen_portal_cancel(ScreenPortal *portal) {` — The wakeup is remembered, so a cancel just before `g_main_context_iteration` blocks is not lost.

## `screen_stream.c`
- **File overview:** Reads the shared source from PipeWire. libpipewire is loaded with `plat_dl_open` on the first share, so Clack starts on systems without it; only its headers are needed to build.
- `static PlatLib *s_pw_lib;` — Never closed: PipeWire keeps process-wide state, and SDL may use the same library for cameras.
- `struct pw_buffer *latest;` — The newest frame, held until the next grab or the next frame. Screens can send 60 frames a second and only 10 are used, so scaling waits until a frame is wanted.
- `static bool stream_has_pixels(const struct pw_buffer *buffer) {` — Compositors send empty or "corrupted" buffers when only the pointer moved; the last picture stays.
- `SPA_PARAM_BUFFERS_dataType,` — Shared memory only. The formats are offered without a DRM modifier, so compositors do not send DMA-BUF.
- `static ScreenRect stream_crop(const struct spa_buffer *buffer, uint32_t width, uint32_t height) {` — GNOME shares a window as a screen-sized buffer with the window in the crop region.
- `PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_DONT_RECONNECT;` — Security: together with `node.dont-fallback`, a source that disappears ends the share. Otherwise the session manager could connect the stream to the default video source, which can be the camera.
- `s_pw.thread_loop_stop(s->loop);` — Must run without the loop lock; after it no callback runs, so the rest needs no locking.

## `screen_frame.h`
- **File overview:** Checks and scales one captured RGB frame. Pure function of its input, unit tested on every OS.
- `ErrCode screen_frame_check(const ScreenFrame *frame);` — Security: the last row may end without padding, but every pixel must be inside `pixels`. The crop must be inside the frame.
- `ScreenRect screen_frame_fit(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h);` — Largest centered rectangle with the source's shape. Even sizes for I420.

## `screen_frame.c`
- `crop.h--;` — libswscale's SIMD readers can read a few pixels past a row whose width is not a multiple of 16. PipeWire buffers can end exactly at a page end, so the last row is left out and such a read stays inside the buffer.
- `case SCREEN_PIXEL_BGRX:` — Alpha is ignored: BGRA and RGBA frames are read as BGRX and RGBX.

## `screen_capture_macos.m`
- `#import <ApplicationServices/ApplicationServices.h>` — macOS screen & window capture backend (Part 19: ScreenCaptureKit). Uses CGPreflightScreenCaptureAccess / CGRequestScreenCaptureAccess for OS permission consent and ScreenCaptureKit (SCScreenshotManager) to capture display or window frames on macOS 14–27 without deprecated CGDisplayCreateImage.

## `screen_capture_win32.c`
- **File overview:** Windows screen capture backend (Part 19: DXGI Desktop Duplication / GDI).
- `bi.biHeight = -(LONG)cap->src_h;` — Top-down BGRA.

## `sniff.c`
- `sniff_has(h, 0, "\xFF\xD8\xFF", 3) ||` — JPEG
- `static bool sniff_is_mpeg_audio_sync(ByteSlice h) {` — MPEG audio frame sync (MP3, and AAC in ADTS framing): 11 set bits, and a layer field that is not the reserved value 00.
- `bool is_adts = (h.ptr[1] & 0xF6u) == 0xF0u;` — AAC: layer bits 00, MPEG-4/2.
- `bool has_layer = (h.ptr[1] & 0x06u) != 0x00u;` — MP1/2/3.
- `static AttachKind sniff_iso_bmff(ByteSlice h) {` — ISO base media ("ftyp" box): audio-only brands are audio, the rest video.
- `if (sniff_is_image(head)) {` — Images first: a JPEG starts with 0xFF 0xD8, which must not be taken for an MPEG audio sync word.
- `if (sniff_has(head, 0, "\x1A\x45\xDF\xA3", 4)) {` — Matroska / WebM

## `sniff.h`
- `#define MEDIA_SNIFF_BYTES 16u` — Decides how an attachment is presented from its first bytes ("magic numbers"), never from the file name or from what the sender claims. Pure function, unit tested.
- `#define MEDIA_SNIFF_BYTES 16u` — Only formats the decoders are allowed to open (see media/decode.c) are recognised; everything else is ATTACH_KIND_FILE and is never decoded.
- `#define MEDIA_SNIFF_BYTES 16u` — Bytes worth passing in (more are ignored).

## `video_blur.c`
- `for (uint32_t y = 0; y < h; y++) {` — Horizontal pass: src -> tmp
- `for (uint32_t x = 0; x < w; x++) {` — Vertical pass: tmp -> dst
- `static uint32_t portrait_mask_weight(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {` — Soft portrait foreground mask in [0..256]: 256 = sharp foreground (center/lower torso ellipse), 0 = fully blurred background.
- `return 256u;` — Inside core portrait region: sharp.
- `return 0u;` — Background: full blur.

## `video_blur.h`
- `#define VIDEO_BLUR_DEFAULT_RADIUS 6u` — Lightweight CPU background blur filter for outgoing I420 camera frames (Part 19). Uses a fast separable box blur blended with a soft portrait foreground mask so the caller remains sharp in the center while the background is smoothly blurred. Zero per-frame heap allocation: caller supplies a scratch buffer of size >= w * h.

## `worker.c`
- `#define WORKER_WAIT_MS         100u` — Lets threads notice should_stop while idle or blocked on a full result queue.
- `MediaCache *cache;` — Borrowed; outlives the worker.
- `static ErrCode worker_prepare_bytes(MediaWorker *w, const MediaJob *job, uint8_t *bytes, size...` — Jobs (run on worker threads). `worker_prepare_upload` and `worker_prepare_memory` copy `job->channel_id` and `job->stage_token` into `out->data.prepared` before calling `media_read_file` or `worker_prepare_bytes` so failures still identify the staged tray slot on the UI thread instead of leaving it stuck on `"..."`.
- `ErrCode err = media_cache_put_trusted(w->cache, att.sha256, (ByteSlice){bytes, len});` — The sender sees its own attachment from the cache without downloading it.
- `LOG_WARN("could not cache an upload: %s", err_str(err));` — Not fatal.
- `static ErrCode worker_present(ByteSlice data, AttachKind kind, uint32_t max_side, MediaResult...` — Thumbnails for pictures; audio and plain files only need to be present.
- `out->data.loaded.kind = job->kind;` — No need to read the whole file just to know it is there.
- `err = ERR_NOT_FOUND;` — A different size than announced: treat as absent.
- `ErrCode err = media_cache_put(w->cache, job->sha256, data);` — Downloads are untrusted until their digest matches (media_cache_put).
- `static ErrCode worker_prepare_emote(MediaWorker *w, const MediaJob *job, MediaResult *out) {` — --- Custom emotes ---------------------------------------------------------
- `memcpy(out->data.prepared.emote_name, job->emote_name, sizeof(out->data.prepared.emote_name));` — Named even on failure, so the UI can say which emote was refused.
- `out->data.prepared.reject.kind = EMOTE_REJECT_FILE_SIZE;` — Checked before reading.
- `err = media_prepare_emote((ByteSlice){source, source_len}, &bytes, &len, &out->data.prepared....` — Scaled and re-encoded to what every client accepts (and checked with their exact decoder), so the upload is the small version.
- `LOG_WARN("could not cache an emote upload");` — Not fatal: refetched later.
- `ErrCode err = media_cache_put(w->cache, job->sha256, data);` — Digest check.
- `static ErrCode worker_avatar_preview(const MediaImage *square, MediaImage *out) {` — --- Avatars (Part 5) ----------------------------------------------------------
- `static ErrCode worker_avatar_preview(const MediaImage *square, MediaImage *out) {` — A copy of the square with the circle mask applied (the upload keeps its corners).
- `size_t bytes = (size_t)square->width * square->height * 4u;` — <= 512 * 512 * 4.
- `err = ERR_TOO_LARGE;` — Cannot happen at 512 px; never upload it anyway.
- `attachment_set_name(&att, str_from_cstr("avatar.png"));` — Never the picked file's name.
- `static ErrCode worker_decode_avatar(ByteSlice data, uint32_t max_side, MediaResult *out) {` — Hub renditions are still decoded as hostile input: cropped square (so the mask always fits) and bounded by the large rendition's size.
- `ErrCode err = media_cache_put(w->cache, job->sha256, data);` — Digest check.
- `static bool worker_deliver(MediaWorker *w, MediaResult *result) {` — Blocks while the result queue is full, so a UI that stops polling slows the workers down instead of losing results.
- `ErrCode media_worker_start(MediaCache *cache, MediaWakeFn wake_fn, void *wake_userdata,` — Lifecycle: worker threads block indefinitely in `queue_pop_blocking` (0 idle wakeups/s) and exit cleanly when `media_worker_stop` calls `queue_close`.
- `job->path[sizeof(job->path) - 1u] = '\0';` — Paths are always terminated.

## `worker.h`
- `#define MEDIA_WORKER_THREADS   2u` — Worker thread pool for everything about media that is too slow for the UI thread: reading and hashing files, verifying downloads, writing the disk cache and decoding thumbnails (CLAUDE.md §2, "Worker Thread Pool").
- `#define MEDIA_WORKER_THREADS   2u` — The UI thread submits jobs with media_worker_submit (non-blocking) and collects results with media_worker_poll. Results never touch AppState; the wake callback only says "results are waiting".
- `#define MEDIA_WORKER_THREADS   2u` — Ownership: a job's `bytes` belong to the worker once submitted; a result's heap buffers belong to whoever polled it (media_result_release).
- `MEDIA_JOB_PREPARE_UPLOAD,` — Read a file the user picked, hash and classify it, copy it into the cache, and return an Attachment plus the bytes to upload.
- `MEDIA_JOB_PREPARE_MEMORY,` — Hash, classify, cache, and optionally E2EE-encrypt an in-memory buffer (used for snippets and forwarding cached attachments).
- `MEDIA_JOB_LOAD,` — Make a cached blob displayable: a thumbnail for images and videos, just "present" for audio and other files. ERR_NOT_FOUND when the blob is not cached yet (the caller then fetches it from the hub).
- `MEDIA_JOB_STORE,` — Verify downloaded bytes against their digest, cache them, then LOAD.
- `MEDIA_JOB_READ,` — Read a cached blob into memory (for the player).
- `MEDIA_JOB_EXPORT,` — Copy a cached blob to a path the user chose in a save dialog.
- `MEDIA_JOB_PREPARE_EMOTE,` — Part 4, custom emotes. PREPARE: read a picked file, check it decodes as an emote within the limits, cache it, return it for upload. LOAD: decode a cached emote (ERR_NOT_FOUND when not cached). STORE: verify downloaded bytes, cache them, then decode.
- `MEDIA_JOB_OPEN_AVATAR,` — Reads a picked photo and returns its bytes plus an uncropped preview of at most MEDIA_AVATAR_PREVIEW_PX. The bytes go back to the UI so the later crop uses exactly the photo that was shown, even if the file changes on disk.
- `MEDIA_JOB_PREPARE_AVATAR,` — Part 5, avatars. PREPARE: takes those bytes and `avatar_crop`, crops, shrinks to AVATAR_UPLOAD_PX and re-encodes as PNG (dropping its EXIF), for upload; also returns a circle-masked preview. LOAD / STORE: like the emote jobs, for a hub rendition, decoded square and circle-masked.
- `uint32_t avatar_token;` — OPEN_AVATAR / PREPARE_AVATAR: echoed in the result (also on failure), so the answer to an abandoned edit is ignored.
- `uint8_t sha256[ATTACH_SHA256_BYTES];` — Unused by PREPARE_UPLOAD.
- `uint64_t size;` — Expected blob size (LOAD/STORE/READ).
- `AttachKind kind;` — How to present it (LOAD/STORE).
- `uint32_t max_side;` — Thumbnail bound (LOAD/STORE).
- `bool is_full_size;` — LOAD for the full-window viewer (echoed in the result).
- `bool encrypt_e2ee;` — PREPARE_UPLOAD: encrypt blob client-side (Part 9).
- `AttachmentCrypto e2ee;` — STORE: decrypt downloaded E2EE blob before caching.
- `uint64_t channel_id;` — PREPARE_UPLOAD: where to post it.
- `uint32_t stage_token;` — PREPARE_UPLOAD: staged tray slot identifier.
- `char emote_name[EMOJI_MAX_NAME_BYTES + 1];` — PREPARE_EMOTE.
- `uint8_t *bytes;` — STORE: owned (bigbuf), `size` bytes.
- `char path[MEDIA_MAX_PATH_BYTES];` — PREPARE_UPLOAD source / EXPORT target.
- `bool is_full_size;` — Copied from the job.
- `char emote_name[EMOJI_MAX_NAME_BYTES + 1];` — PREPARE_EMOTE only.
- `EmoteReject reject;` — PREPARE_EMOTE failures: which limit was broken.
- `uint8_t *bytes;` — Owned (bigbuf), attachment.size bytes.
- `MediaImage preview;` — Owned when has_preview (PREPARE_UPLOAD).
- `} prepared;` — PREPARE_UPLOAD, PREPARE_MEMORY, and PREPARE_EMOTE.
- `MediaEmote frames;` — Owned.
- `} emote;` — LOAD_EMOTE and STORE_EMOTE.
- `MediaImage image;` — Owned when has_image.
- `} loaded;` — LOAD and STORE.
- `uint8_t *bytes;` — Owned (bigbuf): the PNG to upload.
- `MediaImage preview;` — Owned: circle-masked, AVATAR_UPLOAD_PX square.
- `} avatar_prepared;` — PREPARE_AVATAR.
- `MediaImage image;` — Owned: circle-masked square.
- `} avatar;` — LOAD_AVATAR and STORE_AVATAR.
- `uint8_t *bytes;` — Owned (bigbuf).
- `void media_worker_stop(MediaWorker **worker);` — Joins the threads and frees every queued job and unclaimed result.
- `ErrCode media_worker_submit(MediaWorker *worker, MediaJob *job);` — On ERR_OK the job (and its bytes) belongs to the worker and *job is zeroed. ERR_QUEUE_FULL when the pool is saturated: the caller keeps ownership.

