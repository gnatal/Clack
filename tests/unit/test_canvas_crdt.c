// Part 16: the canvas RGA converges, is idempotent and refuses hostile ops.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/canvas_crdt.h"

#define OP_CAP CANVAS_MAX_OP_BYTES
#define TEXT_CAP 70000u

typedef struct {
    uint8_t bytes[OP_CAP];
    size_t len;
} Op;

static char g_text[TEXT_CAP];

static bool text_is(const CanvasDoc *doc, const char *expect) {
    size_t len = 0;
    if (canvas_text(doc, g_text, sizeof(g_text), &len) != ERR_OK) {
        return false;
    }
    return len == strlen(expect) && memcmp(g_text, expect, len) == 0;
}

static bool same_text(const CanvasDoc *a, const CanvasDoc *b) {
    static char other[TEXT_CAP];
    size_t len_a = 0;
    size_t len_b = 0;
    if (canvas_text(a, g_text, sizeof(g_text), &len_a) != ERR_OK ||
        canvas_text(b, other, sizeof(other), &len_b) != ERR_OK) {
        return false;
    }
    return len_a == len_b && memcmp(g_text, other, len_a) == 0;
}

// One edit that fits in a single op.
static bool edit(CanvasDoc *doc, uint64_t replica, const char *target, Op *out) {
    bool has_op = false;
    ErrCode err = canvas_make_edit(doc, replica, str_from_cstr(target), out->bytes, sizeof(out->bytes), &out->len,
                                   &has_op);
    return err == ERR_OK && has_op;
}

static void test_two_replicas_converge(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    Op op1 = {0};
    CHECK(edit(&a, 1, "# Plan\nhello", &op1));
    CHECK(canvas_apply(&b, bytes_make(op1.bytes, op1.len)) == ERR_OK);
    CHECK(text_is(&b, "# Plan\nhello"));

    // Concurrent edits at both ends, applied in opposite orders.
    Op from_a = {0};
    Op from_b = {0};
    CHECK(edit(&a, 1, "# Plan\nhello world", &from_a));
    CHECK(edit(&b, 2, "# Big Plan\nhello", &from_b));
    CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    CHECK(same_text(&a, &b));
    CHECK(text_is(&a, "# Big Plan\nhello world"));

    // Concurrent inserts at the same spot: both survive, same order everywhere.
    CHECK(edit(&a, 1, "# Big Plan\nhello world A", &from_a));
    CHECK(edit(&b, 2, "# Big Plan\nhello world B", &from_b));
    CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    CHECK(same_text(&a, &b));

    // A concurrent delete (a drops the first two code points) and insert
    // (b appends at the end).
    static char now[TEXT_CAP];
    static char target[TEXT_CAP];
    size_t len = 0;
    CHECK(canvas_text(&a, now, sizeof(now), &len) == ERR_OK && len > 2u);
    CHECK(edit(&a, 1, now + 2, &from_a));
    int written = snprintf(target, sizeof(target), "%s!", now);
    CHECK(written > 0 && (size_t)written < sizeof(target));
    CHECK(edit(&b, 2, target, &from_b));
    CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    CHECK(same_text(&a, &b));
    snprintf(target, sizeof(target), "%s!", now + 2);
    CHECK(text_is(&a, target));
    canvas_free(&a);
    canvas_free(&b);
}

static void test_apply_is_idempotent(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    Op op = {0};
    CHECK(edit(&a, 7, "caf\xC3\xA9 \xF0\x9F\x98\x80", &op));  // Multi-byte code points.
    CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);  // Our own echo from the hub.
    CHECK(canvas_apply(&a, bytes_make(op.bytes, op.len)) == ERR_OK);
    CHECK(text_is(&a, "caf\xC3\xA9 \xF0\x9F\x98\x80") && same_text(&a, &b));
    Op del = {0};
    CHECK(edit(&a, 7, "caf", &del));
    CHECK(canvas_apply(&b, bytes_make(del.bytes, del.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(del.bytes, del.len)) == ERR_OK);
    CHECK(text_is(&b, "caf"));
    Op none = {0};
    CHECK(!edit(&a, 7, "caf", &none));  // No change: no op.
    canvas_free(&a);
    canvas_free(&b);
}

static void test_unknown_origin_is_a_gap(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    Op first = {0};
    Op second = {0};
    CHECK(edit(&a, 3, "ab", &first));
    CHECK(edit(&a, 3, "abc", &second));
    CHECK(canvas_apply(&b, bytes_make(second.bytes, second.len)) == ERR_NOT_FOUND);  // Origin not seen yet.
    CHECK(text_is(&b, ""));
    CHECK(canvas_apply(&b, bytes_make(first.bytes, first.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(second.bytes, second.len)) == ERR_OK);
    CHECK(text_is(&b, "abc"));
    canvas_free(&a);
    canvas_free(&b);
}

static void test_hostile_ops_change_nothing(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    Op op = {0};
    CHECK(edit(&a, 5, "hello", &op));
    for (size_t cut = 0; cut < op.len; cut++) {  // Every truncation.
        CHECK(canvas_apply(&b, bytes_make(op.bytes, cut)) != ERR_OK);
    }
    CHECK(text_is(&b, ""));
    uint8_t copy[OP_CAP];
    memcpy(copy, op.bytes, op.len);
    copy[0] = 2;  // Unknown version.
    CHECK(canvas_apply(&b, bytes_make(copy, op.len)) == ERR_MALFORMED_PACKET);
    memcpy(copy, op.bytes, op.len);
    copy[op.len - 1u] = 0xFF;  // Invalid UTF-8 in the inserted text.
    CHECK(canvas_apply(&b, bytes_make(copy, op.len)) == ERR_MALFORMED_PACKET);
    uint8_t trailing[OP_CAP + 1];
    memcpy(trailing, op.bytes, op.len);
    trailing[op.len] = 0;
    CHECK(canvas_apply(&b, bytes_make(trailing, op.len + 1u)) == ERR_MALFORMED_PACKET);
    CHECK(text_is(&b, ""));
    // Random bytes never crash and never apply.
    srand(16);
    for (int i = 0; i < 4000; i++) {
        size_t len = (size_t)(rand() % 64);
        for (size_t k = 0; k < len; k++) {
            copy[k] = (uint8_t)rand();
        }
        (void)canvas_apply(&b, bytes_make(copy, len));
    }
    canvas_free(&a);
    canvas_free(&b);
}

// A long paste and a long delete are split into several bounded ops.
static void test_large_edits_split(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    static char big[20001];
    for (size_t i = 0; i < 20000u; i++) {
        big[i] = (char)('a' + (char)(i % 26u));
    }
    big[20000] = '\0';
    static const char *const targets[] = {big, ""};
    for (size_t t = 0; t < 2u; t++) {
        uint32_t ops = 0;
        for (;;) {
            static Op op;
            bool has_op = false;
            CHECK(canvas_make_edit(&a, 9, str_from_cstr(targets[t]), op.bytes, sizeof(op.bytes), &op.len,
                                   &has_op) == ERR_OK);
            if (!has_op || ops > 200u) {
                break;
            }
            CHECK(op.len <= CANVAS_MAX_OP_BYTES);
            CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);
            ops++;
        }
        CHECK(ops > 1u);
        CHECK(text_is(&a, targets[t]) && same_text(&a, &b));
    }
    canvas_free(&a);
    canvas_free(&b);
}

int main(void) {
    RUN_TEST(test_two_replicas_converge);
    RUN_TEST(test_apply_is_idempotent);
    RUN_TEST(test_unknown_origin_is_a_gap);
    RUN_TEST(test_hostile_ops_change_nothing);
    RUN_TEST(test_large_edits_split);
    return test_finish("canvas_crdt");
}
