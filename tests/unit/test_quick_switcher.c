#include <string.h>

#include "test_util.h"
#include "ui/quick_switcher.h"

static void test_fuzzy_scoring(void) {
    // Exact match outranks prefix outranks subsequence outranks non-match.
    int32_t s_exact = qs_fuzzy_score(str_from_cstr("dev"), str_from_cstr("dev"));
    int32_t s_prefix = qs_fuzzy_score(str_from_cstr("dev"), str_from_cstr("dev-ops"));
    int32_t s_word = qs_fuzzy_score(str_from_cstr("do"), str_from_cstr("dev-ops"));
    int32_t s_sub = qs_fuzzy_score(str_from_cstr("do"), str_from_cstr("random"));
    int32_t s_miss = qs_fuzzy_score(str_from_cstr("xyz"), str_from_cstr("dev-ops"));

    CHECK(s_exact > s_prefix);
    CHECK(s_prefix > s_word);
    CHECK(s_word > s_sub);
    CHECK(s_sub >= 0);
    CHECK(s_miss == -1);

    // Case-insensitive match.
    CHECK(qs_fuzzy_score(str_from_cstr("THM"), str_from_cstr("Theme")) > 0);
    // Empty query matches with 0.
    CHECK(qs_fuzzy_score(str_from_cstr(""), str_from_cstr("general")) == 0);
}

static void test_command_palette(void) {
    QsResults res = {0};
    qs_add_builtin_commands(&res, str_from_cstr(">thm"), true);
    CHECK(res.count >= 1u);
    CHECK(res.items[0].kind == QS_ITEM_COMMAND);
    CHECK(res.items[0].command_id == QS_CMD_THEME);

    memset(&res, 0, sizeof(res));
    qs_add_builtin_commands(&res, str_from_cstr(">"), true);
    CHECK(res.count >= 8u);
}

static void test_nav_history(void) {
    NavHistory h = {0};
    CHECK(!nav_history_can_back(&h));
    CHECK(!nav_history_can_forward(&h));

    nav_history_push(&h, 10, 0);
    nav_history_push(&h, 10, 0);  // Duplicate ignored.
    CHECK(h.count == 1u);

    nav_history_push(&h, 20, 0);
    nav_history_push(&h, 20, 500);
    CHECK(h.count == 3u);
    CHECK(nav_history_can_back(&h));
    CHECK(!nav_history_can_forward(&h));

    NavEntry e = {0};
    CHECK(nav_history_back(&h, &e) && e.channel_id == 20u && e.thread_parent_id == 0u);
    CHECK(nav_history_back(&h, &e) && e.channel_id == 10u && e.thread_parent_id == 0u);
    CHECK(!nav_history_back(&h, &e));
    CHECK(nav_history_can_forward(&h));

    CHECK(nav_history_forward(&h, &e) && e.channel_id == 20u && e.thread_parent_id == 0u);
    // Branching truncates forward stack.
    nav_history_push(&h, 30, 0);
    CHECK(!nav_history_can_forward(&h));
    CHECK(h.count == 3u);
    CHECK(nav_history_back(&h, &e) && e.channel_id == 20u);
}

int main(void) {
    test_fuzzy_scoring();
    test_command_palette();
    test_nav_history();
    return test_finish("quick_switcher");
}
