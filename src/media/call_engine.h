#ifndef CLACK_MEDIA_CALL_ENGINE_H
#define CLACK_MEDIA_CALL_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "crypto/crypto.h"
#include "media/call_recorder.h"
#include "media/call_video.h"
#include "media/huddle_media.h"
#include "media/screen_annotate.h"
#include "net/protocol.h"

#define CALL_MAX_DEVICES       16u
#define CALL_DEVICE_NAME_BYTES 96u
#define CALL_ANNOTATE_QUEUE    32u
#define CALL_I420_MAX_BYTES    ((size_t)CALL_VIDEO_MAX_W * (size_t)CALL_VIDEO_MAX_H * 3u / 2u)

typedef enum {
    CALL_STATE_IDLE = 0,
    CALL_STATE_OUTGOING,
    CALL_STATE_INCOMING,
    CALL_STATE_ACTIVE,
} CallState;

typedef enum {
    CALL_QUALITY_UNKNOWN = 0,
    CALL_QUALITY_GOOD,
    CALL_QUALITY_FAIR,
    CALL_QUALITY_POOR,
} CallQuality;

typedef struct {
    uint32_t id;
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

typedef struct {
    CallState state;
    bool is_muted;
    bool cam_enabled;
    bool screen_enabled;
    bool is_screen_starting;
    bool blur_enabled;
    bool relay_only;
    bool using_relay;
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
    bool has_remote_video;
    bool has_remote_screen;
} CallSnapshot;

typedef struct {
    uint64_t call_id;
    bool is_caller;
    bool want_video;
    bool relay_only;
    uint8_t peer_pubkey[PROTO_KEY_BYTES];
    uint8_t peer_ip[PROTO_IP_BYTES];
    uint16_t peer_udp_port;
    const char *hub_host;
    uint16_t relay_udp_port;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
} CallActiveParams;

typedef void (*CallWakeFn)(void *userdata);

typedef struct CallEngine CallEngine;

ErrCode call_engine_create(CallWakeFn wake_fn, void *wake_userdata, CallEngine **out_engine);
void call_engine_destroy(CallEngine **engine);

ErrCode call_engine_prepare_outgoing(CallEngine *engine, bool relay_only,
                                     uint8_t out_pubkey[PROTO_KEY_BYTES],
                                     uint32_t *out_local_ip_be, uint16_t *out_udp_port);

ErrCode call_engine_prepare_answer(CallEngine *engine, bool relay_only,
                                   uint8_t out_pubkey[PROTO_KEY_BYTES],
                                   uint32_t *out_local_ip_be, uint16_t *out_udp_port);

ErrCode call_engine_start_active(CallEngine *engine, const CallActiveParams *params);

typedef struct {
    HuddleMedia *media;
    const char *hub_host;
    uint16_t relay_udp_port;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool is_muted;
} CallHuddleParams;

ErrCode call_engine_start_huddle(CallEngine *engine, const CallHuddleParams *params);
void call_engine_force_keyframe(CallEngine *engine);

void call_engine_start_recording(CallEngine *engine, CallRecorder **recorder);
void call_engine_stop_recording(CallEngine *engine);

void call_engine_stop(CallEngine *engine);

void call_engine_set_muted(CallEngine *engine, bool is_muted);
void call_engine_set_camera(CallEngine *engine, bool enabled);
void call_engine_set_screen_share(CallEngine *engine, bool enabled);
void call_engine_set_blur(CallEngine *engine, bool enabled);
void call_engine_set_relay_only(CallEngine *engine, bool relay_only);

void call_engine_list_devices(CallDeviceList *out_list);
void call_engine_select_devices(CallEngine *engine, uint32_t mic_id, uint32_t speaker_id,
                                uint32_t cam_id);
void call_engine_selected_devices(const CallEngine *engine, uint32_t *out_mic,
                                  uint32_t *out_speaker, uint32_t *out_cam);

void call_engine_on_audio_device_removed(CallEngine *engine, uint32_t device_id);
void call_engine_on_camera_device_removed(CallEngine *engine, uint32_t cam_id);
void call_engine_on_camera_permission(CallEngine *engine, bool approved);

ErrCode call_engine_send_annotation(CallEngine *engine, const AnnotateStroke *stroke);
uint32_t call_engine_take_annotations(CallEngine *engine, AnnotateStroke *out, uint32_t cap);

CallSnapshot call_engine_snapshot(const CallEngine *engine);

bool call_engine_copy_video_frame(CallEngine *engine, bool is_local, uint32_t last_gen,
                                  uint8_t *out_i420, size_t out_cap, uint32_t *out_w,
                                  uint32_t *out_h, uint32_t *out_gen);

#endif
