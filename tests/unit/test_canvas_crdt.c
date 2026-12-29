#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/model/sync/canvas_crdt.h"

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

    Op from_a = {0};
    Op from_b = {0};
    CHECK(edit(&a, 1, "# Plan\nhello world", &from_a));
    CHECK(edit(&b, 2, "# Big Plan\nhello", &from_b));
    CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    CHECK(same_text(&a, &b));
    CHECK(text_is(&a, "# Big Plan\nhello world"));

    CHECK(edit(&a, 1, "# Big Plan\nhello world A", &from_a));
    CHECK(edit(&b, 2, "# Big Plan\nhello world B", &from_b));
    CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    CHECK(same_text(&a, &b));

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
    CHECK(edit(&a, 7, "caf\xC3\xA9 \xF0\x9F\x98\x80", &op));
    CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);
    CHECK(canvas_apply(&a, bytes_make(op.bytes, op.len)) == ERR_OK);
    CHECK(text_is(&a, "caf\xC3\xA9 \xF0\x9F\x98\x80") && same_text(&a, &b));
    Op del = {0};
    CHECK(edit(&a, 7, "caf", &del));
    CHECK(canvas_apply(&b, bytes_make(del.bytes, del.len)) == ERR_OK);
    CHECK(canvas_apply(&b, bytes_make(del.bytes, del.len)) == ERR_OK);
    CHECK(text_is(&b, "caf"));
    Op none = {0};
    CHECK(!edit(&a, 7, "caf", &none));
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
    CHECK(canvas_apply(&b, bytes_make(second.bytes, second.len)) == ERR_NOT_FOUND);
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
    for (size_t cut = 0; cut < op.len; cut++) {
        CHECK(canvas_apply(&b, bytes_make(op.bytes, cut)) != ERR_OK);
    }
    CHECK(text_is(&b, ""));
    uint8_t copy[OP_CAP];
    memcpy(copy, op.bytes, op.len);
    copy[0] = 2;
    CHECK(canvas_apply(&b, bytes_make(copy, op.len)) == ERR_MALFORMED_PACKET);
    memcpy(copy, op.bytes, op.len);
    copy[op.len - 1u] = 0xFF;
    CHECK(canvas_apply(&b, bytes_make(copy, op.len)) == ERR_MALFORMED_PACKET);
    uint8_t trailing[OP_CAP + 1];
    memcpy(trailing, op.bytes, op.len);
    trailing[op.len] = 0;
    CHECK(canvas_apply(&b, bytes_make(trailing, op.len + 1u)) == ERR_MALFORMED_PACKET);
    CHECK(text_is(&b, ""));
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

static bool toggle_item(CanvasDoc *doc, uint64_t replica, size_t item, Op *out) {
    static char text[TEXT_CAP];
    static CanvasChecklist list;
    size_t len = 0;
    if (canvas_text(doc, text, sizeof(text), &len) != ERR_OK) {
        return false;
    }
    canvas_checklist(str_make(text, len), &list);
    return item < list.count && canvas_toggle_checklist(doc, replica, list.items[item].start, out->bytes,
                                                        sizeof(out->bytes), &out->len) == ERR_OK;
}

static void test_checklist_parsing(void) {
    static CanvasChecklist list;
    canvas_checklist(str_from_cstr("# T\n- [ ] a\n- [X] b\n- [] c\n- [y] d\ntext - [ ] e\n- [x"), &list);
    CHECK(list.count == 2u && list.total == 2u && list.done == 1u);
    CHECK(str_equals(list.items[0].content, str_from_cstr("a")) && !list.items[0].is_checked);
    CHECK(str_equals(list.items[1].content, str_from_cstr("b")) && list.items[1].is_checked);
    canvas_checklist(str_from_cstr("```\n- [ ] code\n```\n- [ ]"), &list);
    CHECK(list.count == 1u && list.items[0].content.len == 0u);
    canvas_checklist(str_from_cstr("- [ ] a\n```\n- [ ] open fence"), &list);
    CHECK(list.count == 1u);
    canvas_checklist(str_make("", 0), &list);
    CHECK(list.total == 0u);

    static char many[(CANVAS_CHECKLIST_MAX_ITEMS + 5u) * 6u];
    for (size_t i = 0; i < CANVAS_CHECKLIST_MAX_ITEMS + 5u; i++) {
        memcpy(&many[i * 6u], "- [x]\n", 6u);
    }
    canvas_checklist(str_make(many, sizeof(many)), &list);
    CHECK(list.count == CANVAS_CHECKLIST_MAX_ITEMS && list.total == CANVAS_CHECKLIST_MAX_ITEMS + 5u);
    CHECK(list.done == list.total);
}

static void test_checklist_toggle(void) {
    CanvasDoc a = {0};
    CHECK(canvas_init(&a) == ERR_OK);
    static Op op;
    CHECK(edit(&a, 1, "caf\xC3\xA9\n- [ ] a\n- [X] b", &op));
    CHECK(toggle_item(&a, 1, 0, &op) && text_is(&a, "caf\xC3\xA9\n- [x] a\n- [X] b"));
    CHECK(toggle_item(&a, 1, 1, &op) && text_is(&a, "caf\xC3\xA9\n- [x] a\n- [ ] b"));
    CHECK(toggle_item(&a, 1, 0, &op) && text_is(&a, "caf\xC3\xA9\n- [ ] a\n- [ ] b"));
    CHECK(canvas_toggle_checklist(&a, 1, 0, op.bytes, sizeof(op.bytes), &op.len) == ERR_INVALID_ARG);
    CHECK(canvas_toggle_checklist(&a, 1, SIZE_MAX, op.bytes, sizeof(op.bytes), &op.len) == ERR_INVALID_ARG);
    CHECK(edit(&a, 1, "x - [ ] a", &op));
    CHECK(canvas_toggle_checklist(&a, 1, 2, op.bytes, sizeof(op.bytes), &op.len) == ERR_INVALID_ARG);
    CHECK(text_is(&a, "x - [ ] a"));
    canvas_free(&a);
}

static void test_concurrent_toggles_stay_a_checklist(void) {
    CanvasDoc a = {0};
    CanvasDoc b = {0};
    CHECK(canvas_init(&a) == ERR_OK && canvas_init(&b) == ERR_OK);
    static Op from_a;
    static Op from_b;
    CHECK(edit(&a, 1, "- [ ] a\n- [ ] b", &from_a));
    CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
    for (uint32_t round = 0; round < 2u; round++) {
        CHECK(toggle_item(&a, 1, 0, &from_a) && toggle_item(&b, 2, 0, &from_b));
        CHECK(canvas_apply(&a, bytes_make(from_b.bytes, from_b.len)) == ERR_OK);
        CHECK(canvas_apply(&b, bytes_make(from_a.bytes, from_a.len)) == ERR_OK);
        CHECK(same_text(&a, &b));
        CHECK(text_is(&a, (round == 0) ? "- [xx] a\n- [ ] b" : "- [  ] a\n- [ ] b"));
        static CanvasChecklist list;
        canvas_checklist(str_from_cstr(g_text), &list);
        CHECK(list.total == 2u && list.done == ((round == 0) ? 1u : 0u));
    }
    CHECK(toggle_item(&a, 1, 0, &from_a) && text_is(&a, "- [x] a\n- [ ] b"));
    canvas_free(&a);
    canvas_free(&b);
}

static void test_text_equals_head_and_tail(void) {
    CanvasDoc a = {0};
    static Op op;
    CHECK(canvas_init(&a) == ERR_OK && edit(&a, 1, "one\ntw\xC3\xB3", &op));
    StrSlice none = str_make("", 0);
    CHECK(canvas_text_equals(&a, str_from_cstr("one\ntw\xC3\xB3"), none));
    CHECK(canvas_text_equals(&a, str_from_cstr("one\n"), str_from_cstr("tw\xC3\xB3")));
    CHECK(!canvas_text_equals(&a, str_from_cstr("one\n"), none));
    CHECK(!canvas_text_equals(&a, str_from_cstr("one\n"), str_from_cstr("tw\xC3\xB2")));
    CHECK(!canvas_text_equals(&a, str_from_cstr("one\ntw\xC3"), str_from_cstr("\xB3")));
    canvas_free(&a);
}

static void test_editor_head(void) {
    CHECK(canvas_editor_head(str_from_cstr("ab\ncd"), 5, 4) == 5u);
    CHECK(canvas_editor_head(str_from_cstr("ab\ncd"), 4, 4) == 3u);
    CHECK(canvas_editor_head(str_from_cstr("abc\xC3\xB3" "d"), 4, 4) == 3u);
}

static void test_full_canvas_refuses_the_whole_edit(void) {
    CanvasDoc a = {0};
    static char text[CANVAS_MAX_ELEMS + 2u];
    static Op op;
    bool has_op = false;
    CHECK(canvas_init(&a) == ERR_OK && edit(&a, 1, "keep", &op));
    memset(text, 'z', CANVAS_MAX_ELEMS);
    CHECK(canvas_make_edit(&a, 1, str_make(text, CANVAS_MAX_ELEMS), op.bytes, sizeof(op.bytes), &op.len, &has_op) ==
          ERR_LIMIT_REACHED);
    CHECK(!has_op && text_is(&a, "keep"));
    canvas_free(&a);
}

int main(void) {
    RUN_TEST(test_two_replicas_converge);
    RUN_TEST(test_apply_is_idempotent);
    RUN_TEST(test_unknown_origin_is_a_gap);
    RUN_TEST(test_hostile_ops_change_nothing);
    RUN_TEST(test_large_edits_split);
    RUN_TEST(test_checklist_parsing);
    RUN_TEST(test_checklist_toggle);
    RUN_TEST(test_concurrent_toggles_stay_a_checklist);
    RUN_TEST(test_text_equals_head_and_tail);
    RUN_TEST(test_editor_head);
    RUN_TEST(test_full_canvas_refuses_the_whole_edit);
    return test_finish("canvas_crdt");
}
