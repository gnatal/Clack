#ifndef CLACK_MEDIA_CALL_ENGINE_H
#define CLACK_MEDIA_CALL_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "crypto/crypto.h"
#include "media/call_video.h"
#include "net/protocol.h"

// Real-time voice & video call engine (Part 6).
//
// Security & lifecycle guarantees:
//   * Hardware capture devices (microphone and webcam) are ONLY opened while
//     in CALL_STATE_ACTIVE (and webcam only while cam_enabled is true).
//     Ending a call or disabling the camera closes the OS hardware handle
//     immediately.
//   * All audio, video, and ping/pong UDP datagrams are end-to-end encrypted
//     with MediaCrypto (X25519 + AEAD XChaCha20-Poly1305 + replay window).
//   * When relay_only is enabled, no direct P2P datagrams are ever sent,
//     preventing peer IP address disclosure.
//   * Hardware hot-plug events (unplugging mic, speaker, or webcam mid-call)
//     close the dead device cleanly and fall back without crashing.

#define CALL_MAX_DEVICES       16u
#define CALL_DEVICE_NAME_BYTES 96u
#define CALL_NOTICE_BYTES      160u
#define CALL_I420_MAX_BYTES    ((size_t)CALL_VIDEO_MAX_W * (size_t)CALL_VIDEO_MAX_H * 3u / 2u)

typedef enum {
    CALL_STATE_IDLE = 0,
    CALL_STATE_OUTGOING,  // Dialing peer; UDP socket open, mic/cam still closed.
    CALL_STATE_INCOMING,  // Ringing; no media hardware open.
    CALL_STATE_ACTIVE,    // Encrypted media streaming.
} CallState;

typedef enum {
    CALL_QUALITY_UNKNOWN = 0,
    CALL_QUALITY_GOOD,
    CALL_QUALITY_FAIR,
    CALL_QUALITY_POOR,
} CallQuality;

typedef struct {
    uint32_t id;  // SDL_AudioDeviceID or SDL_CameraID (0 = system default).
    char name[CALL_DEVICE_NAME_BYTES];
} CallDeviceInfo;

typedef struct {
    CallDeviceInfo mics[CALL_MAX_DEVICES];
    uint32_t mic_count;
    CallDeviceInfo speakers[CALL_MAX_DEVICES];
    uint32_t speaker_count;
    CallDeviceInfo cameras[CALL_MAX_DEVICES];
    uint32_t camera_count;
} CallDeviceList;

// Read-only telemetry snapshot copied safely to the UI thread.
typedef struct {
    CallState state;
    bool is_muted;
    bool cam_enabled;
    bool screen_enabled;
    bool blur_enabled;
    bool relay_only;
    bool using_relay;
    // Direct truth of whether OS capture handles are currently open.
    bool is_mic_hw_open;
    bool is_cam_hw_open;
    bool is_local_speaking;
    bool is_remote_speaking;
    float local_level;
    float remote_level;
    uint32_t rtt_ms;
    uint32_t loss_permille;
    uint32_t jitter_ms;
    CallQuality quality;
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    uint32_t local_video_gen;
    uint32_t remote_video_gen;
    bool has_remote_video;
} CallSnapshot;

// Parameters passed when transitioning to CALL_STATE_ACTIVE.
typedef struct {
    uint64_t call_id;
    bool is_caller;
    bool want_video;
    bool relay_only;
    uint8_t peer_pubkey[PROTO_KEY_BYTES];
    uint32_t peer_ip_be;          // 0 if relay_only.
    uint16_t peer_udp_port;       // 0 if relay_only.
    const char *hub_host;         // Hub hostname/IP for UDP relay.
    uint16_t relay_udp_port;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
} CallActiveParams;

typedef void (*CallWakeFn)(void *userdata);

typedef struct CallEngine CallEngine;

ErrCode call_engine_create(CallWakeFn wake_fn, void *wake_userdata, CallEngine **out_engine);
void call_engine_destroy(CallEngine **engine);

// Step 1 for caller: binds local UDP socket, generates ephemeral X25519 keypair,
// enters CALL_STATE_OUTGOING, and returns the public key + local UDP port to
// send in PACKET_CALL_START. (If relay_only is true, out_udp_port is set to 0.)
ErrCode call_engine_prepare_outgoing(CallEngine *engine, bool relay_only,
                                     uint8_t out_pubkey[PROTO_KEY_BYTES],
                                     uint32_t *out_local_ip_be, uint16_t *out_udp_port);

// Step 1 for callee accepting an incoming call: binds UDP socket, generates
// ephemeral X25519 keypair, and returns the public key + UDP port for
// PACKET_CALL_ACCEPT.
ErrCode call_engine_prepare_answer(CallEngine *engine, bool relay_only,
                                   uint8_t out_pubkey[PROTO_KEY_BYTES],
                                   uint32_t *out_local_ip_be, uint16_t *out_udp_port);

// Starts encrypted audio (+ optional video) streaming.
ErrCode call_engine_start_active(CallEngine *engine, const CallActiveParams *params);

// Ends any active or prepared call, immediately closing mic, speaker, camera,
// UDP socket, and wiping ephemeral call keys.
void call_engine_stop(CallEngine *engine);

// Mid-call controls (UI thread).
void call_engine_set_muted(CallEngine *engine, bool is_muted);
void call_engine_set_camera(CallEngine *engine, bool enabled);
void call_engine_set_screen_share(CallEngine *engine, bool enabled);
void call_engine_set_blur(CallEngine *engine, bool enabled);
void call_engine_set_relay_only(CallEngine *engine, bool relay_only);

// Device enumeration & selection (UI thread).
void call_engine_list_devices(CallDeviceList *out_list);
void call_engine_select_devices(CallEngine *engine, uint32_t mic_id, uint32_t speaker_id,
                                uint32_t cam_id);
void call_engine_selected_devices(const CallEngine *engine, uint32_t *out_mic,
                                  uint32_t *out_speaker, uint32_t *out_cam);

// Hardware hot-plug notifications from SDL events (UI thread).
void call_engine_on_audio_device_removed(CallEngine *engine, uint32_t device_id);
void call_engine_on_camera_device_removed(CallEngine *engine, uint32_t cam_id);
void call_engine_on_camera_permission(CallEngine *engine, bool approved);

// Telemetry and notices (UI thread).
CallSnapshot call_engine_snapshot(const CallEngine *engine);
// Pops one pending hardware/call notice (returns false if none).
bool call_engine_pop_notice(CallEngine *engine, char out[CALL_NOTICE_BYTES]);

// Copies the latest local or remote I420 video frame if generation != last_gen.
// Returns true when a newer frame was copied.
bool call_engine_copy_video_frame(CallEngine *engine, bool is_local, uint32_t last_gen,
                                  uint8_t *out_i420, size_t out_cap, uint32_t *out_w,
                                  uint32_t *out_h, uint32_t *out_gen);

#endif
