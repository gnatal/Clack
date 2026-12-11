// Part 13: the client's workspace list (ui/workspace.c): the saved file is
// hostile input, no credential is ever written, one entry per (hub
// identity, user id), and clack://invite links.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "test_util.h"
#include "ui/workspace.h"

#define FP_A "0123456789abcdef0123456789abcdef"
#define FP_B "fedcba9876543210fedcba9876543210"

static WorkspaceEntry entry(const char *user, const char *host, uint16_t port, uint64_t uid, const char *fp) {
    WorkspaceEntry e = {0};
    snprintf(e.user_name, sizeof(e.user_name), "%s", user);
    snprintf(e.host, sizeof(e.host), "%s", host);
    e.port = port;
    e.user_id = uid;
    snprintf(e.identity_hex, sizeof(e.identity_hex), "%s", fp);
    return e;
}

static void test_round_trip(void) {
    WorkspaceList list = {0};
    WorkspaceEntry a = entry("alice", "chat.example.org", 7200, 42, FP_A);
    a.use_tls = true;
    snprintf(a.name, sizeof(a.name), "Acme Corp");
    WorkspaceEntry b = entry("alice", "::1", 7300, 0, "");
    uint32_t index = 9;
    CHECK(workspace_list_upsert(&list, &a, &index) == ERR_OK && index == 0);
    CHECK(workspace_list_upsert(&list, &b, &index) == ERR_OK && index == 1);
    char text[WORKSPACE_FILE_MAX_BYTES];
    size_t len = 0;
    CHECK(workspace_list_format(&list, text, sizeof(text), &len) == ERR_OK);
    CHECK(strstr(text, "alice chat.example.org:7200 1 42 " FP_A " Acme Corp\n") != NULL);
    CHECK(strstr(text, "alice [::1]:7300 0 0 - \n") != NULL);
    WorkspaceList back = {0};
    CHECK(workspace_list_parse(str_make(text, len), &back));
    CHECK(back.count == 2 && back.entries[0].use_tls && strcmp(back.entries[0].name, "Acme Corp") == 0);
    CHECK(strcmp(back.entries[1].host, "::1") == 0 && back.entries[1].identity_hex[0] == '\0');

    // Through the file system (atomic save).
    char dir[] = "/tmp/clack-ws-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", dir, WORKSPACE_FILE_NAME);
    CHECK(workspace_list_load(path, &back) == ERR_NOT_FOUND);
    CHECK(workspace_list_save(path, &list) == ERR_OK);
    CHECK(workspace_list_load(path, &back) == ERR_OK && back.count == 2);
    unlink(path);
    rmdir(dir);
}

static void test_hostile_file(void) {
    WorkspaceList list = {0};
    const char *bad[] = {
        "",
        "clack-workspaces v2\n",
        "clack-workspaces v1\nalice h:1 0 0\n",                         // Too few fields.
        "clack-workspaces v1\n../x h:1 0 0 - \n",                       // Bad user.
        "clack-workspaces v1\nalice h/x:1 0 0 - \n",                     // Bad host.
        "clack-workspaces v1\nalice ::1:1 0 0 - \n",                     // Unbracketed v6.
        "clack-workspaces v1\nalice h:1 2 0 - \n",                       // TLS flag.
        "clack-workspaces v1\nalice h:1 0 -5 - \n",                      // User id.
        "clack-workspaces v1\nalice h:1 0 99999999999999999999 - \n",    // Overflow.
        "clack-workspaces v1\nalice h:1 0 0 0123 \n",                    // Short identity.
        "clack-workspaces v1\nalice h:1 0 0 " FP_A "X \n",               // Long identity.
        "clack-workspaces v1\nalice h:1 0 0 - a\x01b\n",                 // Control char in name.
        "clack-workspaces v1\nalice h:1 0 0 - \nalice h:1 0 0 - \n",     // Duplicate endpoint.
        "clack-workspaces v1\nalice h:1 0 7 " FP_A " \nbob h:2 0 7 " FP_A " \n",  // Same identity twice.
        "clack-workspaces v1\nalice h:1 0 0 - \xff\n",                   // Invalid UTF-8.
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        bool accepted = workspace_list_parse(str_from_cstr(bad[i]), &list);
        if (accepted) {
            fprintf(stderr, "    accepted case %zu\n", i);
        }
        CHECK(!accepted);
    }
    // More than WORKSPACE_MAX entries.
    char text[WORKSPACE_FILE_MAX_BYTES];
    size_t used = (size_t)snprintf(text, sizeof(text), "%s\n", WORKSPACE_FILE_MAGIC);
    for (uint32_t i = 0; i <= WORKSPACE_MAX; i++) {
        used += (size_t)snprintf(text + used, sizeof(text) - used, "u%u h:%u 0 0 - \n", i, i + 1u);
    }
    CHECK(!workspace_list_parse(str_make(text, used), &list));
}

static void test_identity_partitioning(void) {
    WorkspaceList list = {0};
    WorkspaceEntry a = entry("alice", "a.example", 7200, 42, FP_A);
    CHECK(workspace_list_upsert(&list, &a, NULL) == ERR_OK);
    // The same account on the same hub, reached through another address.
    WorkspaceEntry alias = entry("alice", "10.0.0.5", 7200, 42, FP_A);
    CHECK(workspace_list_upsert(&list, &alias, NULL) == ERR_ALREADY_EXISTS);
    // Same user id on a different hub is a different workspace.
    WorkspaceEntry other_hub = entry("alice", "b.example", 7200, 42, FP_B);
    CHECK(workspace_list_upsert(&list, &other_hub, NULL) == ERR_OK);
    // Another user on the first hub too.
    WorkspaceEntry bob = entry("bob", "a.example", 7200, 43, FP_A);
    CHECK(workspace_list_upsert(&list, &bob, NULL) == ERR_OK);
    CHECK(list.count == 3);
    CHECK(workspace_list_find_identity(&list, FP_B, 42) == 1);
    CHECK(workspace_list_find_identity(&list, FP_A, 99) == -1);
    // Updating an entry in place keeps its slot.
    snprintf(a.name, sizeof(a.name), "Renamed");
    uint32_t index = 9;
    CHECK(workspace_list_upsert(&list, &a, &index) == ERR_OK && index == 0 && list.count == 3);
    workspace_list_remove(&list, 0);
    CHECK(list.count == 2 && strcmp(list.entries[0].host, "b.example") == 0);
    // A full list refuses more.
    for (uint32_t i = 0; list.count < WORKSPACE_MAX; i++) {
        char host[16];
        snprintf(host, sizeof(host), "h%u", i);
        WorkspaceEntry e = entry("carol", host, 1, 0, "");
        CHECK(workspace_list_upsert(&list, &e, NULL) == ERR_OK);
    }
    WorkspaceEntry extra = entry("dave", "x", 1, 0, "");
    CHECK(workspace_list_upsert(&list, &extra, NULL) == ERR_LIMIT_REACHED);
}

static void test_fingerprint_and_initials(void) {
    char hex[WORKSPACE_IDENTITY_HEX + 1];
    CHECK(workspace_identity_from_fingerprint("0123 4567 89AB CDEF 0123 4567 89ab cdef", hex));
    CHECK(strcmp(hex, FP_A) == 0);
    CHECK(!workspace_identity_from_fingerprint("0123 4567", hex));
    CHECK(!workspace_identity_from_fingerprint("zzzz 4567 89AB CDEF 0123 4567 89ab cdef", hex));
    char initials[8];
    workspace_initials("Acme Corp", "x", initials);
    CHECK(strcmp(initials, "AC") == 0);
    workspace_initials("", "chat.example.org", initials);
    CHECK(strcmp(initials, "CE") == 0);
    workspace_initials("", "::1", initials);
    CHECK(strcmp(initials, "1") == 0);
    workspace_initials(NULL, NULL, initials);
    CHECK(strcmp(initials, "?") == 0);
}

static void test_invite_links(void) {
    WorkspaceInvite inv = {0};
    CHECK(workspace_invite_link_parse(str_from_cstr("clack://invite/chat.example.org:7200/abcde-fghjk-mnpqr-stvwx"),
                                      &inv));
    CHECK(strcmp(inv.host, "chat.example.org") == 0 && inv.port == 7200 && !inv.use_tls);
    CHECK(memcmp(inv.code, "ABCDEFGHJKMNPQRSTVWX", RESET_CODE_CHARS) == 0);
    CHECK(workspace_invite_link_parse(str_from_cstr("clack://invite/[::1]:7300/ABCDEFGHJKMNPQRSTVWX?tls=1"),
                                      &inv));
    CHECK(strcmp(inv.host, "::1") == 0 && inv.port == 7300 && inv.use_tls);
    char link[WORKSPACE_INVITE_LINK_MAX_BYTES];
    CHECK(workspace_invite_link_format(&inv, link, sizeof(link)) == ERR_OK);
    CHECK(strcmp(link, "clack://invite/[::1]:7300/ABCDE-FGHJK-MNPQR-STVWX?tls=1") == 0);

    const char *bad[] = {
        "https://invite/h:1/ABCDEFGHJKMNPQRSTVWX",
        "clack://invite/h:1",
        "clack://invite/h/ABCDEFGHJKMNPQRSTVWX",
        "clack://invite/h:1/ABCDEFGHJK",
        "clack://invite/h:1/ABCDEFGHJKMNPQRSTVWX?tls=yes",
        "clack://invite/h:1/ABCDEFGHJKMNPQRSTVWX?x=1",
        "clack://invite/::1:7300/ABCDEFGHJKMNPQRSTVWX",
        "clack://invite/a/b:1/ABCDEFGHJKMNPQRSTVWX",
        "clack://invite/h:1/ABCDEFGHJKMNPQRSTVWX/../../x",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!workspace_invite_link_parse(str_from_cstr(bad[i]), &inv));
    }
    char huge[WORKSPACE_INVITE_LINK_MAX_BYTES + 16];
    memset(huge, 'a', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    memcpy(huge, WORKSPACE_INVITE_PREFIX, strlen(WORKSPACE_INVITE_PREFIX));
    CHECK(!workspace_invite_link_parse(str_from_cstr(huge), &inv));
}

static void test_isolated_paths(void) {
    // Two workspaces never share a database (nor its "-media" cache next to it).
    AccountRef a = {.port = 7200};
    AccountRef b = {.port = 7300};
    snprintf(a.user_name, sizeof(a.user_name), "alice");
    snprintf(b.user_name, sizeof(b.user_name), "alice");
    snprintf(a.host, sizeof(a.host), "127.0.0.1");
    snprintf(b.host, sizeof(b.host), "::1");
    char pa[256];
    char pb[256];
    CHECK(account_db_path("/d/", &a, pa, sizeof(pa)) == ERR_OK);
    CHECK(account_db_path("/d/", &b, pb, sizeof(pb)) == ERR_OK);
    CHECK(strcmp(pa, pb) != 0);
}

int main(void) {
    RUN_TEST(test_round_trip);
    RUN_TEST(test_hostile_file);
    RUN_TEST(test_identity_partitioning);
    RUN_TEST(test_fingerprint_and_initials);
    RUN_TEST(test_invite_links);
    RUN_TEST(test_isolated_paths);
    return test_finish("workspace_manager");
}
