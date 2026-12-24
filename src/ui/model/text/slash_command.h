#ifndef CLACK_UI_SLASH_COMMAND_H
#define CLACK_UI_SLASH_COMMAND_H

#include <stdbool.h>

#include "core/str.h"

typedef struct {
    StrSlice name;
    StrSlice args;
    bool has_space;
} SlashCommand;

bool slash_command_split(StrSlice text, SlashCommand *out);

#endif
