// Streaming player tests (Part 3). SDL's "dummy" audio driver consumes
// samples in real time without a sound card, so the audio clock is
// exercised exactly as on a desktop.

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "media/cache.h"
#include "media/decode.h"
#include "media/player.h"
#include "test_util.h"

#ifndef CLACK_FIXTURE_DIR
#error "CLACK_FIXTURE_DIR must point at tests/fixtures"
#endif

#define PLAYER_TEST_TIMEOUT_MS 5000u

static uint8_t *load_fixture(const char *name, size_t *out_len) {
    char path[512];
    int n = SDL_snprintf(path, sizeof(path), "%s/media/%s", CLACK_FIXTURE_DIR, name);
    uint8_t *bytes = NULL;
    if (n <= 0 || (size_t)n >= sizeof(path) ||
        media_read_file(path, 1024u * 1024u, &bytes, out_len) != ERR_OK) {
        return NULL;
    }
    return bytes;
}

typedef struct {
    MediaPlayerStatus last;
    uint32_t frames;
    uint32_t max_position_ms;
    bool did_go_backwards;
} PlayRun;

// Updates the player like the UI would (every ~5 ms) until it settles.
static PlayRun run_until_settled(MediaPlayer *player, uint32_t timeout_ms) {
    PlayRun run = {0};
    uint64_t deadline = SDL_GetTicks() + timeout_ms;
    while (SDL_GetTicks() < deadline) {
        MediaPlayerStatus status = media_player_update(player);
        if (status.has_new_frame) {
            run.frames++;
            CHECK(status.frame.planes[0] != NULL && status.frame.width > 0);
            // Touch every byte of the Y plane: ASan checks the bounds.
            uint32_t sum = 0;
            for (size_t i = 0; i < (size_t)status.frame.width * status.frame.height; i++) {
                sum += status.frame.planes[0][i];
            }
            (void)sum;
        }
        if (status.position_ms + 50u < run.max_position_ms) {
            run.did_go_backwards = true;
        }
        if (status.position_ms > run.max_position_ms) {
            run.max_position_ms = status.position_ms;
        }
        run.last = status;
        if (status.state == MEDIA_PLAYER_ENDED || status.state == MEDIA_PLAYER_FAILED) {
            break;
        }
        SDL_Delay(5);
    }
    return run;
}

static void test_plays_video_to_the_end(void) {
    size_t len = 0;
    uint8_t *bytes = load_fixture("clip.mp4", &len);
    CHECK(bytes != NULL);
    MediaPlayer *player = NULL;
    CHECK(media_player_open(&bytes, len, 0u, false, &player) == ERR_OK);
    CHECK(bytes == NULL);  // Ownership moved.
    PlayRun run = run_until_settled(player, PLAYER_TEST_TIMEOUT_MS);
    CHECK(run.last.state == MEDIA_PLAYER_ENDED);
    CHECK(run.last.has_video && run.last.width == 64 && run.last.height == 48);
    CHECK(run.frames >= 2);
    CHECK(!run.did_go_backwards);
    CHECK(run.last.duration_ms >= 400 && run.last.duration_ms <= 700);
    // Play again after the end: restarts from zero.
    media_player_toggle_pause(player);
    run = run_until_settled(player, PLAYER_TEST_TIMEOUT_MS);
    CHECK(run.last.state == MEDIA_PLAYER_ENDED);
    CHECK(run.frames >= 1);
    media_player_close(&player);
    CHECK(player == NULL);
}

// Regression: containers that store audio in ~1 s chunks put many video
// packets ahead of the next audio packet. The player once discarded the
// pictures it decoded while reaching that audio, so only the first frame
// was ever shown while the sound played.
static void test_chunk_interleaved_video_keeps_moving(void) {
    size_t len = 0;
    uint8_t *bytes = load_fixture("chunked.mp4", &len);
    CHECK(bytes != NULL);
    MediaPlayer *player = NULL;
    CHECK(media_player_open(&bytes, len, 0u, false, &player) == ERR_OK);
    PlayRun run = run_until_settled(player, PLAYER_TEST_TIMEOUT_MS);
    CHECK(run.last.state == MEDIA_PLAYER_ENDED);
    // 2 s at 30 fps = 60 pictures; allow for the UI loop's own timing.
    CHECK(run.frames >= 30);
    fprintf(stderr, "    pictures shown: %u of 60\n", run.frames);
    media_player_close(&player);
}

static void test_plays_audio_and_pauses(void) {
    size_t len = 0;
    uint8_t *bytes = load_fixture("tone.mp3", &len);
    MediaPlayer *player = NULL;
    CHECK(media_player_open(&bytes, len, 0u, true, &player) == ERR_OK);
    // Paused from the start: time must not move.
    SDL_Delay(150);
    MediaPlayerStatus status = media_player_update(player);
    CHECK(status.state == MEDIA_PLAYER_PLAYING);
    CHECK(status.is_paused && !status.has_video);
    CHECK(status.position_ms < 30);
    media_player_set_paused(player, false);
    PlayRun run = run_until_settled(player, PLAYER_TEST_TIMEOUT_MS);
    CHECK(run.last.state == MEDIA_PLAYER_ENDED);
    CHECK(run.max_position_ms >= 400);
    media_player_close(&player);
}

static void test_seek_moves_the_clock(void) {
    size_t len = 0;
    uint8_t *bytes = load_fixture("clip.mp4", &len);
    MediaPlayer *player = NULL;
    CHECK(media_player_open(&bytes, len, 0u, true, &player) == ERR_OK);
    SDL_Delay(100);
    media_player_seek(player, 300);
    MediaPlayerStatus status = media_player_update(player);
    CHECK(status.position_ms >= 250);
    media_player_seek(player, 999999);  // Clamped to the duration.
    status = media_player_update(player);
    CHECK(status.duration_ms == 0 || status.position_ms <= status.duration_ms);
    media_player_close(&player);
}

static void test_hostile_inputs_fail_or_end(void) {
    const char *names[] = {"clip.mp4", "tone.mp3", "tone.wav", "bomb.png"};
    for (size_t f = 0; f < sizeof(names) / sizeof(names[0]); f++) {
        size_t len = 0;
        uint8_t *original = load_fixture(names[f], &len);
        CHECK(original != NULL);
        for (size_t cut = 8; original != NULL && cut <= len; cut += (len / 6u) + 1u) {
            uint8_t *bytes = bigbuf_alloc(cut);
            CHECK(bytes != NULL);
            memcpy(bytes, original, cut);
            if (cut > 64) {
                bytes[cut / 2u] ^= 0x5Au;  // And a corrupted byte mid-file.
            }
            MediaPlayer *player = NULL;
            CHECK(media_player_open(&bytes, cut, 0u, false, &player) == ERR_OK);
            PlayRun run = run_until_settled(player, PLAYER_TEST_TIMEOUT_MS);
            CHECK(run.last.state == MEDIA_PLAYER_ENDED || run.last.state == MEDIA_PLAYER_FAILED);
            media_player_close(&player);
        }
        bigbuf_free(original);
    }
}

static void test_close_while_loading(void) {
    for (int i = 0; i < 5; i++) {
        size_t len = 0;
        uint8_t *bytes = load_fixture("clip.mp4", &len);
        MediaPlayer *player = NULL;
        CHECK(media_player_open(&bytes, len, 0u, false, &player) == ERR_OK);
        media_player_close(&player);  // Races the decoder thread's start-up.
    }
}

int main(void) {
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    CHECK(SDL_Init(SDL_INIT_AUDIO));
    media_init();
    RUN_TEST(test_plays_video_to_the_end);
    RUN_TEST(test_chunk_interleaved_video_keeps_moving);
    RUN_TEST(test_plays_audio_and_pauses);
    RUN_TEST(test_seek_moves_the_clock);
    RUN_TEST(test_hostile_inputs_fail_or_end);
    RUN_TEST(test_close_while_loading);
    SDL_Quit();
    return test_finish("test_media_player");
}
