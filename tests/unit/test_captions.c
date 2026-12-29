#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "media/call_dsp.h"
#include "media/caption_engine.h"
#include "platform/plat_proc.h"
#include "test_util.h"

#if defined(_WIN32)

static void test_captions_are_unavailable(void) {
    char program[CAPTIONS_PATH_BYTES];
    char text[CAPTIONS_LINE_BYTES];
    int16_t pcm[16] = {0};
    CaptionTranscriber transcriber = {.whisper_bin = CAPTIONS_PROGRAM, .model_path = "model.bin"};
    CHECK(!plat_find_program(CAPTIONS_PROGRAM, program, sizeof(program)));
    CHECK(captions_transcribe_pcm_s16(&transcriber, pcm, 16u, text, sizeof(text)) == ERR_UNAVAILABLE);
}

int main(void) {
    RUN_TEST(test_captions_are_unavailable);
    return test_finish("captions");
}

#else

#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SPEAKER_A 11u
#define SPEAKER_B 22u

static char g_dir[] = "/tmp/clack-captions-XXXXXX";

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static int64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static void write_program(const char *name, const char *body, char *out_path, size_t cap) {
    snprintf(out_path, cap, "%s/%s", g_dir, name);
    FILE *file = fopen(out_path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fprintf(file, "#!/bin/sh\n%s\n", body);
        fclose(file);
    }
    CHECK(chmod(out_path, 0700) == 0);
}

static ErrCode run_shell(const char *script, ByteSlice input, uint32_t timeout_ms, const atomic_bool *cancel,
                         char *out, size_t cap, size_t *len) {
    const char *argv[] = {"sh", "-c", script, NULL};
    PlatFilterRun run = {.input = input, .out = out, .out_cap = cap, .timeout_ms = timeout_ms, .should_cancel = cancel};
    return plat_run_filter(argv, &run, len);
}

static void test_filter_moves_data_both_ways(void) {
    size_t big = 700000u;
    uint8_t *input = malloc(big);
    char *echoed = malloc(big + 1u);
    char small[8];
    size_t len = 0;
    CHECK(input != NULL && echoed != NULL);
    if (input == NULL || echoed == NULL) {
        exit(1);
    }
    for (size_t i = 0; i < big; i++) {
        input[i] = (uint8_t)(i * 31u);
    }
    CHECK(run_shell("cat", bytes_make(input, big), 20000u, NULL, echoed, big + 1u, &len) == ERR_OK);
    CHECK(len == big && memcmp(echoed, input, big) == 0);
    CHECK(run_shell("cat >/dev/null; echo 0123456789; echo noise >&2", bytes_make(input, big), 20000u, NULL, small,
                    sizeof(small), &len) == ERR_OK);
    CHECK(len == 7u && strcmp(small, "0123456") == 0);
    CHECK(run_shell("exit 3", bytes_make(input, big), 20000u, NULL, small, sizeof(small), &len) == ERR_IO);
    free(input);
    free(echoed);
}

static void test_filter_is_stopped(void) {
    const uint8_t byte = 1u;
    char out[16];
    size_t len = 0;
    atomic_bool is_cancelled;
    atomic_init(&is_cancelled, true);
    int64_t start = now_ms();
    CHECK(run_shell("exec sleep 30", bytes_make(&byte, 1u), 200u, NULL, out, sizeof(out), &len) == ERR_TIMEOUT);
    CHECK(run_shell("exec sleep 30 >/dev/null <&-", bytes_make(&byte, 1u), 200u, NULL, out, sizeof(out), &len) ==
          ERR_TIMEOUT);
    CHECK(run_shell("exec sleep 30", bytes_make(&byte, 1u), 20000u, &is_cancelled, out, sizeof(out), &len) ==
          ERR_UNAVAILABLE);
    CHECK(now_ms() - start < 10000);
    const char *missing[] = {"clack-no-such-helper-binary", NULL};
    PlatFilterRun run = {.input = bytes_make(&byte, 1u), .out = out, .out_cap = sizeof(out), .timeout_ms = 1000u};
    CHECK(plat_run_filter(missing, &run, &len) != ERR_OK);
    run.input.len = 0;
    CHECK(plat_run_filter(missing, &run, &len) == ERR_INVALID_ARG);
}

static void test_program_lookup(void) {
    char made[CAPTIONS_PATH_BYTES];
    char found[CAPTIONS_PATH_BYTES];
    char tiny[4];
    const char *path = getenv("PATH");
    char *saved = (path != NULL) ? strdup(path) : NULL;
    char search[CAPTIONS_PATH_BYTES];
    write_program("clack-test-program", "exit 0", made, sizeof(made));
    snprintf(search, sizeof(search), "relative::/nonexistent:%s", g_dir);
    CHECK(setenv("PATH", search, 1) == 0);
    CHECK(plat_find_program("clack-test-program", found, sizeof(found)) && strcmp(found, made) == 0);
    CHECK(!plat_find_program("clack-test-program", tiny, sizeof(tiny)));
    CHECK(!plat_find_program("../clack-test-program", found, sizeof(found)) && found[0] == '\0');
    CHECK(chmod(made, 0600) == 0);
    CHECK(!plat_find_program("clack-test-program", found, sizeof(found)));
    if (saved != NULL) {
        CHECK(setenv("PATH", saved, 1) == 0);
        free(saved);
    }
}

static void check_transcript(const char *body, ErrCode want, const char *want_text) {
    char program[CAPTIONS_PATH_BYTES];
    char text[CAPTIONS_LINE_BYTES] = "stale";
    int16_t pcm[1600] = {0};
    write_program("whisper", body, program, sizeof(program));
    CaptionTranscriber transcriber = {.whisper_bin = program, .model_path = "/models/tiny.bin"};
    CHECK(captions_transcribe_pcm_s16(&transcriber, pcm, 1600u, text, sizeof(text)) == want);
    CHECK(strcmp(text, want_text) == 0);
}

static void test_transcript_text(void) {
    check_transcript("cat >/dev/null; printf '\\n Hello team.\\n It works.\\n'", ERR_OK, "Hello team. It works.");
    check_transcript("head -c 4; cat >/dev/null", ERR_OK, "RIFF");
    check_transcript("wc -c | tr -d ' '", ERR_OK, "3244");
    check_transcript("cat >/dev/null; echo \"$2 $3 $4\"", ERR_OK, "/models/tiny.bin -l auto");
    check_transcript("cat >/dev/null; echo ' [BLANK_AUDIO]'", ERR_OK, "");
    check_transcript("cat >/dev/null; echo '(upbeat music)'", ERR_OK, "");
    check_transcript("cat >/dev/null; printf 'bad \\377 bytes'", ERR_OK, "");
    check_transcript("cat >/dev/null; echo text; exit 3", ERR_IO, "");
    char text[CAPTIONS_LINE_BYTES];
    int16_t pcm[1] = {0};
    CaptionTranscriber option = {.whisper_bin = "/bin/cat", .model_path = "--help"};
    CHECK(captions_transcribe_pcm_s16(&option, pcm, 1u, text, sizeof(text)) == ERR_INVALID_ARG);
}

static void speak(CaptionEngine *engine, uint64_t speaker_id, uint32_t frames, int16_t level) {
    int16_t frame[CALL_AUDIO_FRAME_SAMPLES];
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        frame[i] = (i % 160u < 80u) ? level : (int16_t)-level;
    }
    for (uint32_t i = 0; i < frames; i++) {
        caption_engine_push(engine, speaker_id, (level != 0) ? frame : NULL);
    }
}

static bool wait_result(CaptionEngine *engine, CaptionResult *out) {
    for (int64_t end = now_ms() + 10000; now_ms() < end; sleep_ms(5)) {
        if (caption_engine_take(engine, out)) {
            return true;
        }
    }
    return false;
}

static void test_engine_cuts_speech_into_clips(void) {
    char program[CAPTIONS_PATH_BYTES];
    CaptionEngine *engine = NULL;
    CaptionResult result = {0};
    write_program("whisper", "wc -c | tr -d ' '", program, sizeof(program));
    CHECK(caption_engine_create(program, "/models/tiny.bin", &engine) == ERR_OK);
    speak(engine, SPEAKER_A, 3u, 9000);
    speak(engine, SPEAKER_A, 50u, 0);
    speak(engine, SPEAKER_A, 200u, 100);
    speak(engine, SPEAKER_B, 100u, 9000);
    speak(engine, SPEAKER_B, 25u, 0);
    CHECK(wait_result(engine, &result));
    CHECK(result.speaker_id == SPEAKER_B && strcmp(result.text, "80044") == 0);

    speak(engine, SPEAKER_A, 330u, 9000);
    CHECK(wait_result(engine, &result));
    CHECK(result.speaker_id == SPEAKER_A && strcmp(result.text, "192044") == 0);
    caption_engine_end_speaker(engine, SPEAKER_A);
    CHECK(wait_result(engine, &result));
    CHECK(result.speaker_id == SPEAKER_A && strcmp(result.text, "39724") == 0);
    CHECK(!caption_engine_take(engine, &result) && !caption_engine_has_failed(engine));
    caption_engine_destroy(&engine);
    CHECK(engine == NULL);
}

static void test_engine_reports_failure_and_stops(void) {
    char program[CAPTIONS_PATH_BYTES];
    CaptionEngine *engine = NULL;
    write_program("whisper", "exit 3", program, sizeof(program));
    CHECK(caption_engine_create(program, "/models/tiny.bin", &engine) == ERR_OK);
    speak(engine, SPEAKER_A, 50u, 9000);
    caption_engine_end_speaker(engine, SPEAKER_A);
    for (int64_t end = now_ms() + 10000; now_ms() < end && !caption_engine_has_failed(engine);) {
        sleep_ms(5);
    }
    CHECK(caption_engine_has_failed(engine));

    write_program("whisper", "exec sleep 30", program, sizeof(program));
    for (uint32_t i = 0; i < CAPTION_MAX_CLIPS + 4u; i++) {
        speak(engine, SPEAKER_A, 50u, 9000);
        caption_engine_end_speaker(engine, SPEAKER_A);
    }
    for (uint64_t id = 0; id < CAPTION_MAX_SPEAKERS + 4u; id++) {
        speak(engine, 100u + id, 5u, 9000);
    }
    sleep_ms(100);
    int64_t start = now_ms();
    caption_engine_destroy(&engine);
    CHECK(now_ms() - start < 5000);
}

int main(void) {
    char path[CAPTIONS_PATH_BYTES];
    CHECK(mkdtemp(g_dir) != NULL);
    RUN_TEST(test_filter_moves_data_both_ways);
    RUN_TEST(test_filter_is_stopped);
    RUN_TEST(test_program_lookup);
    RUN_TEST(test_transcript_text);
    RUN_TEST(test_engine_cuts_speech_into_clips);
    RUN_TEST(test_engine_reports_failure_and_stops);
    snprintf(path, sizeof(path), "%s/whisper", g_dir);
    unlink(path);
    snprintf(path, sizeof(path), "%s/clack-test-program", g_dir);
    unlink(path);
    CHECK(rmdir(g_dir) == 0);
    return test_finish("captions");
}

#endif
