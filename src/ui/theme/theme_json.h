#ifndef CLACK_UI_THEME_JSON_H
#define CLACK_UI_THEME_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/theme/theme.h"

#define THEME_JSON_MAX_BYTES (512u * 1024u)
#define THEME_JSON_MAX_DEPTH 32u

bool theme_json_parse_hex_color(StrSlice hex, Clay_Color *out_color);

ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]);

ErrCode theme_json_parse(StrSlice json, StrSlice fallback_id, UiTheme *out_theme);

ErrCode theme_json_load_file(const char *path, StrSlice fallback_id, UiTheme *out_theme);

#endif
