#ifndef CLACK_CLI_H
#define CLACK_CLI_H

#include "ui/app.h"

typedef enum {
    CLI_RUN,         // Arguments are valid: start the app.
    CLI_EXIT_OK,     // --help was printed.
    CLI_EXIT_ERROR,  // Invalid arguments (usage was printed).
} CliResult;

// Parses and validates argv into *out_config. Every value is length- and
// range-checked; nothing from argv is used unvalidated.
CliResult cli_parse(int argc, char **argv, AppConfig *out_config);

// Fills config->db_path with a file in the user data directory per account
// and server when --db was not given. Requires SDL to be initialised.
ErrCode cli_resolve_db_path(AppConfig *config);

#endif
