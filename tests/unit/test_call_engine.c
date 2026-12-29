#include <SDL3/SDL.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "media/call_engine.h"
#include "media/call_video.h"
#include "media/screen_annotate.h"
#include "net/call_wire.h"
#include "platform/plat_net.h"
#include "platform/plat_udp.h"
#include "test_util.h"

static void test_state_privacy_and_hotplug(void) {
    CallEngine *engine = NULL;
    CHECK(call_engine_create(NULL, NULL, &engine) == ERR_OK);

    CallSnapshot snap = call_engine_snapshot(engine);
    CHECK(snap.state == CALL_STATE_IDLE);
    CHECK(!snap.is_mic_hw_open);
    CHECK(!snap.is_cam_hw_open);

    uint8_t pubkey[PROTO_KEY_BYTES];
    uint32_t local_ip = 999u;
    uint16_t udp_port = 999u;
    ErrCode prep_err = call_engine_prepare_outgoing(engine, true, pubkey, &local_ip, &udp_port);
    if (prep_err == ERR_OK) {
        CHECK(local_ip == 0u);
        CHECK(udp_port == 0u);
        snap = call_engine_snapshot(engine);
        CHECK(snap.state == CALL_STATE_OUTGOING);
        CHECK(!snap.is_mic_hw_open);
        CHECK(!snap.is_cam_hw_open);
    }

    CallDeviceList list = {0};
    call_engine_list_devices(&list);
    CHECK(list.mic_count >= 1u);
    CHECK(list.speaker_count >= 1u);
    CHECK(list.camera_count >= 1u);

    call_engine_select_devices(engine, 12345u, 23456u, 34567u);
    call_engine_on_audio_device_removed(engine, 12345u);
    call_engine_on_audio_device_removed(engine, 23456u);
    call_engine_on_camera_device_removed(engine, 34567u);
    call_engine_on_camera_permission(engine, false);

    uint32_t sel_mic = 1u, sel_spk = 1u, sel_cam = 1u;
    call_engine_selected_devices(engine, &sel_mic, &sel_spk, &sel_cam);
    CHECK(sel_mic == 0u && sel_spk == 0u && sel_cam == 0u);

    call_engine_stop(engine);
    snap = call_engine_snapshot(engine);
    CHECK(snap.state == CALL_STATE_IDLE);
    CHECK(!snap.is_mic_hw_open);
    CHECK(!snap.is_cam_hw_open);

    call_engine_destroy(&engine);
    CHECK(engine == NULL);
}

#define PEER_CALL_ID  77u
#define PEER_WAIT_MS  3000u
#define LOOPBACK_IPV4 0x7F000001u

typedef struct {
    CallEngine *engine;
    MediaCrypto *crypto;
    PlatUdpSocket udp;
    PlatUdpAddr engine_addr;
} PeerRig;

static bool peer_start_on(PeerRig *rig, PlatUdpScope scope, uint16_t relay_port) {
    uint8_t engine_key[PROTO_KEY_BYTES];
    uint32_t ip = 0;
    uint16_t port = 0;
    if (plat_udp_open(scope, 0, &rig->udp) != ERR_OK ||
        call_engine_create(NULL, NULL, &rig->engine) != ERR_OK ||
        call_engine_prepare_outgoing(rig->engine, false, engine_key, &ip, &port) != ERR_OK ||
        media_crypto_create(CRYPTO_ROLE_SERVER, &rig->crypto) != ERR_OK) {
        return false;
    }
    CallActiveParams params = {.call_id = PEER_CALL_ID, .is_caller = true,
                               .peer_udp_port = rig->udp.port, .hub_host = "127.0.0.1",
                               .relay_udp_port = relay_port};
    if (scope == PLAT_UDP_LOOPBACK_V6) {
        params.peer_ip[PROTO_IP_BYTES - 1u] = 1u;
    } else {
        plat_udp_ip_from_ipv4(LOOPBACK_IPV4, params.peer_ip);
    }
    media_crypto_public_key(rig->crypto, params.peer_pubkey);
    return plat_udp_addr_from_ip(params.peer_ip, port, &rig->engine_addr) &&
           media_crypto_derive(rig->crypto, PEER_CALL_ID, engine_key) == ERR_OK &&
           call_engine_start_active(rig->engine, &params) == ERR_OK;
}

static bool peer_start(PeerRig *rig) {
    return peer_start_on(rig, PLAT_UDP_LOOPBACK_V4, 0);
}

static void peer_stop(PeerRig *rig) {
    call_engine_destroy(&rig->engine);
    media_crypto_destroy(&rig->crypto);
    plat_socket_close(rig->udp.fd);
}

static void peer_send(PeerRig *rig, uint8_t flags, const uint8_t *plain, size_t len) {
    uint8_t wire[CALL_UDP_MAX_DATAGRAM];
    size_t wire_len = 0;
    CHECK(media_crypto_seal(rig->crypto, flags, bytes_make(plain, len), wire, sizeof(wire), &wire_len) == ERR_OK);
    CHECK(plat_udp_send(rig->udp.fd, wire, wire_len, &rig->engine_addr) == (ssize_t)wire_len);
}

static void peer_send_stroke(PeerRig *rig, const AnnotateStroke *stroke, size_t extra_bytes) {
    uint8_t plain[CALL_MEDIA_HDR_BYTES + ANNOTATE_WIRE_MAX_BYTES + 8u] = {(uint8_t)CALL_MEDIA_ANNOTATE};
    size_t len = 0;
    CHECK(annotate_encode(stroke, &plain[CALL_MEDIA_HDR_BYTES], ANNOTATE_WIRE_MAX_BYTES, &len) == ERR_OK);
    peer_send(rig, MEDIA_FLAG_ANNOTATE, plain, CALL_MEDIA_HDR_BYTES + len + extra_bytes);
}

static bool peer_wait_stroke(PeerRig *rig, AnnotateKind kind, AnnotateStroke *out) {
    Uint64 deadline = SDL_GetTicks() + PEER_WAIT_MS;
    while (SDL_GetTicks() < deadline) {
        PlatPollFd pfd = plat_pollfd(rig->udp.fd, POLLIN);
        (void)plat_poll(&pfd, 1, 20);
        uint8_t wire[CALL_UDP_MAX_DATAGRAM];
        uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
        PlatUdpAddr from = {0};
        size_t len = 0;
        uint8_t flags = 0;
        ssize_t n = plat_udp_recv(rig->udp.fd, wire, sizeof(wire), &from);
        if (n <= 0 || media_crypto_open(rig->crypto, bytes_make(wire, (size_t)n), &flags, NULL, plain,
                                        sizeof(plain), &len) != ERR_OK) {
            continue;
        }
        if (len > CALL_MEDIA_HDR_BYTES && plain[0] == (uint8_t)CALL_MEDIA_ANNOTATE) {
            CHECK(flags == MEDIA_FLAG_ANNOTATE);
            ByteSlice body = bytes_make(&plain[CALL_MEDIA_HDR_BYTES], len - CALL_MEDIA_HDR_BYTES);
            CHECK(annotate_decode(body, 0u, 0, out) == ERR_OK);
            if (out->kind == kind) {
                return true;
            }
        }
    }
    return false;
}

static AnnotateStroke make_stroke(uint32_t id, uint16_t end_x) {
    AnnotateStroke stroke = {.stroke_id = id, .kind = ANNOTATE_FREEHAND, .color_rgba = 0xFF3B30FFu,
                             .width_px = 4u, .point_count = 2u};
    stroke.points[0] = (AnnotatePoint){100u, 200u};
    stroke.points[1] = (AnnotatePoint){end_x, 4000u};
    return stroke;
}

static void test_annotations_cross_the_call(void) {
    PeerRig rig = {0};
    AnnotateStroke stroke = make_stroke(5u, 3000u);
    CHECK(call_engine_send_annotation(NULL, &stroke) == ERR_INVALID_ARG);
    CHECK(peer_start(&rig));

    AnnotateStroke got = {0};
    CHECK(call_engine_send_annotation(rig.engine, &stroke) == ERR_OK);
    CHECK(peer_wait_stroke(&rig, ANNOTATE_FREEHAND, &got));
    CHECK(got.stroke_id == 5u && got.point_count == 2u && got.points[1].x == 3000u);
    AnnotateStroke clear = {.stroke_id = 6u, .kind = ANNOTATE_CLEAR, .width_px = 1u};
    CHECK(call_engine_send_annotation(rig.engine, &clear) == ERR_OK);
    CHECK(peer_wait_stroke(&rig, ANNOTATE_CLEAR, &got));

    AnnotateStroke bad = make_stroke(8u, 1000u);
    AnnotateStroke good = make_stroke(9u, 2000u);
    peer_send_stroke(&rig, &bad, 3u);
    peer_send_stroke(&rig, &good, 0u);
    AnnotateStroke taken[CALL_ANNOTATE_QUEUE] = {0};
    uint32_t count = 0;
    for (Uint64 end = SDL_GetTicks() + PEER_WAIT_MS; count == 0 && SDL_GetTicks() < end; SDL_Delay(5)) {
        count = call_engine_take_annotations(rig.engine, taken, CALL_ANNOTATE_QUEUE);
    }
    CHECK(count == 1u && taken[0].stroke_id == 9u && taken[0].points[1].x == 2000u);

    for (uint32_t i = 0; i < CALL_ANNOTATE_QUEUE + 20u; i++) {
        AnnotateStroke flood = make_stroke(100u + i, 2000u);
        peer_send_stroke(&rig, &flood, 0u);
    }
    SDL_Delay(200);
    count = call_engine_take_annotations(rig.engine, taken, CALL_ANNOTATE_QUEUE);
    CHECK(count > 0u && count <= CALL_ANNOTATE_QUEUE);
    CHECK(call_engine_take_annotations(rig.engine, taken, CALL_ANNOTATE_QUEUE) == 0u);

    call_engine_stop(rig.engine);
    CHECK(call_engine_send_annotation(rig.engine, &stroke) == ERR_UNAVAILABLE);
    peer_stop(&rig);
}

static bool has_ipv6_loopback(void) {
    PlatUdpSocket probe = {.fd = -1};
    bool is_available = plat_udp_open(PLAT_UDP_LOOPBACK_V6, 0, &probe) == ERR_OK;
    plat_socket_close(probe.fd);
    return is_available;
}

static bool wait_using_relay(CallEngine *engine) {
    for (Uint64 end = SDL_GetTicks() + PEER_WAIT_MS; SDL_GetTicks() < end; SDL_Delay(5)) {
        if (call_engine_snapshot(engine).using_relay) {
            return true;
        }
    }
    return false;
}

static void test_direct_call_over_ipv6(void) {
    if (!has_ipv6_loopback()) {
        fprintf(stderr, "  (no IPv6 loopback: direct IPv6 call not tested)\n");
        return;
    }
    PlatUdpSocket relay = {.fd = -1};
    CHECK(plat_udp_open(PLAT_UDP_LOOPBACK_V4, 0, &relay) == ERR_OK);
    PeerRig rig = {0};
    CHECK(peer_start_on(&rig, PLAT_UDP_LOOPBACK_V6, relay.port));
    CHECK(!call_engine_snapshot(rig.engine).using_relay);

    AnnotateStroke stroke = make_stroke(5u, 3000u);
    AnnotateStroke got = {0};
    CHECK(call_engine_send_annotation(rig.engine, &stroke) == ERR_OK);
    CHECK(peer_wait_stroke(&rig, ANNOTATE_FREEHAND, &got) && got.stroke_id == 5u);
    for (uint32_t i = 0; i < 20u; i++) {
        peer_send_stroke(&rig, &stroke, 0u);
        SDL_Delay(100);
    }
    CHECK(!call_engine_snapshot(rig.engine).using_relay);
    CHECK(wait_using_relay(rig.engine));
    peer_send_stroke(&rig, &stroke, 0u);
    for (Uint64 end = SDL_GetTicks() + 1000u; call_engine_snapshot(rig.engine).using_relay && SDL_GetTicks() < end;) {
        SDL_Delay(5);
    }
    CHECK(!call_engine_snapshot(rig.engine).using_relay);
    peer_stop(&rig);
    plat_socket_close(relay.fd);
}

static void peer_send_frame(PeerRig *rig, CallVideoEnc *enc, uint32_t frame_id, uint8_t flags) {
    static uint8_t i420[CALL_VIDEO_ENC_W * CALL_VIDEO_ENC_H * 3u / 2u];
    static uint8_t vp8[CALL_VIDEO_MAX_FRAME_BYTES];
    size_t y_bytes = (size_t)CALL_VIDEO_ENC_W * CALL_VIDEO_ENC_H;
    size_t len = 0;
    bool is_key = false;
    memset(i420, 128, sizeof(i420));
    CHECK(call_video_enc_encode_i420(enc, i420, i420 + y_bytes, i420 + y_bytes + y_bytes / 4u,
                                     (int)CALL_VIDEO_ENC_W, (int)(CALL_VIDEO_ENC_W / 2u), true, vp8,
                                     sizeof(vp8), &len, &is_key) == ERR_OK);
    CHECK(len > 0 && len <= CALL_VIDEO_FRAG_MAX_BYTES);
    if (len == 0 || len > CALL_VIDEO_FRAG_MAX_BYTES) {
        return;
    }
    uint8_t plain[CALL_MEDIA_VIDEO_HDR_BYTES + CALL_VIDEO_FRAG_MAX_BYTES] = {(uint8_t)CALL_MEDIA_VIDEO_FRAG};
    plain[8] = (uint8_t)frame_id;
    plain[12] = 1u;
    plain[13] = (uint8_t)(CALL_VIDEO_ENC_W >> 8u);
    plain[14] = (uint8_t)(CALL_VIDEO_ENC_W & 0xFFu);
    plain[15] = (uint8_t)(CALL_VIDEO_ENC_H >> 8u);
    plain[16] = (uint8_t)(CALL_VIDEO_ENC_H & 0xFFu);
    plain[17] = is_key ? 1u : 0u;
    memcpy(&plain[CALL_MEDIA_VIDEO_HDR_BYTES], vp8, len);
    peer_send(rig, flags, plain, CALL_MEDIA_VIDEO_HDR_BYTES + len);
}

static bool wait_remote(CallEngine *engine, bool wants_screen) {
    for (Uint64 end = SDL_GetTicks() + PEER_WAIT_MS; SDL_GetTicks() < end; SDL_Delay(5)) {
        CallSnapshot snap = call_engine_snapshot(engine);
        if (snap.has_remote_video && snap.has_remote_screen == wants_screen) {
            return true;
        }
    }
    return false;
}

static void test_screen_is_told_from_camera(void) {
    PeerRig rig = {0};
    CallVideoEnc *enc = NULL;
    CHECK(call_video_enc_create(CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H, &enc) == ERR_OK);
    CHECK(peer_start(&rig));
    CHECK(!call_engine_snapshot(rig.engine).has_remote_screen);
    peer_send_frame(&rig, enc, 1u, MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN);
    CHECK(wait_remote(rig.engine, true));
    peer_send_frame(&rig, enc, 2u, MEDIA_FLAG_VIDEO);
    CHECK(wait_remote(rig.engine, false));
    call_video_enc_destroy(&enc);
    peer_stop(&rig);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    (void)SDL_Init(SDL_INIT_AUDIO);
    RUN_TEST(test_state_privacy_and_hotplug);
    RUN_TEST(test_annotations_cross_the_call);
    RUN_TEST(test_direct_call_over_ipv6);
    RUN_TEST(test_screen_is_told_from_camera);
    SDL_Quit();
    return test_finish("call_engine");
}
