#ifndef CLACK_CLI_H
#define CLACK_CLI_H

#include "ui/app/app.h"

typedef enum {
    CLI_RUN,
    CLI_EXIT_OK,
    CLI_EXIT_ERROR,
} CliResult;

CliResult cli_parse(int argc, char **argv, AppConfig *out_config);

ErrCode cli_resolve_paths(AppConfig *config);

#endif
