// :shortcode: autocomplete: ranking, custom emotes and when it triggers.

#include <string.h>

#include "core/emoji_data.h"
#include "ui/emoji_search.h"
#include "test_util.h"

static const char *match_name(EmojiMatch m, const StrSlice *custom) {
    static char buf[64];
    StrSlice s = m.is_custom ? custom[m.index] : str_from_cstr(emoji_at(m.index)->name);
    size_t n = s.len < sizeof buf - 1 ? s.len : sizeof buf - 1;
    memcpy(buf, s.ptr, n);
    buf[n] = '\0';
    return buf;
}

static void test_prefix_before_substring(void) {
    StrSlice custom[] = {str_from_cstr("party_parrot"), str_from_cstr("smilecat")};
    EmojiMatch out[64];
    size_t n = emoji_search(str_from_cstr("smile"), custom, 2, out, 64);
    CHECK(n >= 3);
    CHECK(strcmp(match_name(out[0], custom), "smile") == 0 || strncmp(match_name(out[0], custom), "smile", 5) == 0);
    // Every prefix match comes before every substring match.
    bool seen_substring = false;
    bool saw_custom = false;
    for (size_t i = 0; i < n; i++) {
        const char *name = match_name(out[i], custom);
        bool is_prefix = strncmp(name, "smile", 5) == 0;
        CHECK(!(seen_substring && is_prefix));
        seen_substring = seen_substring || !is_prefix;
        saw_custom = saw_custom || out[i].is_custom;
    }
    CHECK(saw_custom);
    // Case-insensitive; caps respected.
    CHECK(emoji_search(str_from_cstr("PARROT"), custom, 2, out, 64) >= 1);
    CHECK(emoji_search(str_from_cstr("e"), custom, 2, out, 3) == 3);
    CHECK(emoji_search(str_from_cstr(""), custom, 2, out, 64) == 0);
    CHECK(emoji_search(str_from_cstr("zzzzzz"), custom, 2, out, 64) == 0);
}

static void test_active_query(void) {
    size_t start = 0;
    StrSlice q = {0};
    StrSlice text = str_from_cstr("hello :smi");
    CHECK(emoji_search_active_query(text, text.len, &start, &q));
    CHECK(start == 6 && str_equals(q, str_from_cstr("smi")));
    text = str_from_cstr(":+1");
    CHECK(emoji_search_active_query(text, text.len, &start, &q) && start == 0);
    text = str_from_cstr("at 10:30");
    CHECK(!emoji_search_active_query(text, text.len, &start, &q));
    text = str_from_cstr("http://x");
    CHECK(!emoji_search_active_query(text, text.len, &start, &q));
    text = str_from_cstr("hi :smile: ok");
    CHECK(!emoji_search_active_query(text, text.len, &start, &q));
    CHECK(!emoji_search_active_query(text, 99, &start, &q));
    // Cursor in the middle of the text.
    text = str_from_cstr(":ta tail");
    CHECK(emoji_search_active_query(text, 3, &start, &q) && str_equals(q, str_from_cstr("ta")));
}

static void test_emote_names(void) {
    CHECK(emote_name_is_valid(str_from_cstr("party_parrot")));
    CHECK(!emote_name_is_valid(str_from_cstr("smile")));  // Standard shortcode.
    CHECK(!emote_name_is_valid(str_from_cstr("Party")));
    CHECK(!emote_name_is_valid(str_from_cstr("")));
    CHECK(!emote_name_is_valid(str_from_cstr("a b")));
}

int main(void) {
    RUN_TEST(test_prefix_before_substring);
    RUN_TEST(test_active_query);
    RUN_TEST(test_emote_names);
    return test_finish("emoji_search");
}
