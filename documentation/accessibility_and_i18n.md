# Accessibility and Localization (Part 22)

Clack draws its whole UI itself (SDL3 + Clay), so the OS cannot see any buttons, text fields or labels on its own. This page explains how the client builds an accessibility tree from each laid-out frame and hands it to screen readers. It also covers keyboard focus navigation and how translators add a language.

## 1. The accessibility tree

```text
Clay layout (this frame)
  └─ clay_util_list_elements()          src/ui/render/clay_impl.c: every element id + box, in layout order
      └─ a11y_tree_build()              src/ui/platform/a11y.c: roles, panes and labels → A11yTree (≤ 768 nodes)
          ├─ focus ring + Tab/F6        src/ui/platform/a11y_focus.c
          └─ plat_a11y_publish()        src/platform/plat_a11y_*.{m,c}: OS bridge
```

- **Roles:**
  - `BUTTON`: anything with a click target that `ui_hit_for_element` recognizes, such as channel rows, icons, tabs and dialog actions.
  - `TAB`: settings tabs.
  - `TEXT_FIELD`: the composer and dialog inputs.
  - `STATIC_TEXT`: the messages and headers in between, with neighbouring runs merged.
- **Panes** come from fixed root elements:

  | Pane | Root element |
  | :--- | :--- |
  | Sidebar | `Sidebar` |
  | Feed | `ChatPane` |
  | Composer | `InputBar` |
  | Side | `ThreadPanel` and `MemberList` |
  | Dialog | `ModalPanel` |

  When a dialog is open it is the only pane that can take focus.
- **Labels** are the text drawn inside the smallest control that contains it. An icon-only control such as the gear or the `+` gets a fixed label instead ("Preferences", "New channel"…), passed through `TR()`.
- The tree is built only while focus mode is on or a screen reader is running. It is re-published only when its FNV-1a hash or the focus changes, so an idle window costs nothing.

### Platform bridges

| OS | Bridge | Status |
| :--- | :--- | :--- |
| macOS | NSAccessibility (`plat_a11y_macos.m`): one `NSAccessibilityElement` per node, children of the SDL window, with frames in screen space. VoiceOver "press" posts an application-defined event that wakes the event loop, and the main thread runs the click. | **Done** |
| Windows | UI Automation provider (`plat_a11y_win.c`): one `IRawElementProviderFragment` per node, with `IInvokeProvider` for "press" | **Built**, not yet tested with Narrator or NVDA |
| Linux | AT-SPI2 (`plat_a11y_linux.c`): an `org.a11y.atspi` object tree served directly over D-Bus, with `libdbus` loaded at run time | **Incomplete**: Clack never registers with the AT-SPI registry, so Orca does not find it |

The tree, roles, labels and focus model are OS-neutral: each bridge is a single file that maps `A11yTree` nodes onto the platform's objects. Any other system gets the stub `plat_a11y_none.c`, where keyboard focus still works.

**Known gap:** new messages are not announced. Every bridge implements `plat_a11y_announce`, but the client does not call it yet.

## 2. Keyboard focus

| Key | Does |
| :--- | :--- |
| `F6` / `Shift+F6` | Next / previous pane (sidebar → feed → composer → side panel) |
| `Tab` / `Shift+Tab` | Next / previous control. It works while focus mode is on, or from an empty composer when no dialog or picker is open, so typing a Tab in a draft is unaffected |
| `Enter` / `Space` | Press the focused control (on a text field, it hands the keyboard back to typing) |
| `Escape` | Leave focus mode |
| Mouse click | Leaves focus mode |

The focused control gets a 2 px ring drawn outside its box in the theme's `focusBorder` color (`THEME_FOCUS_BORDER`, from VS Code themes). The ring scales with the density setting.

Moving the focus scrolls the focused control into view in the lists, side panels and scrolling dialogs named in `a11y_focus_scroll_into_view`. The feed is virtualized, so `Tab` reaches only the messages near the visible part; use the mouse wheel to go further.

## 3. Localization

### Catalogs

`locales/<tag>.json`, one file per language:

```json
{
  "_meta": { "language": "pt-BR", "name": "Português (Brasil)", "direction": "ltr" },
  "messages": {
    "Create channel": "Criar canal",
    "%u members": "%u membros"
  }
}
```

- The key is the English text (its msgid). A missing translation falls back to English.
- **Limits:**
  - The file is at most 256 KiB.
  - At most 2,048 messages.
  - Each string is at most 512 bytes.
  - The tag must look like `xx`, `xxx` or `xx-YY` / `xx-Yyyy`.
- **Rejected:** control characters, and a translation whose `printf` conversions (`%u`, `%s`, `%.*s`…) differ in order or type from the English string. A bad catalog is refused as a whole, and the client stays in English.
- The catalog loader (`src/core/i18n.c`) sorts entries once and looks them up by binary search. `TR("…")` carries `format_arg`, so the compiler still checks every translated format string against its arguments.

Shipped catalogs:

| Catalog | Language | Direction |
| :--- | :--- | :--- |
| `en` | English (the msgid list, 77 strings) | LTR |
| `pt-BR` | Portuguese (Brazil) | LTR |
| `es` | Spanish | LTR |
| `de` | German | LTR |
| `ar` | Arabic | RTL |

### Picking a language

Settings → **About & Language** lists System, English and every catalog found. Catalogs are looked up in these places, in order:

1. `<exe>/locales`
2. `Contents/Resources/locales` (macOS bundle)
3. `../share/clack/locales` (Linux packages)
4. The source tree (development builds)

"System" uses the first preferred locale the OS reports that matches a catalog, first exactly (`pt-BR`) and then by language (`pt`). The choice is saved in `prefs.json` as `"language"`.

### Right-to-left

When the active catalog says `"direction": "rtl"`:

- The panes are mirrored: the activity bar and sidebar move to the right, and the side panel moves to the left (`ui_panes` in `src/ui/render/view.c`).
- UI labels go through a simple two-level bidi pass (`ui_text_draw_bidi` in `src/ui/render/text.c`). Each label is split into runs of the same direction, and neutral characters between runs of different direction become their own runs. The runs are then drawn in visual order, so "Clack" stays "Clack" inside an Arabic sentence. Message bodies keep the full UAX #9 renderer from Part 11.

### Adding a language (translators)

1. Copy `locales/en.json` to `locales/<tag>.json`, set `_meta` and translate the values. Keep every `%…` placeholder, in the same order.
2. Run `ctest -R i18n` from the build directory: `test_i18n` parses every shipped catalog with the same rules as the client.
3. Developers adding UI text wrap it in `TR("…")` and run `tools/i18n/extract.py` to regenerate `en.json`. The `i18n_msgids` test fails when `en.json` is stale.
