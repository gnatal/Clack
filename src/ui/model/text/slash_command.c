#include "ui/model/text/slash_command.h"

static bool slash_command_is_space(char c) {
    return c == ' ' || c == '\n' || c == '\t';
}

bool slash_command_split(StrSlice text, SlashCommand *out) {
    if (out == NULL || text.ptr == NULL || text.len == 0 || text.ptr[0] != '/') {
        return false;
    }
    size_t end = 1;
    while (end < text.len && !slash_command_is_space(text.ptr[end])) {
        end++;
    }
    size_t args = end;
    while (args < text.len && slash_command_is_space(text.ptr[args])) {
        args++;
    }
    out->name = str_make(text.ptr + 1, end - 1u);
    out->args = str_make(text.ptr + args, text.len - args);
    out->has_space = end < text.len;
    return true;
}
