#ifndef CLACK_UI_THEME_JSON_H
#define CLACK_UI_THEME_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/str.h"
#include "ui/theme.h"

// VS Code `*-color-theme.json` (JSONC) importer (Part 11).
//
// Accepts standard VS Code theme files including `//` line comments,
// `/* ... */` block comments, and trailing commas. Enforces hard size and
// nesting caps so untrusted theme files cannot exhaust memory or stack.

#define THEME_JSON_MAX_BYTES (512u * 1024u)
#define THEME_JSON_MAX_DEPTH 32u

// Parses #RGB, #RGBA, #RRGGBB, or #RRGGBBAA into a Clay_Color (0..255).
bool theme_json_parse_hex_color(StrSlice hex, Clay_Color *out_color);

// Produces a safe filename/id stem containing only [a-z0-9_-].
ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]);

// Parses a VS Code color theme JSONC document into `out_theme`.
// `fallback_id` is used for `out_theme->id` (and name if JSON omits "name").
ErrCode theme_json_parse(StrSlice json, StrSlice fallback_id, UiTheme *out_theme);

// Loads and parses a VS Code color theme JSONC file from disk (<= 512 KiB).
ErrCode theme_json_load_file(const char *path, StrSlice fallback_id, UiTheme *out_theme);

#endif
