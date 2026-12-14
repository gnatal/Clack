#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/calendar.h"
#include "media/call_recorder.h"
#include "media/captions.h"
#include "media/screen_annotate.h"
#include "media/video_blur.h"
#include "platform/plat_fs.h"
#include "test_util.h"

#define CHECK_ERR(expr, want) CHECK((expr) == (want))

static void test_annotation_wire_and_canvas(void) {
    AnnotateStroke s = {0};
    s.sender_id = 10;
    s.stroke_id = 7;
    s.kind = ANNOTATE_FREEHAND;
    s.color_rgba = 0xFF3366FFu;
    s.width_px = 4;
    s.point_count = 3;
    s.points[0] = (AnnotatePoint){1000, 2000};
    s.points[1] = (AnnotatePoint){15000, 25000};
    s.points[2] = (AnnotatePoint){60000, 65000};

    uint8_t wire[ANNOTATE_WIRE_MAX_BYTES];
    size_t len = 0;
    CHECK_ERR(annotate_encode(&s, wire, sizeof(wire), &len), ERR_OK);
    CHECK(len == ANNOTATE_WIRE_HDR_BYTES + 3u * 4u);

    AnnotateStroke dec = {0};
    CHECK_ERR(annotate_decode(bytes_make(wire, len), 10, 1000, &dec), ERR_OK);
    CHECK(dec.sender_id == 10);
    CHECK(dec.stroke_id == 7);
    CHECK(dec.kind == ANNOTATE_FREEHAND);
    CHECK(dec.color_rgba == 0xFF3366FFu);
    CHECK(dec.point_count == 3);
    CHECK(dec.points[2].x == 60000 && dec.points[2].y == 65000);

    // Truncated, trailing, and invalid kind/count must be rejected.
    CHECK_ERR(annotate_decode(bytes_make(wire, len - 1u), 10, 1000, &dec), ERR_MALFORMED_PACKET);
    uint8_t bad[ANNOTATE_WIRE_MAX_BYTES + 4];
    memcpy(bad, wire, len);
    bad[len] = 0;
    CHECK_ERR(annotate_decode(bytes_make(bad, len + 1u), 10, 1000, &dec), ERR_MALFORMED_PACKET);
    bad[0] = 99;
    CHECK_ERR(annotate_decode(bytes_make(bad, len), 10, 1000, &dec), ERR_MALFORMED_PACKET);

    // Canvas apply, fade alpha, prune, and clear.
    AnnotateCanvas canvas;
    annotate_canvas_init(&canvas);
    CHECK_ERR(annotate_canvas_apply(&canvas, &dec, 1000), ERR_OK);
    CHECK(annotate_stroke_alpha(&dec, 1000) == 1.0f);
    CHECK(annotate_stroke_alpha(&dec, 1000 + ANNOTATE_FADE_MS - 100) > 0.0f);
    CHECK(annotate_stroke_alpha(&dec, 1000 + ANNOTATE_FADE_MS) == 0.0f);
    CHECK(annotate_canvas_prune(&canvas, 1000 + ANNOTATE_FADE_MS / 2) == 1u);
    CHECK(annotate_canvas_prune(&canvas, 1000 + ANNOTATE_FADE_MS) == 0u);

    // ANNOTATE_CLEAR clears only that sender's strokes.
    CHECK_ERR(annotate_canvas_apply(&canvas, &dec, 2000), ERR_OK);
    AnnotateStroke arrow = {0};
    arrow.sender_id = 20;
    arrow.stroke_id = 1;
    arrow.kind = ANNOTATE_ARROW;
    arrow.color_rgba = 0x00FF00FFu;
    arrow.width_px = 3;
    arrow.point_count = 2;
    arrow.points[0] = (AnnotatePoint){0, 0};
    arrow.points[1] = (AnnotatePoint){65535, 65535};
    CHECK_ERR(annotate_canvas_apply(&canvas, &arrow, 2000), ERR_OK);
    CHECK(annotate_canvas_prune(&canvas, 2000) == 2u);

    AnnotateStroke clr = {.sender_id = 10, .kind = ANNOTATE_CLEAR, .width_px = 1, .point_count = 0};
    CHECK_ERR(annotate_canvas_apply(&canvas, &clr, 2100), ERR_OK);
    CHECK(annotate_canvas_prune(&canvas, 2100) == 1u);
}

static void test_video_blur_portrait(void) {
    const uint32_t w = 64u, h = 48u;
    size_t y_size = (size_t)w * (size_t)h;
    size_t frame_bytes = y_size * 3u / 2u;
    uint8_t *frame = calloc(1u, frame_bytes);
    uint8_t *scratch = calloc(1u, y_size * 2u);
    CHECK(frame != NULL && scratch != NULL);

    // High-frequency checkerboard across entire Y plane.
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            frame[y * w + x] = ((x + y) & 1u) ? 240u : 20u;
        }
    }
    memset(&frame[y_size], 128, y_size / 2u);

    CHECK_ERR(video_blur_i420(frame, w, h, VIDEO_BLUR_DEFAULT_RADIUS, scratch, y_size * 2u),
              ERR_OK);
    // Corner (0,0) is in the background -> blurred close to average ~130.
    CHECK(frame[0] > 80u && frame[0] < 180u);
    // Center pixel (32, 26) is inside portrait mask -> stays sharp (20 or 240).
    uint8_t center = frame[26u * w + 32u];
    CHECK(center == 20u || center == 240u);

    // Odd dimensions rejected.
    CHECK_ERR(video_blur_i420(frame, 63u, 48u, 4u, scratch, y_size * 2u), ERR_INVALID_ARG);
    free(frame);
    free(scratch);
}

static void test_live_captions(void) {
    CaptionBuffer buf;
    captions_init(&buf);
    buf.enabled = true;
    CHECK_ERR(captions_push(&buf, str_from_cstr("Alice"), str_from_cstr("Hello team"), 1000),
              ERR_OK);
    CHECK(buf.count == 1u);
    // Invalid UTF-8 rejected.
    const char bad_utf8[] = {(char)0xFF, (char)0xFE, '\0'};
    CHECK_ERR(captions_push(&buf, str_from_cstr("Bob"), str_make(bad_utf8, 2), 1100),
              ERR_INVALID_UTF8);
    // Prunes expired lines.
    captions_prune(&buf, 1000 + CAPTIONS_EXPIRE_MS);
    CHECK(buf.count == 0u);
}

static void test_calendar_ics(void) {
    const char *ics =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "SUMMARY:Sprint Standup\\, Engineering\r\n"
        "DTSTART:20261213T160000Z\r\n"
        "DTEND:20261213T163000Z\r\n"
        "DESCRIPTION:Join our huddle at \r\n"
        " https://meet.google.com/abc-defg-hij\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "SUMMARY:Architecture Review\r\n"
        "DTSTART:20261213T150000Z\r\n"
        "DTEND:20261213T154500Z\r\n"
        "LOCATION:clack://hub1/chan42/0\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    CalendarSchedule sched = {0};
    CHECK_ERR(calendar_parse_ics(str_from_cstr(ics), &sched), ERR_OK);
    CHECK(sched.count == 2u);
    // Sorted chronologically: 15:00 comes before 16:00.
    CHECK(strcmp(sched.events[0].summary, "Architecture Review") == 0);
    CHECK(sched.events[0].has_meeting_url);
    CHECK(strcmp(sched.events[0].meeting_url, "clack://hub1/chan42/0") == 0);
    CHECK(strcmp(sched.events[1].summary, "Sprint Standup, Engineering") == 0);
    CHECK(sched.events[1].has_meeting_url);
    CHECK(strcmp(sched.events[1].meeting_url, "https://meet.google.com/abc-defg-hij") == 0);

    // Active meeting check during 15:15 UTC.
    const CalendarEvent *active = calendar_find_active(&sched, sched.events[0].start_unix_s + 900);
    CHECK(active != NULL && strcmp(active->summary, "Architecture Review") == 0);
    CalendarEvent upcoming[4];
    uint32_t up_count = calendar_upcoming(&sched, sched.events[0].end_unix_s + 1, upcoming, 4);
    CHECK(up_count == 1u);
    CHECK(strcmp(upcoming[0].summary, "Sprint Standup, Engineering") == 0);
}

static void test_local_call_recorder(void) {
    char path[256];
    snprintf(path, sizeof(path), "/tmp/clack_test_rec_%u.mkv", (unsigned)rand());
    CallRecorder *rec = NULL;
    CHECK_ERR(call_recorder_open(path, 48000u, 0u, 0u, &rec), ERR_OK);
    int16_t pcm[960];  // 20 ms at 48 kHz.
    memset(pcm, 0, sizeof(pcm));
    for (int i = 0; i < 10; i++) {
        CHECK_ERR(call_recorder_write_audio(rec, pcm, 960u), ERR_OK);
    }
    CHECK(call_recorder_duration_ms(rec) == 200u);
    call_recorder_close(&rec);
    CHECK(rec == NULL);

    PlatStat st = {0};
    CHECK(plat_stat(path, &st) == 0 && st.st_size > 0);
    (void)plat_unlink(path);
}

int main(void) {
    RUN_TEST(test_annotation_wire_and_canvas);
    RUN_TEST(test_video_blur_portrait);
    RUN_TEST(test_live_captions);
    RUN_TEST(test_calendar_ics);
    RUN_TEST(test_local_call_recorder);
    return test_finish("screen_annotate");
}
