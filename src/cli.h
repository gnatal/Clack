#ifndef CLACK_CLI_H
#define CLACK_CLI_H

#include "ui/app.h"

typedef enum {
    CLI_RUN,         // Arguments are valid: start the app.
    CLI_EXIT_OK,     // --help was printed (or --register-url-handler succeeded).
    CLI_EXIT_ERROR,  // Invalid arguments (usage was printed).
} CliResult;

// Parses and validates argv into *out_config. Every value is length- and
// range-checked; nothing from argv is used unvalidated.
CliResult cli_parse(int argc, char **argv, AppConfig *out_config);

// Resolves the user data directory, then picks the account: --name, or
// else the last account that signed in (on --server, if given). With an
// account and no --db, db_path becomes its file in the data directory.
// Without one, user_name stays empty (the app starts on its welcome
// screen). Requires SDL to be initialised.
ErrCode cli_resolve_paths(AppConfig *config);

#endif
