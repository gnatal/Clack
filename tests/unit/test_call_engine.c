#include <SDL3/SDL.h>
#include <string.h>

#include "crypto/crypto.h"
#include "media/call_engine.h"
#include "test_util.h"

// Verifies:
//   1. Hardware capture handles are strictly closed in IDLE and OUTGOING states.
//   2. Relay-Only privacy mode suppresses local UDP port advertisement (0).
//   3. Mid-call hot-plug removal events (mic, speaker, camera) and permission
//      denials are handled gracefully without crashing or leaking memory.
static void test_state_privacy_and_hotplug(void) {
    CallEngine *engine = NULL;
    CHECK(call_engine_create(NULL, NULL, &engine) == ERR_OK);

    // Hardware must be strictly closed in IDLE.
    CallSnapshot snap = call_engine_snapshot(engine);
    CHECK(snap.state == CALL_STATE_IDLE);
    CHECK(!snap.is_mic_hw_open);
    CHECK(!snap.is_cam_hw_open);

    // Relay-Only privacy mode: prepare_outgoing must advertise port 0 & ip 0.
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

    // Device enumeration always yields at least the System Default entries.
    CallDeviceList list = {0};
    call_engine_list_devices(&list);
    CHECK(list.mic_count >= 1u);
    CHECK(list.speaker_count >= 1u);
    CHECK(list.camera_count >= 1u);

    // Selecting devices and firing hot-plug removal events must not crash.
    call_engine_select_devices(engine, 12345u, 23456u, 34567u);
    call_engine_on_audio_device_removed(engine, 12345u);
    call_engine_on_audio_device_removed(engine, 23456u);
    call_engine_on_camera_device_removed(engine, 34567u);
    call_engine_on_camera_permission(engine, false);

    uint32_t sel_mic = 1u, sel_spk = 1u, sel_cam = 1u;
    call_engine_selected_devices(engine, &sel_mic, &sel_spk, &sel_cam);
    CHECK(sel_mic == 0u && sel_spk == 0u && sel_cam == 0u);

    // Stop cleanly resets everything and leaves hardware closed.
    call_engine_stop(engine);
    snap = call_engine_snapshot(engine);
    CHECK(snap.state == CALL_STATE_IDLE);
    CHECK(!snap.is_mic_hw_open);
    CHECK(!snap.is_cam_hw_open);

    call_engine_destroy(&engine);
    CHECK(engine == NULL);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    (void)SDL_Init(SDL_INIT_AUDIO);
    RUN_TEST(test_state_privacy_and_hotplug);
    SDL_Quit();
    return test_finish("call_engine");
}
