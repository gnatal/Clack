// clack_export (Part 21): Slack-compatible workspace export, offline.
//
//   clack_export [--db clack-server.db] [--seg-dir clack-server-segments]
//                [--user <name>] <out.zip>
//   clack_export --verify <file.zip>
//
// Stop the hub first (or use the Admin Console's Export, which runs inside
// it). End-to-end encrypted messages stay encrypted in the archive.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "crypto/crypto.h"
#include "hub.h"

typedef struct {
    const char *db_path;
    const char *seg_dir;
    const char *user_name;
    const char *out_path;
    const char *verify_path;
} ExportArgs;

static void export_usage(void) {
    fprintf(stderr,
            "Usage: clack_export [--db <file>] [--seg-dir <dir>] [--user <name>] <out.zip>\n"
            "       clack_export --verify <file.zip>\n"
            "Defaults: --db " CONFIG_DEFAULT_DB_PATH " --seg-dir " CONFIG_DEFAULT_SEG_DIR "\n"
            "Stop the hub before exporting: opening the segment log trims the files a running hub\n"
            "writes to. A running hub exports from the Admin Console (Storage > Export workspace).\n");
}

static bool export_take(int argc, char **argv, int *i, const char *flag, const char **slot) {
    if (strcmp(argv[*i], flag) != 0) {
        return false;
    }
    if (*i + 1 < argc && *slot == NULL) {
        *slot = argv[*i + 1];
        *i += 2;
        return true;
    }
    *slot = NULL;
    *i = argc + 1;  // Bad usage: stop with an error.
    return true;
}

static bool export_parse(int argc, char **argv, ExportArgs *out) {
    ExportArgs a = {0};
    int i = 1;
    while (i < argc) {
        if (export_take(argc, argv, &i, "--db", &a.db_path) || export_take(argc, argv, &i, "--seg-dir", &a.seg_dir) ||
            export_take(argc, argv, &i, "--user", &a.user_name) ||
            export_take(argc, argv, &i, "--verify", &a.verify_path)) {
            continue;
        }
        if (argv[i][0] == '-' || a.out_path != NULL) {
            return false;
        }
        a.out_path = argv[i++];
    }
    if (i > argc || (a.out_path == NULL) == (a.verify_path == NULL)) {
        return false;
    }
    a.db_path = (a.db_path != NULL) ? a.db_path : CONFIG_DEFAULT_DB_PATH;
    a.seg_dir = (a.seg_dir != NULL) ? a.seg_dir : CONFIG_DEFAULT_SEG_DIR;
    *out = a;
    return true;
}

int main(int argc, char **argv) {
    ExportArgs args = {0};
    if (!export_parse(argc, argv, &args)) {
        export_usage();
        return 2;
    }
    if (crypto_init() != ERR_OK) {
        return EXIT_FAILURE;
    }
    if (args.verify_path != NULL) {
        uint64_t messages = 0;
        uint32_t files = 0;
        ErrCode err = hub_export_verify_file(args.verify_path, &messages, &files);
        if (err != ERR_OK) {
            fprintf(stderr, "export does NOT verify: %s\n", err_str(err));
            return EXIT_FAILURE;
        }
        printf("Export intact: %u files, %llu messages.\n", files, (unsigned long long)messages);
        return EXIT_SUCCESS;
    }
    uint64_t messages = 0;
    uint64_t bytes = 0;
    ErrCode err = hub_export_offline(args.db_path, args.seg_dir, args.user_name, args.out_path, &messages, &bytes);
    if (err != ERR_OK) {
        fprintf(stderr, "export failed: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("Exported %llu messages to %s (%llu bytes).\n", (unsigned long long)messages, args.out_path,
           (unsigned long long)bytes);
    return EXIT_SUCCESS;
}
