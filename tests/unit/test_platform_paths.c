// Part 17: the platform layer's pure rules (per-user directories, UTC
// offsets, clack:// registration strings) for every OS, plus a file-system
// round trip through plat_fs on whichever OS runs the test.

#include <string.h>
#include <time.h>

#include "crypto/crypto.h"
#include "platform/plat_fs.h"
#include "platform/plat_paths.h"
#include "platform/plat_time.h"
#include "platform/plat_url_scheme.h"
#include "test_util.h"

static bool resolves_to(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char *app, const char *expected) {
    char out[PLAT_PATH_MAX_BYTES];
    if (plat_resolve_dir(os, kind, env, app, out, sizeof(out)) != ERR_OK) {
        return false;
    }
    if (strcmp(out, expected) != 0) {
        fprintf(stderr, "    got '%s', want '%s'\n", out, expected);
        return false;
    }
    return true;
}

// snprintf result check: a cut-short path would point somewhere else.
static bool test_fits(int written, size_t cap) {
    return written > 0 && (size_t)written < cap;
}

static void test_linux_dirs(void) {
    PlatEnv env = {.home = "/home/ana"};
    CHECK(resolves_to(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, "clack/clack", "/home/ana/.local/share/clack/clack/"));
    CHECK(resolves_to(PLAT_OS_LINUX, PLAT_DIR_CONFIG, &env, "clack", "/home/ana/.config/clack/"));
    env.xdg_data_home = "/data/ana/";
    env.xdg_config_home = "/cfg";
    CHECK(resolves_to(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, "clack/clack", "/data/ana/clack/clack/"));
    CHECK(resolves_to(PLAT_OS_LINUX, PLAT_DIR_CONFIG, &env, "clack", "/cfg/clack/"));
    // The XDG spec: relative values are invalid and must be ignored.
    env.xdg_data_home = "relative/share";
    CHECK(resolves_to(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, "clack", "/home/ana/.local/share/clack/"));
    PlatEnv empty = {.home = "", .xdg_data_home = ""};
    char out[64];
    CHECK(plat_resolve_dir(PLAT_OS_LINUX, PLAT_DIR_DATA, &empty, "clack", out, sizeof(out)) == ERR_NOT_FOUND);
    PlatEnv relative_home = {.home = "home/ana"};
    CHECK(plat_resolve_dir(PLAT_OS_LINUX, PLAT_DIR_DATA, &relative_home, "clack", out, sizeof(out)) ==
          ERR_NOT_FOUND);
}

static void test_macos_and_windows_dirs(void) {
    PlatEnv mac = {.home = "/Users/ana", .appdata = "C:\\ignored"};
    CHECK(resolves_to(PLAT_OS_MACOS, PLAT_DIR_DATA, &mac, "clack/clack",
                      "/Users/ana/Library/Application Support/clack/clack/"));
    CHECK(resolves_to(PLAT_OS_MACOS, PLAT_DIR_CONFIG, &mac, "clack", "/Users/ana/Library/Application Support/clack/"));
    PlatEnv win = {.home = "/ignored", .appdata = "C:\\Users\\Ana\\AppData\\Roaming"};
    CHECK(resolves_to(PLAT_OS_WINDOWS, PLAT_DIR_DATA, &win, "clack/clack",
                      "C:\\Users\\Ana\\AppData\\Roaming\\clack\\clack\\"));
    PlatEnv unc = {.appdata = "\\\\srv\\home\\ana\\Roaming\\"};
    CHECK(resolves_to(PLAT_OS_WINDOWS, PLAT_DIR_CONFIG, &unc, "clack", "\\\\srv\\home\\ana\\Roaming\\clack\\"));
    PlatEnv no_drive = {.appdata = "Users\\Ana"};
    char out[64];
    CHECK(plat_resolve_dir(PLAT_OS_WINDOWS, PLAT_DIR_DATA, &no_drive, "clack", out, sizeof(out)) == ERR_NOT_FOUND);
}

static void test_app_names_cannot_escape(void) {
    PlatEnv env = {.home = "/home/ana"};
    char out[PLAT_PATH_MAX_BYTES];
    const char *bad[] = {"", "/clack", "clack/", "../clack", "clack/../../x", "./clack", "a//b", "C:x", "a\\b"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(plat_resolve_dir(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, bad[i], out, sizeof(out)) == ERR_INVALID_ARG);
    }
    char tiny[16];
    CHECK(plat_resolve_dir(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, "clack", tiny, sizeof(tiny)) == ERR_BUFFER_TOO_SMALL);
    CHECK(tiny[0] == '\0');
}

static struct tm make_tm(int year, int yday, int hour, int min) {
    struct tm t = {0};
    t.tm_year = year - 1900;
    t.tm_yday = yday;
    t.tm_hour = hour;
    t.tm_min = min;
    return t;
}

static void test_utc_offset(void) {
    struct tm utc = make_tm(2026, 100, 12, 0);
    struct tm local = make_tm(2026, 100, 9, 0);
    CHECK(plat_tm_offset_seconds(&local, &utc) == -3 * 3600);
    local = make_tm(2026, 100, 17, 30);  // UTC+5:30
    CHECK(plat_tm_offset_seconds(&local, &utc) == 5 * 3600 + 1800);
    // Across midnight and across the new year.
    utc = make_tm(2026, 0, 1, 0);
    local = make_tm(2025, 364, 22, 0);
    CHECK(plat_tm_offset_seconds(&local, &utc) == -3 * 3600);
    utc = make_tm(2025, 364, 23, 0);
    local = make_tm(2026, 0, 12, 45);  // UTC+13:45 (Chatham daylight time)
    CHECK(plat_tm_offset_seconds(&local, &utc) == 13 * 3600 + 45 * 60);
    int32_t now_offset = plat_utc_offset_seconds(time(NULL));
    CHECK(now_offset >= -14 * 3600 && now_offset <= 14 * 3600);
}

static void test_url_handler_strings(void) {
    char out[512];
    CHECK(plat_desktop_exec_line("/opt/Clack/clack", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "\"/opt/Clack/clack\" --url-handler %u") == 0);
    // Space, quote, backtick, dollar, backslash and percent, escaped per the
    // desktop-entry spec (quoting rule, then the string escape).
    CHECK(plat_desktop_exec_line("/home/a b/\"`$\\%x", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "\"/home/a b/\\\\\"\\\\`\\\\$\\\\\\\\%%x\" --url-handler %u") == 0);
    CHECK(plat_desktop_exec_line("/bad\npath", out, sizeof(out)) == ERR_INVALID_ARG);
    CHECK(plat_desktop_exec_line("relative/clack", out, sizeof(out)) == ERR_INVALID_ARG);
    char tiny[8];
    CHECK(plat_desktop_exec_line("/opt/clack", tiny, sizeof(tiny)) == ERR_BUFFER_TOO_SMALL);

    CHECK(plat_windows_url_command("C:\\Program Files\\Clack\\clack.exe", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, "\"C:\\Program Files\\Clack\\clack.exe\" --url-handler \"%1\"") == 0);
    CHECK(plat_windows_url_command("C:\\a\"b.exe", out, sizeof(out)) == ERR_INVALID_ARG);
}

// open / write / pread / pwrite / rename-over / list / map / unlink: the
// same calls the hub's segment log and blob store make.
static void test_file_round_trip(const char *base) {
    char parent[PLAT_PATH_MAX_BYTES];
    char dir[PLAT_PATH_MAX_BYTES];
    uint8_t rnd[4];
    crypto_random_bytes(rnd, sizeof(rnd));
    CHECK(test_fits(snprintf(parent, sizeof(parent), "%s/plat-%02x%02x%02x%02x", base, rnd[0], rnd[1], rnd[2], rnd[3]), sizeof(parent)));
    CHECK(test_fits(snprintf(dir, sizeof(dir), "%s/sub/", parent), sizeof(dir)));
    CHECK(plat_make_dirs(dir) == ERR_OK);
    CHECK(plat_dir_is_writable(dir));
    char a[PLAT_PATH_MAX_BYTES];
    char b[PLAT_PATH_MAX_BYTES];
    CHECK(test_fits(snprintf(a, sizeof(a), "%sa.bin", dir), sizeof(a)));
    CHECK(test_fits(snprintf(b, sizeof(b), "%sb.bin", dir), sizeof(b)));

    // Binary bytes that a text-mode stream would mangle (\n, \r, 0x1A).
    const uint8_t data[] = {'x', '\n', '\r', 0x1A, 0x00, 0xFF, '\n', 'y'};
    int fd = plat_open(a, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_CLOEXEC | PLAT_O_NOFOLLOW, PLAT_MODE_PRIVATE_FILE);
    CHECK(fd >= 0);
    CHECK(plat_write(fd, data, sizeof(data)) == (ssize_t)sizeof(data));
    CHECK(plat_fsync(fd) == 0);
    CHECK(plat_close(fd) == 0);
    CHECK(plat_open(a, O_WRONLY | O_CREAT | O_EXCL, PLAT_MODE_PRIVATE_FILE) < 0);  // O_EXCL holds.

    fd = plat_open(a, O_RDWR | PLAT_O_CLOEXEC, 0);
    CHECK(fd >= 0);
    uint8_t back[sizeof(data)] = {0};
    CHECK(plat_pread(fd, back, 3, 4) == 3 && back[0] == 0x00 && back[1] == 0xFF && back[2] == '\n');
    CHECK(plat_pwrite(fd, "Z", 1, 7) == 1);
    CHECK(plat_ftruncate(fd, 64 * 1024) == 0);
    PlatStat st;
    CHECK(plat_fstat(fd, &st) == 0 && st.st_size == 64 * 1024 && S_ISREG(st.st_mode));
    PlatFileMap map = {0};
    CHECK(plat_map_file(fd, sizeof(data), &map) == ERR_OK);
    CHECK(map.ptr != NULL && memcmp(map.ptr, data, 7) == 0 && map.ptr[7] == 'Z');
    plat_unmap_file(&map);
    CHECK(plat_ftruncate(fd, sizeof(data)) == 0);  // Shrinking works once unmapped.
    CHECK(plat_close(fd) == 0);

    FILE *f = plat_fopen(b, "wx");
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(fwrite("old", 1, 3, f) == 3);
        fclose(f);
    }
    CHECK(plat_rename(a, b) == 0);  // Replaces an existing file on every OS.
    CHECK(!plat_path_exists(a) && plat_path_exists(b));

    PlatDir *d = NULL;
    CHECK(plat_dir_open(dir, &d) == ERR_OK);
    int names = 0;
    const char *name = NULL;
    while ((name = plat_dir_next(d)) != NULL) {
        CHECK(strcmp(name, "b.bin") == 0);
        names++;
    }
    plat_dir_close(&d);
    CHECK(d == NULL && names == 1);

    CHECK(plat_unlink(b) == 0);
    CHECK(plat_rmdir(dir) == 0);
    CHECK(plat_rmdir(parent) == 0);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_linux_dirs);
    RUN_TEST(test_macos_and_windows_dirs);
    RUN_TEST(test_app_names_cannot_escape);
    RUN_TEST(test_utc_offset);
    RUN_TEST(test_url_handler_strings);
    fprintf(stderr, "- test_file_round_trip\n");
    test_file_round_trip(CLACK_TEST_TMP_DIR);
    return test_finish("platform_paths");
}
