# Markdown Rendering, Syntax Highlighting & Opt-In Link Unfurling

This document describes Clack's Part 12 client-side Markdown layout engine, zero-malloc VS Code syntax highlighter, multi-line composer, and privacy-preserving opt-in OpenGraph link unfurler.

---

## 1. Multi-Line Composer & Formatting Toolbar

Implemented in `src/ui/model/text/input_edit.h/.c` and `src/ui/components/chat/input_bar.h/.c`:

- **Multi-line editing:** Both the main channel composer and the thread side-panel composer enable `InputEdit.multiline = true` (single-line modal inputs keep `multiline = false`).
  - `Shift+Enter` inserts `\n`; pasting preserves newlines (`\r\n` and `\r` normalize to `\n`) while stripping non-newline control characters and Unicode bidi override controls.
  - `↑` / `↓` and `Shift+↑` / `Shift+↓` navigate and select across lines while preserving grapheme column alignment. `Home` / `End` jump to the start/end of the current line.
  - Pressing `↑` in an empty main composer opens the last confirmed, non-deleted message authored by the user for editing (`Esc` cancels).
  - The composer box auto-grows with line count up to `150 pt` and scrolls internally via `render_input_scroll_y` so the caret remains visible.
- **Formatting Toolbar:** Toggled via the `Aa` button in the composer, providing one-click formatting for Bold (`**...**`), Italic (`*...*`), Strikethrough (`~~...~~`), Inline Code (`` `...` ``), Code Block (```` ```\n...\n``` ````), Blockquote (`> `), Bullet List (`- `), Numbered List (`1. `), and Link (`[text](https://)`).
  - Keyboard shortcuts: `Cmd/Ctrl+B` (Bold), `Cmd/Ctrl+I` (Italic), `Cmd/Ctrl+Shift+X` (Strikethrough), `Cmd/Ctrl+Shift+C` (Code block), `Cmd/Ctrl+Shift+K` (Link).

---

## 2. Iterative Markdown Layout Engine (`src/ui/model/text/rich_text.h/.c`)

When `RichStyle.parse_markdown` is enabled (messages and thread replies, never raw composer inputs), `rich_text_layout` runs a single-pass, non-recursive, arena-allocated block and inline parser:

- **Blocks:**
  - **Fenced code blocks** (```` ```lang ... ``` ````): emitted as a `RichBlock` card with a language header, a one-click **Copy** button hit box (`rich_text_code_copy_at`), and syntax-highlighted `RICH_RUN_CODE_TOKEN` runs in `FONT_ID_MONO`.
  - **Blockquotes** (`> ...`): rendered with a left accent bar `RichBlock` (`is_quote = true`) and `RICH_STYLE_QUOTE`.
  - **Lists** (`- `, `* `, `1. `): rendered with indentation and `RICH_STYLE_LIST_ITEM`.
- **Inline spans:**
  - `***bold italic***`, `**bold**`, `*italic*`, `~~strikethrough~~`, `` `inline code` ``.
  - Markdown links `[label](url)` and autolinked bare `http://` / `https://` URLs become `RICH_RUN_LINK` runs styled with `THEME_LINK` and an underline.
  - All other schemes (`javascript:`, `file:`, `data:`, etc.) are rejected by `rich_url_is_safe_scheme` and rendered as plain text.
  - Clicking a link (`rich_text_link_at`) checks `rich_url_is_idn_or_punycode` (notifying the user if the host uses punycode `xn--` or non-ASCII characters) and opens the URL with `SDL_OpenURL`.

---

## 3. Zero-Malloc VS Code Syntax Highlighter (`src/ui/model/text/syntax_hl.h/.c`)

`syntax_hl_tokenize` is a bounded, single-pass, zero-`malloc` scanner supporting 12 languages plus plain text:

- `c` (`c`, `h`, `cpp`, `cc`), `js` (`javascript`, `jsx`), `ts` (`typescript`, `tsx`), `py` (`python`), `rs` (`rust`), `go` (`golang`), `sh` (`bash`, `zsh`, `shell`), `json`, `sql`, `diff` (`patch`), `html` (`xml`, `svg`), `css` (`scss`), and `plain`.
- Tokens map directly onto the active VS Code theme's `UiSyntaxColors` palette (`ui_theme_active()->syntax`) via `syntax_hl_color`:
  - `comment`, `string`, `keyword`, `function`, `number`, `type`, `variable`, `operator_tok`.
- Switching VS Code presets or importing a custom `*-color-theme.json` immediately recolors every code block without re-parsing.

---

## 4. Opt-In Privacy-Preserving Link Unfurling (`src/net/unfurl.h/.c`)

Link unfurling is **disabled by default** (`prefs.link_unfurling = false` in `prefs.json`) to prevent unsolicited IP exposure. Users can opt in under **Preferences -> Display -> Link Previews**.

### Privacy & Security Controls

1. **Client-only fetching:** The hub never fetches, inspects, or caches URLs. When `prefs.link_unfurling` is off, `UnfurlWorker` is never even started.
2. **No ambient credentials:** Requests send only `GET <path> HTTP/1.1`, `Host`, `User-Agent: Clack/1.0`, `Accept: text/html`, `Accept-Encoding: identity`, and `Connection: close` — no cookies, no `Referer`, no `Authorization`, and URLs containing `user:pass@` userinfo are rejected.
3. **Strict resource caps:**
   - Total request + redirect deadline: **5 seconds** (`UNFURL_TIMEOUT_MS = 5000`).
   - Maximum response body read: **2 MiB** (`UNFURL_MAX_BODY_BYTES = 2 * 1024 * 1024`).
   - Maximum HTTP redirects: **3** (`UNFURL_MAX_REDIRECTS = 3`), with full URL and SSRF re-validation on every hop.
4. **Strict post-DNS SSRF protection (anti-rebinding):**
   - After `getaddrinfo`, every candidate `sockaddr` is validated by `unfurl_sockaddr_is_public` (`unfurl_ipv4_is_public` / `unfurl_ipv6_is_public`) and `connect()` dials that exact validated `sockaddr` directly (preventing DNS rebinding).
   - Blocked ranges include:
     - IPv4: `0.0.0.0/8`, `10.0.0.0/8` (RFC1918), `100.64.0.0/10` (CGNAT), `127.0.0.0/8` (loopback), `169.254.0.0/16` (link-local & cloud metadata), `172.16.0.0/12` (RFC1918), `192.168.0.0/16` (RFC1918), TEST-NET / benchmark ranges, `224.0.0.0/4` (multicast), and `240.0.0.0/4` (reserved/broadcast).
     - IPv6: `::`, `::1`, `fc00::/7` (ULA), `fe80::/10` (link-local), `fec0::/10`, `ff00::/8` (multicast), `2001:db8::/32` (documentation), IPv4-mapped `::ffff:0:0/96` and NAT64 `64:ff9b::/96` checked recursively against IPv4 rules, allowing only global unicast `2000::/3`.
5. **TLS & HTML sanitization:** HTTPS connections verify server certificates and hostnames (`SSL_VERIFY_PEER` + SNI + `X509_VERIFY_PARAM_set1_host`). Extracted `og:title`, `og:description`, `og:site_name`, `og:image`, and `<title>` fallback decode basic HTML entities, strip control and Unicode bidi override characters, and reject non-`http(s)` image URLs.
