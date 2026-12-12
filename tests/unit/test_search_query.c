#include <stdio.h>
#include <string.h>

#include "db/db.h"
#include "db/search_query.h"
#include "test_util.h"

typedef struct {
    uint64_t ids[32];
    uint32_t count;
} HitList;

static void collect_hit(const DbMessage *msg, void *userdata) {
    HitList *hits = userdata;
    if (hits->count < 32u) {
        hits->ids[hits->count++] = msg->id;
    }
}

static void test_parser_modifiers(void) {
    SearchQuery q = {0};
    CHECK(search_query_parse(
              str_from_cstr("from:@alice in:#dev after:2026-01-01 before:2026-06-01 "
                            "has:file has:link has:reaction is:pinned \"zero copy\" arena"),
              &q) == ERR_OK);
    CHECK(q.has_from && strcmp(q.from_user, "alice") == 0);
    CHECK(q.has_in && strcmp(q.in_channel, "dev") == 0);
    CHECK(q.has_after && q.after_ms == 1767225600000LL);   // 2026-01-01T00:00:00Z
    CHECK(q.has_before && q.before_ms == 1780272000000LL); // 2026-06-01T00:00:00Z
    CHECK(q.has_file);
    CHECK(q.has_link);
    CHECK(q.has_reaction);
    CHECK(q.is_pinned);
    CHECK(q.has_text);
    CHECK(strcmp(q.fts_expr, "\"zero copy\" \"arena\"*") == 0);

    // Modifier-only query (no text) is valid.
    CHECK(search_query_parse(str_from_cstr("has:file in:#general"), &q) == ERR_OK);
    CHECK(!q.has_text && q.has_file && q.has_in && strcmp(q.in_channel, "general") == 0);

    // Empty / whitespace-only rejected.
    CHECK(search_query_parse(str_from_cstr("   "), &q) == ERR_INVALID_ARG);
    CHECK(search_query_parse(str_from_cstr(""), &q) == ERR_INVALID_ARG);

    // Date validation.
    int64_t ms = 0;
    CHECK(search_parse_date_utc_ms(str_from_cstr("2024-02-29"), &ms));
    CHECK(!search_parse_date_utc_ms(str_from_cstr("2026-02-29"), &ms));
    CHECK(!search_parse_date_utc_ms(str_from_cstr("2026-13-01"), &ms));
    CHECK(!search_parse_date_utc_ms(str_from_cstr("not-a-date"), &ms));
}

static void test_db_structured_search(void) {
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);

    CHECK(db_upsert_user(db, 1, str_from_cstr("alice")) == ERR_OK);
    CHECK(db_upsert_user(db, 2, str_from_cstr("bob")) == ERR_OK);
    CHECK(db_upsert_channel(db, 10, str_from_cstr("dev")) == ERR_OK);
    CHECK(db_upsert_channel(db, 20, str_from_cstr("random")) == ERR_OK);

    int64_t t_jan = 1767312000000LL;  // 2026-01-02
    int64_t t_mar = 1772323200000LL;  // 2026-03-01
    int64_t t_jul = 1782864000000LL;  // 2026-07-01

    bool is_new = false;
    DbMessage m1 = {.id = 101, .channel_id = 10, .author_id = 1,
                    .body = str_from_cstr("Check https://clack.dev for zero copy specs"),
                    .sent_at_ms = t_jan};
    CHECK(db_insert_message(db, &m1, t_jan, &is_new) == ERR_OK);

    DbMessage m2 = {.id = 102, .channel_id = 10, .author_id = 2,
                    .body = str_from_cstr("Attached release report"),
                    .sent_at_ms = t_mar, .has_attachment = true};
    memset(m2.attachment.sha256, 0xAB, ATTACH_SHA256_BYTES);
    m2.attachment.size = 4096;
    m2.attachment.kind = ATTACH_KIND_IMAGE;
    CHECK(attachment_set_name(&m2.attachment, str_from_cstr("chart.png")));
    CHECK(db_insert_message(db, &m2, t_mar, &is_new) == ERR_OK);

    DbMessage m3 = {.id = 103, .channel_id = 20, .author_id = 1,
                    .body = str_from_cstr("zero copy arena allocator rocks"),
                    .sent_at_ms = t_jul};
    CHECK(db_insert_message(db, &m3, t_jul, &is_new) == ERR_OK);

    // Add reaction on m1 and pin on m2.
    CHECK(db_apply_reaction(db, 10, 101, 2, str_from_cstr("thumbsup"), true, 1) == ERR_OK);
    DbPin pin = {.channel_id = 10, .message_id = 102, .pinned_by = 1, .pinned_at_ms = t_mar};
    CHECK(db_set_pin(db, &pin, true) == ERR_OK);

    // Test from:@alice in:#dev has:link has:reaction
    SearchQuery q = {0};
    HitList hits = {0};
    CHECK(search_query_parse(str_from_cstr("from:@alice in:#dev has:link has:reaction"), &q) == ERR_OK);
    CHECK(db_search_messages_structured(db, &q, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 1u && hits.ids[0] == 101u);

    // Test is:pinned has:file
    memset(&hits, 0, sizeof(hits));
    CHECK(search_query_parse(str_from_cstr("is:pinned has:file"), &q) == ERR_OK);
    CHECK(db_search_messages_structured(db, &q, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 1u && hits.ids[0] == 102u);

    // Test quoted exact phrase + date window (before:2026-06-01 excludes m3).
    memset(&hits, 0, sizeof(hits));
    CHECK(search_query_parse(str_from_cstr("\"zero copy\" before:2026-06-01"), &q) == ERR_OK);
    CHECK(db_search_messages_structured(db, &q, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 1u && hits.ids[0] == 101u);

    // Test after:2026-06-01 matches only m3.
    memset(&hits, 0, sizeof(hits));
    CHECK(search_query_parse(str_from_cstr("\"zero copy\" after:2026-06-01"), &q) == ERR_OK);
    CHECK(db_search_messages_structured(db, &q, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 1u && hits.ids[0] == 103u);

    // Test db_list_files with kind filter.
    memset(&hits, 0, sizeof(hits));
    SearchQuery fq = {.file_kind_filter = (int8_t)ATTACH_KIND_IMAGE};
    CHECK(db_list_files(db, &fq, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 1u && hits.ids[0] == 102u);

    memset(&hits, 0, sizeof(hits));
    fq.file_kind_filter = (int8_t)ATTACH_KIND_VIDEO;
    CHECK(db_list_files(db, &fq, 20, collect_hit, &hits) == ERR_OK);
    CHECK(hits.count == 0u);

    db_close(&db);
}

int main(void) {
    test_parser_modifiers();
    test_db_structured_search();
    return test_finish("search_query");
}
