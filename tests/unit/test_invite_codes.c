// Part 13: invite codes. Storage (hash only, atomic use counting, expiry,
// revocation), the operator tools (safe while a hub has the database open),
// and their wire format (REGISTER's invite, INVITE_LINK packets).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "hub.h"
#include "net/protocol.h"
#include "server_db.h"
#include "test_util.h"

#define NOW_MS 1700000000000ll

static void hash_code(const char *code, uint8_t out[SDB_INVITE_HASH_BYTES]) {
    auth_invite_code_hash(str_make(code, RESET_CODE_CHARS), out);
}

static void test_hash_is_keyed_and_not_the_code(void) {
    char code[RESET_CODE_CHARS + 1];
    auth_reset_code_generate(code);
    CHECK(reset_code_is_valid(str_make(code, RESET_CODE_CHARS)));
    uint8_t a[SDB_INVITE_HASH_BYTES];
    uint8_t b[SDB_INVITE_HASH_BYTES];
    hash_code(code, a);
    hash_code(code, b);
    CHECK(memcmp(a, b, sizeof(a)) == 0);  // Deterministic: looked up by hash.
    uint8_t reset[AUTH_SECRET_HASH_BYTES];
    auth_reset_code_hash(str_make(code, RESET_CODE_CHARS), reset);
    CHECK(memcmp(a, reset, sizeof(a)) != 0);  // Domain-separated from reset codes.
    CHECK(memcmp(a, code, RESET_CODE_CHARS) != 0);
}

static void test_use_counting(void) {
    ServerDb *db = NULL;
    CHECK(sdb_open(":memory:", &db) == ERR_OK);
    uint8_t hash[SDB_INVITE_HASH_BYTES];
    hash_code("ABCDEFGHJKMNPQRSTVWX", hash);
    uint64_t id = 0;
    CHECK(sdb_insert_invite(db, hash, 0, NOW_MS, 0, 2, &id) == ERR_OK && id != 0);
    bool ok = false;
    CHECK(sdb_redeem_invite(db, hash, 0, NOW_MS, &ok) == ERR_OK && ok);
    CHECK(sdb_redeem_invite(db, hash, 0, NOW_MS, &ok) == ERR_OK && ok);
    CHECK(sdb_redeem_invite(db, hash, 0, NOW_MS, &ok) == ERR_OK && !ok);  // Max uses reached.
    bool found = false;
    SdbInvite inv = {0};
    CHECK(sdb_find_invite(db, hash, &found, &inv) == ERR_OK && found && inv.uses_count == 2);
    CHECK(!sdb_invite_is_usable(&inv, NOW_MS));

    // Unlimited (0) never runs out.
    uint8_t unlimited[SDB_INVITE_HASH_BYTES];
    hash_code("BBBBBCCCCCDDDDDEEEEE", unlimited);
    CHECK(sdb_insert_invite(db, unlimited, 0, NOW_MS, 0, 0, &id) == ERR_OK);
    for (int i = 0; i < 25; i++) {
        CHECK(sdb_redeem_invite(db, unlimited, 0, NOW_MS, &ok) == ERR_OK && ok);
    }
    // Unknown codes are simply not found.
    uint8_t unknown[SDB_INVITE_HASH_BYTES];
    hash_code("ZZZZZZZZZZZZZZZZZZZZ", unknown);
    CHECK(sdb_find_invite(db, unknown, &found, &inv) == ERR_OK && !found);
    CHECK(sdb_redeem_invite(db, unknown, 0, NOW_MS, &ok) == ERR_OK && !ok);
    sdb_close(&db);
}

static void test_expiry_and_revocation(void) {
    ServerDb *db = NULL;
    CHECK(sdb_open(":memory:", &db) == ERR_OK);
    uint8_t day[SDB_INVITE_HASH_BYTES];
    hash_code("CCCCCDDDDDEEEEEFFFFF", day);
    uint64_t id = 0;
    int64_t expires = NOW_MS + 24ll * 3600ll * 1000ll;
    CHECK(sdb_insert_invite(db, day, 7, NOW_MS, expires, 10, &id) == ERR_OK);
    bool ok = false;
    CHECK(sdb_redeem_invite(db, day, 0, expires + 1, &ok) == ERR_OK && !ok);  // Expired.
    CHECK(sdb_redeem_invite(db, day, 0, expires - 1, &ok) == ERR_OK && ok);

    // Only its creator (or the operator, creator 0) may revoke it.
    bool found = false;
    CHECK(sdb_revoke_invite(db, id, 8, &found) == ERR_OK && !found);
    CHECK(sdb_revoke_invite(db, id, 7, &found) == ERR_OK && found);
    CHECK(sdb_redeem_invite(db, day, 0, NOW_MS, &ok) == ERR_OK && !ok);  // Revoked.
    SdbInvite inv = {0};
    CHECK(sdb_find_invite(db, day, &found, &inv) == ERR_OK && found && inv.is_revoked);
    sdb_close(&db);
}

typedef struct {
    uint32_t count;
    uint32_t usable;
    uint32_t revoked;
} ListTally;

static void tally_invite(const HubInviteInfo *inv, void *userdata) {
    ListTally *t = userdata;
    t->count++;
    t->usable += inv->is_usable ? 1u : 0u;
    t->revoked += inv->is_revoked ? 1u : 0u;
}

static void test_operator_tools(void) {
    char dir[] = "/tmp/clack-invites-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char db_path[128];
    snprintf(db_path, sizeof(db_path), "%s/server.db", dir);
    // A "running hub" holds the database open meanwhile.
    ServerDb *live = NULL;
    CHECK(sdb_open(db_path, &live) == ERR_OK);

    char code[PROTO_INVITE_CODE_CHARS + 1];
    uint64_t id = 0;
    CHECK(hub_create_invite(db_path, 86400000ull, 1, code, &id) == ERR_OK && id != 0);
    CHECK(reset_code_is_valid(str_make(code, RESET_CODE_CHARS)));
    char second[PROTO_INVITE_CODE_CHARS + 1];
    CHECK(hub_create_invite(db_path, 0, 0, second, &id) == ERR_OK);
    CHECK(memcmp(code, second, RESET_CODE_CHARS) != 0);  // Fresh randomness each time.
    CHECK(hub_create_invite(db_path, PROTO_MAX_INVITE_TTL_MS + 1u, 1, second, &id) == ERR_INVALID_ARG);
    CHECK(hub_create_invite(db_path, 0, PROTO_MAX_INVITE_USES + 1u, second, &id) == ERR_INVALID_ARG);

    // The code is never stored: only its hash is in the file.
    FILE *f = fopen(db_path, "rb");
    CHECK(f != NULL);
    if (f != NULL) {
        static char contents[1 << 20];
        size_t n = fread(contents, 1, sizeof(contents), f);
        fclose(f);
        bool has_code = false;
        for (size_t i = 0; i + RESET_CODE_CHARS <= n; i++) {
            has_code = has_code || memcmp(contents + i, code, RESET_CODE_CHARS) == 0;
        }
        CHECK(!has_code);
    }

    // Revoke as typed by a person: lower case, dashes, spaces.
    char typed[64];
    snprintf(typed, sizeof(typed), " %.5s-%.5s-%.5s-%.5s ", code, code + 5, code + 10, code + 15);
    for (size_t i = 0; typed[i] != '\0'; i++) {
        if (typed[i] >= 'A' && typed[i] <= 'Z') {
            typed[i] = (char)(typed[i] - 'A' + 'a');
        }
    }
    CHECK(hub_revoke_invite(db_path, str_from_cstr(typed)) == ERR_OK);
    CHECK(hub_revoke_invite(db_path, str_from_cstr("AAAAA-AAAAA-AAAAA-AAAAA")) == ERR_NOT_FOUND);
    CHECK(hub_revoke_invite(db_path, str_from_cstr("not a code")) == ERR_INVALID_ARG);

    ListTally t = {0};
    CHECK(hub_list_invites(db_path, tally_invite, &t) == ERR_OK);
    CHECK(t.count == 2 && t.revoked == 1 && t.usable == 1);

    // The live connection sees the revocation at once.
    uint8_t hash[SDB_INVITE_HASH_BYTES];
    hash_code(code, hash);
    bool ok = true;
    CHECK(sdb_redeem_invite(live, hash, 0, NOW_MS, &ok) == ERR_OK && !ok);
    sdb_close(&live);
    char path[160];
    const char *suffixes[] = {"", "-wal", "-shm"};
    for (size_t i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s%s", db_path, suffixes[i]);
        unlink(path);
    }
    rmdir(dir);
}

static void test_wire_format(void) {
    Packet reg = {0};
    reg.type = PACKET_AUTH;
    reg.data.auth.name = str_from_cstr("alice");
    reg.data.auth.purpose = PROTO_AUTH_CHAT;
    reg.data.auth.method = PROTO_AUTH_REGISTER;
    reg.data.auth.password = str_from_cstr("correct horse battery");
    reg.data.auth.has_invite = true;
    memcpy(reg.data.auth.invite_code, "ABCDEFGHJKMNPQRSTVWX", RESET_CODE_CHARS);
    uint8_t buf[1024];
    size_t len = 0;
    CHECK(proto_packet_encode(&reg, buf, sizeof(buf), &len) == ERR_OK);
    Packet back = {0};
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &back) == ERR_OK);
    CHECK(back.data.auth.has_invite && memcmp(back.data.auth.invite_code, "ABCDEFGHJKMNPQRSTVWX", 20) == 0);

    // A code outside the alphabet ('I', 'L', 'O', 'U') is refused on decode.
    size_t at = 0;
    for (size_t i = 0; i + RESET_CODE_CHARS <= len; i++) {
        if (memcmp(buf + i, "ABCDEFGHJKMNPQRSTVWX", RESET_CODE_CHARS) == 0) {
            at = i;
        }
    }
    CHECK(at != 0);
    buf[at] = 'U';
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &back) != ERR_OK);

    // Create limits are checked before anything is sent.
    Packet create = {0};
    create.type = PACKET_INVITE_LINK_CREATE;
    create.data.invite_link_create.expires_in_ms = PROTO_MAX_INVITE_TTL_MS + 1u;
    CHECK(proto_packet_encode(&create, buf, sizeof(buf), &len) != ERR_OK);
    create.data.invite_link_create.expires_in_ms = 86400000u;
    create.data.invite_link_create.max_uses = 10;
    CHECK(proto_packet_encode(&create, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_SERVER, &back) == ERR_OK);
    CHECK(back.type == PACKET_INVITE_LINK_CREATE && back.data.invite_link_create.max_uses == 10);

    // INVITE_LINK carries the code only when has_code is set.
    Packet link = {0};
    link.type = PACKET_INVITE_LINK;
    link.data.invite_link.invite_id = 3;
    link.data.invite_link.max_uses = 1;
    CHECK(proto_packet_encode(&link, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(proto_packet_decode(bytes_make(buf, len), PROTO_DIR_TO_CLIENT, &back) == ERR_OK);
    CHECK(!back.data.invite_link.has_code && back.data.invite_link.invite_id == 3);
    // Truncations of every length are rejected, never over-read.
    for (size_t cut = 0; cut < len; cut++) {
        CHECK(proto_packet_decode(bytes_make(buf, cut), PROTO_DIR_TO_CLIENT, &back) != ERR_OK);
    }
    // Errors map both ways.
    CHECK(proto_error_to_err(PROTO_ERR_INVALID_INVITE) == ERR_INVALID_INVITE);
    CHECK(proto_error_from_err(ERR_REGISTRATION_CLOSED) == PROTO_ERR_REGISTRATION_CLOSED);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_hash_is_keyed_and_not_the_code);
    RUN_TEST(test_use_counting);
    RUN_TEST(test_expiry_and_revocation);
    RUN_TEST(test_operator_tools);
    RUN_TEST(test_wire_format);
    return test_finish("invite_codes");
}
