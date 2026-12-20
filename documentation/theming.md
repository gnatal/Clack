# Clack VS Code Theme Engine & Preferences (Part 11)

![Your editor's theme. Now in your chat — VS Code theme import in Clack](../docs/assets/clack-vscode-themes.jpg)

Clack replaces hard-coded UI colors with a runtime **VS Code-compatible theme engine** (`src/ui/theme/theme.h`, `src/ui/theme/theme.c`, `src/ui/theme/theme_json.h`, `src/ui/theme/theme_json.c`) and a tabbed **Preferences** dialog (`Cmd/Ctrl+,` or the **Themes** button in the sidebar footer).

---

## 1. Built-in VS Code Theme Presets

All 12 built-in themes switch instantaneously at runtime without restarting:

| ID | Name | Polarity | High Contrast |
| :--- | :--- | :--- | :---: |
| `dark-plus` | **Dark+ (VS Code)** *(default)* | Dark | No |
| `light-plus` | **Light+ (VS Code)** | Light | No |
| `one-dark-pro` | **One Dark Pro** | Dark | No |
| `monokai` | **Monokai** | Dark | No |
| `dracula` | **Dracula** | Dark | No |
| `solarized-dark` | **Solarized Dark** | Dark | No |
| `solarized-light` | **Solarized Light** | Light | No |
| `github-dark` | **GitHub Dark** | Dark | No |
| `github-light` | **GitHub Light** | Light | No |
| `tokyo-night` | **Tokyo Night** | Dark | No |
| `hc-dark` | **High Contrast Dark** | Dark | Yes |
| `hc-light` | **High Contrast Light** | Light | Yes |

---

## 2. `UiTheme` Token Catalog & VS Code Color Mapping

Custom VS Code `*-color-theme.json` files (including JSONC `//` line comments, `/* ... */` block comments, trailing commas, and UTF-8 BOM) are mapped directly into `UiTheme`:

### Workbench & Chat Colors (`colors`)

| `UiTheme` Field | VS Code `colors` Keys | Fallback Derivation |
| :--- | :--- | :--- |
| `bg` | `editor.background` | Base preset (`dark-plus` / `light-plus` / `hc-*`) |
| `sidebar` | `sideBar.background` | Shifted slightly from `bg` |
| `activity_bar` | `activityBar.background` | Shifted from `bg` (used in Part 13 workspace rail) |
| `panel` | `panel.background`, `titleBar.activeBackground` | Shifted from `bg` |
| `input_bg` | `input.background` | Shifted from `bg` |
| `row_hover` | `list.hoverBackground` | Shifted from `sidebar` |
| `row_active` | `list.activeSelectionBackground` | Base preset |
| `row_active_text` | `list.activeSelectionForeground` | Auto-contrast (`ui_theme_contrast_text(row_active)`) |
| `divider` | `sideBar.border`, `panel.border`, `editorGroup.border` | Shifted from `bg` |
| `focus_border` | `focusBorder` | Base preset |
| `modal` | `editorWidget.background`, `quickInput.background` | Shifted from `bg` |
| `code_bg` | `textCodeBlock.background` | Shifted from `bg` |
| `text` | `editor.foreground`, `foreground` | Base preset |
| `text_dim` | `descriptionForeground`, `sideBarSectionHeader.foreground` | Blended `text` toward `bg` |
| `text_on_accent` | `button.foreground` | Auto-contrast (`ui_theme_contrast_text(button)`) |
| `cursor` | `editorCursor.foreground` | Base preset |
| `link` / `link_hover` | `textLink.foreground` / `textLink.activeForeground` | Shifted from `link` |
| `selection` | `editor.selectionBackground` | Alpha capped for legibility behind text |
| `badge` | `badge.background` | Base preset |
| `button` / `button_hover` | `button.background` / `button.hoverBackground` | Shifted from `button` |
| `button_quiet` | `button.secondaryBackground` | Shifted from `bg` |
| `status_ok` / `accent_self` | `terminal.ansiGreen`, `gitDecoration.untrackedResourceForeground` | Base preset |
| `accent_peer` | `terminal.ansiBlue`, `terminal.ansiCyan` | Base preset |
| `status_wait` | `editorWarning.foreground`, `terminal.ansiYellow` | Base preset |
| `status_error` | `errorForeground`, `editorError.foreground` | Base preset |

### Syntax Palette (`tokenColors` -> `UiSyntaxColors`)

VS Code `tokenColors` entries (both string comma-separated `"scope"` and array `"scope": [...]`) map into `UiSyntaxColors`, previewed live in Preferences and used for syntax-highlighted code blocks in Part 12:

| `UiSyntaxColors` Field | TextMate Scopes |
| :--- | :--- |
| `comment` | `comment` |
| `string` | `string` |
| `keyword` | `keyword`, `storage.type` |
| `number` | `constant.numeric` |
| `function` | `entity.name.function` |
| `type` | `entity.name.type`, `support.type`, `entity.name.class` |
| `operator_tok` | `keyword.operator`, `punctuation.operator` |
| `variable` | `variable` |
| `diff_add` / `diff_del` | `markup.inserted` / `markup.deleted` |

---

## 3. Importing Any VS Code Theme

1. Open **Preferences** via `Cmd/Ctrl+,` or click **Themes** at the bottom of the sidebar.
2. In the **Appearance** tab, click **Import VS Code Theme (.json)...** and pick any VS Code color theme file (for example from `~/.vscode/extensions/<theme>/themes/*.json`).
3. Clack validates the file, copies it into `<data-dir>/themes/<sanitized-id>.json`, activates it immediately, and remembers it in `<data-dir>/prefs.json`.

You can also drop `.json` theme files directly into `<data-dir>/themes/` (up to `UI_THEME_MAX_CUSTOM = 32` custom themes).

### Where to find VS Code theme files

- **macOS / Linux installed extensions:** `~/.vscode/extensions/<publisher>.<theme>-*/themes/*.json`
- **Windows installed extensions:** `%USERPROFILE%\.vscode\extensions\<publisher>.<theme>-*\themes\*.json`
- **Built-in or customized VS Code theme:** open the Command Palette (`Cmd/Ctrl+Shift+P`), run **Developer: Generate Color Theme From Current Settings**, save the generated JSON as `my-theme.json`, and import it into Clack.

---

## 4. Display Preferences & Keyboard Shortcuts

Persisted atomically in `<data-dir>/prefs.json` (`src/ui/model/settings/prefs.h/.c`):

- **Text Zoom:** `Cmd/Ctrl +` (zoom in), `Cmd/Ctrl -` (zoom out), `Cmd/Ctrl 0` (reset to 100%). Clamped to `75%..150%`.
- **Message Density:** **Comfortable** (default) or **Compact** (tighter feed padding, smaller avatars, denser sidebar & member rows).
- **Reduced Motion:** Pauses animated custom emotes on frame 0 and stops animation wake-ups so idle CPU stays at `0.0%`.

---

## 5. Security Boundaries

- **File Size Cap:** Theme JSON files larger than `512 KiB` (`THEME_JSON_MAX_BYTES`) are rejected before allocating memory.
- **Nesting Cap:** JSONC nesting depth is strictly bounded to `32` (`THEME_JSON_MAX_DEPTH`) to prevent stack exhaustion on crafted inputs.
- **UTF-8 & Path Safety:** Every theme and preference file is validated as well-formed UTF-8 before parsing, and custom theme filenames are sanitized to `[a-z0-9_-]` (`theme_json_sanitize_id`) so path traversal is impossible.
- **Fuzzing:** Both `theme_json_parse` and `ui_prefs_parse` are covered by `tests/fuzz/fuzz_theme_json.c` (`fuzz_theme_json_replay` in `ctest`).
