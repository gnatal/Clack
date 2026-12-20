# `src/ui/theme/` Notes

Runtime colours and the VS Code theme importer.

## `theme.c`
- `static const UiTheme UI_THEME_PRESETS[] = {` — Curated VS Code theme presets. Every palette is tuned for readable contrast across workbench surfaces, active rows, primary buttons, and syntax tokens.
- `{` — 0. VS Code Dark+ (Default)
- `{` — 1. VS Code Light+
- `{` — 2. One Dark Pro
- `{` — 3. Monokai
- `{` — 4. Dracula
- `{` — 5. Solarized Dark
- `{` — 6. Solarized Light
- `{` — 7. GitHub Dark
- `{` — 8. GitHub Light
- `{` — 9. Tokyo Night
- `{` — 10. High Contrast Dark
- `{` — 11. High Contrast Light

## `theme.h`
- `#define UI_THEME_ID_MAX     64u` — All sizes are in logical points; the renderer scales them by the window's pixel density so text stays crisp on HiDPI displays.
- `#define UI_THEME_ID_MAX     64u` — Part 11: runtime VS Code-compatible theme engine. Built-in presets mirror VS Code themes (Dark+, Light+, One Dark Pro, Monokai, Dracula, Solarized, GitHub, Tokyo Night, High Contrast), and custom VS Code `*-color-theme.json` files can be imported at runtime (ui/theme/theme_json.h).
- `typedef struct {` — Syntax palette mapped from VS Code `tokenColors` scopes; used in Settings theme previews and Part 12 syntax-highlighted code blocks.
- `Clay_Color bg;` — Workbench & chat surfaces.
- `Clay_Color text;` — Text & accents.
- `Clay_Color status_ok;` — Status, badges & controls.
- `const UiTheme *ui_theme_active(void);` — Active runtime theme (UI thread). Defaults to VS Code Dark+.
- `size_t ui_theme_preset_count(void);` — Built-in VS Code theme presets.
- `Clay_Color ui_theme_contrast_text(Clay_Color bg);` — Returns bright white or near-black text for legible contrast on `bg`.
- `float ui_theme_luminance(Clay_Color c);` — Perceived luminance in 0..255 (BT.601).
- `#define THEME_BG                (ui_theme_active()->bg)` — --- Active Theme Color Accessors ---
- `#define THEME_PAD_S         6` — --- Spacing ---
- `#define THEME_MEMBERS_WIDTH THEME_SIDEBAR_WIDTH` — Both side panels look alike.
- `typedef enum {` — --- Fonts (ids index UiText's font table) ---
- `FONT_ID_TITLE = 3,` — Bold, large: the welcome screen's headline.
- `FONT_ID_HEADING = 4,` — Bold: the welcome screen's form title.
- `FONT_ID_SMALL_BOLD = 5,` — Bold at FONT_SIZE_SMALL: buttons, badges, card headings.
- `FONT_ID_ITALIC = 6,` — Part 12: italic body text.
- `FONT_ID_BOLD_ITALIC = 7,` — Part 12: bold italic body text.
- `FONT_ID_MONO = 8,` — Part 12: monospace inline code and fenced code blocks.

## `theme_json.c`
- `static int hex_nibble(char c) {` — Color utilities
- `ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]) {` — Safe ID sanitization
- `typedef struct {` — Bounded JSONC scanner
- `if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '/') {` — Line comment: // ...
- `if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '*') {` — Block comment: /* ... */
- `static bool json_parse_string(JsonScanner *s, char *out, size_t cap, size_t *out_len) {` — Parses a JSON string into `out` (truncated cleanly at cap - 1 if longer, while still validating the rest of the string literal).
- `return false;` — Unescaped control character.
- `if (cp < 0xD800u || cp > 0xDFFFu) {` — Encode valid BMP scalar values (skip lone surrogates safely).
- `s->pos++;` — '['
- `s->pos++;` — '{'
- `enum {` — VS Code color & tokenColors mapping
- `c.a = 170.0f;` — Ensure highlight stays translucent behind text.
- `while (scope.len > 0 && (scope.ptr[0] == ' ' || scope.ptr[0] == '\t')) {` — Trim leading/trailing whitespace around comma-separated TextMate scopes.
- `static size_t theme_json_copy_scope(char *slot, size_t cap, const char *scope) {` — Returns 1 if `scope` fit in the slot, 0 if it was too long to keep (a truncated scope name would match the wrong tokens).
- `out->is_light = ui_theme_luminance(out->bg) > 140.0f;` — Derive sensible fallbacks when primary surfaces were customized without specifying secondary keys.
- `if (s.len >= 3 && (uint8_t)s.src[0] == 0xEFu && (uint8_t)s.src[1] == 0xBBu &&` — Skip optional UTF-8 BOM.

## `theme_json.h`
- `#define THEME_JSON_MAX_BYTES (512u * 1024u)` — VS Code `*-color-theme.json` (JSONC) importer (Part 11).
- `#define THEME_JSON_MAX_BYTES (512u * 1024u)` — Accepts standard VS Code theme files including `//` line comments, `/* ... */` block comments, and trailing commas. Enforces hard size and nesting caps so untrusted theme files cannot exhaust memory or stack.
- `bool theme_json_parse_hex_color(StrSlice hex, Clay_Color *out_color);` — Parses #RGB, #RGBA, #RRGGBB, or #RRGGBBAA into a Clay_Color (0..255).
- `ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]);` — Produces a safe filename/id stem containing only [a-z0-9_-].
- `ErrCode theme_json_parse(StrSlice json, StrSlice fallback_id, UiTheme *out_theme);` — Parses a VS Code color theme JSONC document into `out_theme`. `fallback_id` is used for `out_theme->id` (and name if JSON omits "name").
- `ErrCode theme_json_load_file(const char *path, StrSlice fallback_id, UiTheme *out_theme);` — Loads and parses a VS Code color theme JSONC file from disk (<= 512 KiB).
