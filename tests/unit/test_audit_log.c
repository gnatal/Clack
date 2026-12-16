// Part 21: the hash-chained audit log (server/audit_log.c). Tampering is
// simulated the way an attacker with the database file would do it: open
// it with plain SQLite, drop the append-only triggers and edit rows.

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "audit_log.h"
#include "test_util.h"

static char g_db_path[512];

static void make_db_path(void) {
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    static unsigned seq = 0;
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    snprintf(g_db_path, sizeof(g_db_path), "%s/clack-test-audit-%ld-%ld-%u.db", tmp, (long)getpid(),
             (long)ts.tv_nsec, ++seq);
}

static void remove_db(void) {
    char side[600];
    unlink(g_db_path);
    snprintf(side, sizeof(side), "%s-wal", g_db_path);
    unlink(side);
    snprintf(side, sizeof(side), "%s-shm", g_db_path);
    unlink(side);
}

static const char *const DETAILS[] = {"bootstrap", "member->admin", "ban", "quota 50 MiB", "admin->member"};
static const AuditAction ACTIONS[] = {AUDIT_OWNER_BOOTSTRAP, AUDIT_ROLE_CHANGED, AUDIT_USER_DEACTIVATED,
                                      AUDIT_QUOTA_SET, AUDIT_ROLE_CHANGED};

// A fresh log with five entries, closed again so raw SQLite can open the file.
static void write_five_entries(void) {
    make_db_path();
    ServerDb *db = NULL;
    CHECK(sdb_open(g_db_path, &db) == ERR_OK);
    for (size_t i = 0; i < 5; i++) {
        AuditEntry e = {.actor_id = 1, .action = ACTIONS[i], .target_kind = AUDIT_TARGET_USER,
                        .target_id = 2 + i, .detail = str_make(DETAILS[i], strlen(DETAILS[i]))};
        uint64_t id = 0;
        CHECK(audit_append(db, 1700000000000 + (int64_t)i, &e, &id) == ERR_OK);
        CHECK(id == i + 1);
    }
    sdb_close(&db);
    CHECK(db == NULL);
}

static int raw_exec(const char *sql) {
    sqlite3 *raw = NULL;
    int rc = sqlite3_open(g_db_path, &raw);
    if (rc == SQLITE_OK) {
        rc = sqlite3_exec(raw, sql, NULL, NULL, NULL);
    }
    sqlite3_close(raw);
    return rc;
}

static ErrCode verify_file(AuditVerifyReport *report) {
    ServerDb *db = NULL;
    ErrCode err = sdb_open(g_db_path, &db);
    if (err == ERR_OK) {
        err = audit_verify(db, report);
    }
    sdb_close(&db);
    return err;
}

static const char DROP_TRIGGERS[] =
    "DROP TRIGGER audit_logs_no_update; DROP TRIGGER audit_logs_no_delete;";

static void test_intact_chain_verifies(void) {
    write_five_entries();
    AuditVerifyReport report = {0};
    CHECK(verify_file(&report) == ERR_OK);
    CHECK(report.entries == 5);
    CHECK(report.first_bad_id == 0);
    CHECK(report.head_id == 5);
    remove_db();
}

static void test_triggers_refuse_edits(void) {
    write_five_entries();
    CHECK(raw_exec("UPDATE audit_logs SET detail = 'nothing' WHERE id = 2;") != SQLITE_OK);
    CHECK(raw_exec("DELETE FROM audit_logs WHERE id = 5;") != SQLITE_OK);
    AuditVerifyReport report = {0};
    CHECK(verify_file(&report) == ERR_OK);
    CHECK(report.entries == 5);
    remove_db();
}

static void test_edited_entry_detected(void) {
    write_five_entries();
    CHECK(raw_exec(DROP_TRIGGERS) == SQLITE_OK);
    CHECK(raw_exec("UPDATE audit_logs SET detail = 'warn' WHERE id = 3;") == SQLITE_OK);
    AuditVerifyReport report = {0};
    CHECK(verify_file(&report) == ERR_INTEGRITY);
    CHECK(report.first_bad_id == 3);
    CHECK(report.entries == 2);
    remove_db();

    // Changing who did it is caught the same way.
    write_five_entries();
    CHECK(raw_exec(DROP_TRIGGERS) == SQLITE_OK);
    CHECK(raw_exec("UPDATE audit_logs SET actor_id = 9 WHERE id = 1;") == SQLITE_OK);
    CHECK(verify_file(&report) == ERR_INTEGRITY);
    CHECK(report.first_bad_id == 1);
    remove_db();
}

static void test_removed_entries_detected(void) {
    // A hole in the middle.
    write_five_entries();
    CHECK(raw_exec(DROP_TRIGGERS) == SQLITE_OK);
    CHECK(raw_exec("DELETE FROM audit_logs WHERE id = 2;") == SQLITE_OK);
    AuditVerifyReport report = {0};
    CHECK(verify_file(&report) == ERR_INTEGRITY);
    CHECK(report.first_bad_id == 3);
    remove_db();

    // The newest entries cut off: the chain that is left links, the anchor does not.
    write_five_entries();
    CHECK(raw_exec(DROP_TRIGGERS) == SQLITE_OK);
    CHECK(raw_exec("DELETE FROM audit_logs WHERE id >= 4;") == SQLITE_OK);
    CHECK(verify_file(&report) == ERR_INTEGRITY);
    CHECK(report.first_bad_id == 5);
    CHECK(report.entries == 3);
    remove_db();
}

static void test_swapped_hash_detected(void) {
    write_five_entries();
    CHECK(raw_exec(DROP_TRIGGERS) == SQLITE_OK);
    // Copying a valid hash from another row does not help.
    CHECK(raw_exec("UPDATE audit_logs SET hash = (SELECT hash FROM audit_logs WHERE id = 5) WHERE id = 4;") ==
          SQLITE_OK);
    AuditVerifyReport report = {0};
    CHECK(verify_file(&report) == ERR_INTEGRITY);
    CHECK(report.first_bad_id == 4);
    remove_db();
}

static void test_append_continues_chain_after_reopen(void) {
    write_five_entries();
    ServerDb *db = NULL;
    CHECK(sdb_open(g_db_path, &db) == ERR_OK);
    AuditEntry e = {.actor_id = 0, .action = AUDIT_EXPORT, .target_kind = AUDIT_TARGET_WORKSPACE};
    uint64_t id = 0;
    CHECK(audit_append(db, 1700000001000, &e, &id) == ERR_OK);
    CHECK(id == 6);
    AuditVerifyReport report = {0};
    CHECK(audit_verify(db, &report) == ERR_OK);
    CHECK(report.entries == 6 && report.head_id == 6);
    sdb_close(&db);
    remove_db();
}

static void test_details_are_cleaned(void) {
    make_db_path();
    ServerDb *db = NULL;
    CHECK(sdb_open(g_db_path, &db) == ERR_OK);
    AuditEntry bad = {.action = (AuditAction)0};
    CHECK(audit_append(db, 1, &bad, NULL) == ERR_INVALID_ARG);
    bad.action = (AuditAction)(AUDIT_ACTION_MAX + 1);
    CHECK(audit_append(db, 1, &bad, NULL) == ERR_INVALID_ARG);

    // Control characters (a forged second JSONL line) are dropped entirely.
    const char forged[] = "x\n{\"id\":99}";
    AuditEntry e = {.action = AUDIT_USER_WARNED, .detail = str_make(forged, sizeof(forged) - 1)};
    CHECK(audit_append(db, 2, &e, NULL) == ERR_OK);
    // Overlong text is cut at a UTF-8 boundary, never mid-character.
    char longer[400];
    for (size_t i = 0; i + 2 <= sizeof(longer); i += 2) {
        longer[i] = (char)0xC3;      // U+00E9, two bytes.
        longer[i + 1] = (char)0xA9;
    }
    e.detail = str_make(longer, sizeof(longer));
    CHECK(audit_append(db, 3, &e, NULL) == ERR_OK);
    // Quotes are escaped in JSON.
    const char quoted[] = "renamed \"party\"";
    e.detail = str_make(quoted, sizeof(quoted) - 1);
    CHECK(audit_append(db, 4, &e, NULL) == ERR_OK);

    FILE *out = tmpfile();
    CHECK(out != NULL);
    uint64_t count = 0;
    CHECK(audit_write_jsonl(db, out, 0, &count) == ERR_OK);
    CHECK(count == 3);
    rewind(out);
    char line[1024];
    int lines = 0;
    bool saw_escape = false;
    bool saw_empty = false;
    while (fgets(line, sizeof(line), out) != NULL) {
        lines++;
        CHECK(strncmp(line, "{\"id\":", 6) == 0);
        CHECK(strstr(line, "\"action\":\"user_warned\"") != NULL);
        saw_escape = saw_escape || strstr(line, "renamed \\\"party\\\"") != NULL;
        saw_empty = saw_empty || strstr(line, "\"detail\":\"\"") != NULL;
    }
    CHECK(lines == 3);
    CHECK(saw_escape);
    CHECK(saw_empty);
    fclose(out);

    // JSONL after an id skips older entries.
    out = tmpfile();
    CHECK(audit_write_jsonl(db, out, 2, &count) == ERR_OK);
    CHECK(count == 1);
    fclose(out);
    AuditVerifyReport report = {0};
    CHECK(audit_verify(db, &report) == ERR_OK);
    sdb_close(&db);
    remove_db();
}

static void test_names(void) {
    CHECK(strcmp(audit_action_name(AUDIT_AUTHZ_DENIED), "authorization_denied") == 0);
    CHECK(strcmp(audit_action_name(0), "unknown") == 0);
    CHECK(strcmp(audit_action_name(999), "unknown") == 0);
    CHECK(strcmp(audit_target_name(AUDIT_TARGET_CHANNEL), "channel") == 0);
    CHECK(strcmp(audit_target_name(200), "unknown") == 0);
}

int main(void) {
    RUN_TEST(test_intact_chain_verifies);
    RUN_TEST(test_triggers_refuse_edits);
    RUN_TEST(test_edited_entry_detected);
    RUN_TEST(test_removed_entries_detected);
    RUN_TEST(test_swapped_hash_detected);
    RUN_TEST(test_append_continues_chain_after_reopen);
    RUN_TEST(test_details_are_cleaned);
    RUN_TEST(test_names);
    return test_finish("audit_log");
}
