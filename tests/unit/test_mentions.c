// Part 15 unit tests: @mention / #channel scanning, who a message reaches,
// composer autocomplete queries and fuzzy ranking (ui/mentions.h).

#include <string.h>

#include "core/str.h"
#include "test_util.h"
#include "ui/mentions.h"

static bool span_is(const MentionSpan *span, MentionKind kind, const char *name) {
    return span->kind == kind && str_equals(span->name, str_from_cstr(name));
}

static void test_scan_kinds(void) {
    MentionSpan spans[MENTION_MAX_SPANS];
    StrSlice text = str_from_cstr("hi @ana, see #general and @here. @channel @everyone");
    size_t count = mention_scan(text, spans, MENTION_MAX_SPANS);
    CHECK(count == 5u);
    CHECK(span_is(&spans[0], MENTION_KIND_NAME, "ana"));
    CHECK(spans[0].start == 3u && spans[0].len == 4u);
    CHECK(span_is(&spans[1], MENTION_KIND_CHANNEL_LINK, "general"));
    CHECK(span_is(&spans[2], MENTION_KIND_HERE, "here"));  // Trailing '.' is punctuation.
    CHECK(span_is(&spans[3], MENTION_KIND_CHANNEL, "channel"));
    CHECK(span_is(&spans[4], MENTION_KIND_CHANNEL, "everyone"));
}

static void test_scan_boundaries(void) {
    MentionSpan spans[MENTION_MAX_SPANS];
    // An e-mail address and a lone sigil are not mentions.
    CHECK(mention_scan(str_from_cstr("mail ana@example.com"), spans, MENTION_MAX_SPANS) == 0u);
    CHECK(mention_scan(str_from_cstr("@ alone #"), spans, MENTION_MAX_SPANS) == 0u);
    // Inside `code` nothing counts; after it, it does again.
    size_t count = mention_scan(str_from_cstr("`@bob` then @carol-"), spans, MENTION_MAX_SPANS);
    CHECK(count == 1u);
    CHECK(count == 1u && span_is(&spans[0], MENTION_KIND_NAME, "carol"));
    // Names keep their inner dots, dashes and underscores.
    count = mention_scan(str_from_cstr("(@j.doe_2-x)"), spans, MENTION_MAX_SPANS);
    CHECK(count == 1u && span_is(&spans[0], MENTION_KIND_NAME, "j.doe_2-x"));
    // Over-long names are ignored instead of truncated into someone else's.
    char long_name[64];
    memset(long_name, 'a', sizeof(long_name));
    long_name[0] = '@';
    CHECK(mention_scan(str_make(long_name, sizeof(long_name)), spans, MENTION_MAX_SPANS) == 0u);
    // The output cap is honoured.
    CHECK(mention_scan(str_from_cstr("@a @b @c"), spans, 2u) == 2u);
    CHECK(mention_scan((StrSlice){0}, spans, MENTION_MAX_SPANS) == 0u);
}

static void test_hits_self(void) {
    StrSlice groups[1] = {str_from_cstr("design")};
    MentionSelf self = {
        .self_name = str_from_cstr("ana"),
        .group_names = groups,
        .group_count = 1,
        .is_online = true,
    };
    CHECK(mention_hits_self(str_from_cstr("ping @ana"), &self) == MENTION_HIT_DIRECT);
    CHECK(mention_hits_self(str_from_cstr("ping @anabel"), &self) == MENTION_HIT_NONE);
    CHECK(mention_hits_self(str_from_cstr("@design review"), &self) == MENTION_HIT_GROUP);
    CHECK(mention_hits_self(str_from_cstr("@backend review"), &self) == MENTION_HIT_NONE);
    CHECK(mention_hits_self(str_from_cstr("@channel lunch"), &self) == MENTION_HIT_BROADCAST);
    CHECK(mention_hits_self(str_from_cstr("@here lunch"), &self) == MENTION_HIT_BROADCAST);
    CHECK(mention_hits_self(str_from_cstr("see #ana"), &self) == MENTION_HIT_NONE);  // A channel link.
    CHECK(mention_hits_self(str_from_cstr("`@ana`"), &self) == MENTION_HIT_NONE);
    CHECK(mention_hits_self(str_from_cstr("@ana @design"), &self) == (MENTION_HIT_DIRECT | MENTION_HIT_GROUP));
    // @here only reaches people who are around.
    self.is_online = false;
    CHECK(mention_hits_self(str_from_cstr("@here lunch"), &self) == MENTION_HIT_NONE);
    CHECK(mention_hits_self(str_from_cstr("@everyone lunch"), &self) == MENTION_HIT_BROADCAST);
    CHECK(mention_hits_self(str_from_cstr("@ana"), NULL) == MENTION_HIT_NONE);
}

static void test_query_at(void) {
    char sigil = 0;
    size_t start = 0;
    StrSlice query = {0};
    StrSlice text = str_from_cstr("hey @an");
    CHECK(mention_query_at(text, text.len, &sigil, &start, &query));
    CHECK(sigil == '@' && start == 4u && str_equals(query, str_from_cstr("an")));
    // Just the sigil: an empty query lists everything.
    text = str_from_cstr("go to #");
    CHECK(mention_query_at(text, text.len, &sigil, &start, &query));
    CHECK(sigil == '#' && query.len == 0u);
    // Mid-word sigils and plain words are not queries.
    text = str_from_cstr("a@b");
    CHECK(!mention_query_at(text, text.len, &sigil, &start, &query));
    text = str_from_cstr("plain");
    CHECK(!mention_query_at(text, text.len, &sigil, &start, &query));
    // The cursor need not be at the end.
    text = str_from_cstr("@bo and more");
    CHECK(mention_query_at(text, 3u, &sigil, &start, &query));
    CHECK(start == 0u && str_equals(query, str_from_cstr("bo")));
    CHECK(!mention_query_at(text, text.len + 1u, &sigil, &start, &query));
}

static void test_fuzzy_ranking(void) {
    StrSlice q = str_from_cstr("an");
    int32_t exact = mention_fuzzy_score(q, str_from_cstr("an"));
    int32_t prefix_short = mention_fuzzy_score(q, str_from_cstr("ana"));
    int32_t prefix_long = mention_fuzzy_score(q, str_from_cstr("anabelle"));
    int32_t word_start = mention_fuzzy_score(q, str_from_cstr("a_nobody"));
    int32_t subsequence = mention_fuzzy_score(q, str_from_cstr("bran"));
    CHECK(exact > prefix_short);
    CHECK(prefix_short > prefix_long);
    CHECK(prefix_long > word_start);
    CHECK(word_start > subsequence);
    CHECK(subsequence >= 0);
    CHECK(mention_fuzzy_score(q, str_from_cstr("bob")) == -1);
    CHECK(mention_fuzzy_score(str_from_cstr("AN"), str_from_cstr("ana")) == prefix_short);  // Case-insensitive.
    CHECK(mention_fuzzy_score(str_from_cstr("toolong"), str_from_cstr("too")) == -1);
    CHECK(mention_fuzzy_score((StrSlice){0}, str_from_cstr("zed")) > mention_fuzzy_score((StrSlice){0},
                                                                                       str_from_cstr("zedekiah")));
}

int main(void) {
    RUN_TEST(test_scan_kinds);
    RUN_TEST(test_scan_boundaries);
    RUN_TEST(test_hits_self);
    RUN_TEST(test_query_at);
    RUN_TEST(test_fuzzy_ranking);
    return test_finish("mentions");
}
