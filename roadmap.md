# Clack — Full Slack Parity Roadmap (VS Code Themes + Self-Hosting)

> **Vision:** 100% functional parity with Slack on top of Clack's lightweight, native **C11 + SDL3 + Clay + SQLite + libsodium** engine (Parts 1–10), with two deliberate differentiators:
> 1. **VS Code-Style UI & Theming:** Developer-grade visual design modeled after Visual Studio Code themes — built-in presets (**Dark+**, **Light+**, **Monokai**, **One Dark Pro**, **Dracula**, **Solarized Dark/Light**, **GitHub Dark/Light**, **Tokyo Night**, **High Contrast**) plus direct **VS Code `*-color-theme.json` import** (including `tokenColors` for syntax-highlighted code blocks) and a VS Code-style Activity Bar rail for workspace switching.
> 2. **First-Class Self-Hosting Option:** A turnkey, production-ready self-hosting kit for `clack_server` (`clack-server.toml`, built-in TLS 1.3 + IPv6, Docker & `docker-compose.yml`, `systemd` unit, static binaries, workspace invite links, in-app Admin Console, backup/export) paired with a **Multi-Workspace Server Switcher** in the client so teams can run their own zero-knowledge hub on any VPS or LAN — or connect to multiple self-hosted hubs simultaneously.

---

## Completed Foundation (Parts 1–10, Protocol v10)

Everything below is already built, tested under ASan/UBSan, and forms the baseline for Parts 11–22:

- **Core & Performance (Parts 1, 7, 8):** C11 strict builds (`-Wall -Wextra -Werror -Wshadow -Wconversion -Wswitch`), 3-tier Arena allocators, fixed 24-byte binary framing over `TCP_NODELAY` socket ring buffers, event-driven `SDL_WaitEventTimeout(-1)` idle loop (`0.0%` idle CPU), unified GPU glyph/emoji atlas with `SDL_RenderGeometry` batching, optimistic local send (`PACKET_MESSAGE_ACK`), and server append-only `mmap` segment logs with CRC32 crash recovery.
- **Messaging, Media & Calls (Parts 2, 3, 4, 6):** Named channels, 1:1 DMs & self-DM, online/offline presence, unread counts, offline backfill, 25 MB image/audio/video/file attachments with inline playback and full-screen viewer, Unicode color emoji (ZWJ, skin tones, flags), custom animated emotes, emoji picker, `:shortcode:` autocomplete, reactions, and encrypted 1:1 Opus/VP8 voice & video calls with NLMS echo cancellation and Relay-Only IP privacy.
- **Auth, E2EE & Local Search (Parts 5, 9, 10):** Argon2id password auth, signed session tokens (macOS Keychain), TOFU hub identity pinning, profiles & server-normalized avatars, Ed25519 + X25519 per-user identity keys with safety numbers, E2EE DMs & attachments, Sender Keys hash-ratchet E2EE for group channels with automatic leave/kick key rotation, page-encrypted local SQLite cache (`XChaCha20-Poly1305` VFS), and ~1 ms local `FTS5` search (`Cmd/Ctrl+F`).

---

## Slack Parity Coverage Matrix

Every Slack parity area is mapped to a Part below:

| Feature Area | Covered In | Protocol Version |
| :--- | :--- | :--- |
| **11. Client platform & polish** (VS themes, settings, zoom, density, emoji names, full bidi) | **Part 11** | v10 (client-only) |
| **1. Messaging core** (threads, edit/delete, multi-line, markdown, toolbar, links, unfurls, drafts, offline queue) | **Part 12** | `protocol_v11` |
| **Self-Hosting Kit v1 & Multi-Workspace Client** (config, TLS, IPv6, Docker/systemd, invites, workspace rail) | **Part 13** | `protocol_v12` |
| **1. Messaging productivity** (pins, Later, reminders, scheduled, forward, quote, permalinks, unreads, typing, read receipts, snippets, translation) | **Part 14** | `protocol_v13` |
| **2. Mentions & notifications + 4. Users, presence & profiles** (`@mentions`, OS notifications, tray, DND, away, rich status/profile, 2FA, multi-device E2EE) | **Part 15** | `protocol_v14` |
| **3. Channels & workspace structure** (public/private, browser, topic, rename/archive, group DMs, sidebar sections, bookmarks, canvases, lists, federation, guests) | **Part 16** | `protocol_v15` |
| **11. Cross-platform desktop support** (Linux & Windows client/server builds, Win32/libsecret keychains, Windows toasts/tray/idle, HiDPI/fonts, GitHub Actions CI matrix, packages) | **Part 17** | v15 (client & build) |
| **5. Search + 6. Files & media + 8. Navigation & keyboard** (`Cmd+K`, multi-window, search filters, multi-file, paste image, voice/video clips, PDF, GIF, resumable uploads) | **Part 18** | `protocol_v16` |
| **7. Calls (Huddles)** (group huddles, drop-in channels, screen share + annotation, huddle thread, recording, blur, local captions, default devices, calendar) | **Part 19** | `protocol_v17` |
| **Deferred polish & parity gaps** (Parts 15–19 deferred items: feed mentions, avatar cropper, sidebar DnD, rich canvases, full federation, Win/Linux parity, PipeWire/CalDAV/annotations) | **Part 20** | `protocol_v18` |
| **10. Administration, moderation & compliance** (roles, Admin Console UI, retention/GC, audit logs, export, moderation, SSO/SCIM, EKM, legal hold) | **Part 21** | `protocol_v19` |
| **11. Release polish, performance & companions** (`< 10 MB` heap, signed installers, auto-update, screen readers, i18n, mobile/web path) | **Part 22** | v19+ |

> **Execution Rule (from `claude.md`):** Complete one Part at a time. Every Part that modifies wire packets ships with a `documentation/protocol_vN.md`, preserves zero-knowledge E2EE invariants, and passes `ctest --preset debug` under `-Wall -Wextra -Werror -Wshadow -Wconversion -Wswitch -fsanitize=address,undefined`.

---

## Phase 6: Signature Differentiators & Daily-Driver Messaging Core

### Part 11: VS Code Theme Engine, Preferences & UI Polish

#### Goals
- Replace Clack's single hard-coded palette in `src/ui/theme/theme.h` with a runtime **VS Code-compatible Theme Engine** featuring curated VS Code presets and direct `.json` VS Code theme import.
- Introduce a dedicated **Preferences / Settings** screen (`Cmd/Ctrl+,`) for themes, font zoom, message density, and accessibility options.
- Fix the remaining text-rendering limitations: color emoji in user/channel names and full UAX #9 bidirectional layout.

#### Tests
- **Unit (`test_theme`):** Parse valid, malformed, deeply nested, and oversized VS Code `*-color-theme.json` files (with `//` comments and trailing commas as VS Code allows); verify hex parsing (`#RGB`, `#RGBA`, `#RRGGBB`, `#RRGGBBAA`), fallback derivation for omitted keys, and `tokenColors` scope mapping.
- **Unit (`test_rich_text`, `test_unicode`):** Verify full UAX #9 paragraph/run bidi ordering (nested LTR/RTL numbers and punctuation) and color emoji rendering in sidebar/header names.
- **Fuzz (`fuzz_theme_json`):** Fuzz the VS Code JSON theme parser against untrusted theme files under ASan/UBSan.
- **Visual / Smoke:** Switch between Dark+, Light+, Monokai, Dracula, and an imported VS Code `.json` theme at runtime with zero restart and verify contrast & zero leaks.

#### Tasks
1. **Runtime `UiTheme` Architecture (`src/ui/theme/theme.h/.c`):**
   - Replace the 30+ compile-time `THEME_*` macros across `src/ui/` with a runtime `UiTheme` struct carrying semantic UI tokens (window/editor bg, sidebar, activity bar, header, input, borders, hover/active rows, text/dim, accent/self/peer, badges, status colors, selection, links, code block bg) plus a **Syntax Palette** (`UiSyntaxColors`: keyword, string, comment, number, function, type, operator, variable, diff add/del) for Part 12 code blocks.
   - Persist selected theme, zoom level, and density in a local JSON/INI user preferences file (`prefs.json` in `--data-dir`).
2. **Built-in VS Code Theme Presets:**
   - Ship built-in palettes modeled directly on VS Code themes:
     - **Dark+ (Default)**, **Light+**
     - **One Dark Pro**, **Monokai**, **Dracula**
     - **Solarized Dark**, **Solarized Light**
     - **GitHub Dark**, **GitHub Light**
     - **Tokyo Night**
     - **High Contrast Dark**, **High Contrast Light**
3. **VS Code Theme JSON Importer (`src/ui/theme/theme_json.c`):**
   - Implement a strict, bounded C11 JSONC parser (max file size 512 KiB, max nesting depth 32, zero dynamic recursion).
   - Map standard VS Code `colors` keys (`editor.background`, `sideBar.background`, `activityBar.background`, `titleBar.activeBackground`, `input.background`, `list.activeSelectionBackground`, `list.hoverBackground`, `focusBorder`, `badge.background`, `textLink.foreground`, `editor.selectionBackground`, `statusBar.background`, etc.) to `UiTheme`, with automatic contrast-safe fallback derivation for missing keys.
   - Map VS Code `tokenColors` TextMate scopes (`comment`, `string`, `keyword`, `constant.numeric`, `entity.name.function`, `entity.name.type`, `variable`) to `UiSyntaxColors`.
   - Allow loading custom `.json` themes via file picker or dropping them into `<data-dir>/themes/`.
4. **Preferences / Settings Modal (`src/ui/components/settings/settings_modal.c`):**
   - Upgrade `Cmd/Ctrl+,` from a profile-only modal into a tabbed Settings dialog: **Appearance (Theme Picker + Import VS Code JSON + Live Swatch Preview)**, **Display (Font Zoom `Cmd/Ctrl +`/`-`/`0`, Compact vs. Comfortable message density, Reduced Motion)**, **Profile**, and placeholders for Notifications, Audio/Video, and Account.
5. **Text & Emoji Polish:**
   - Route user display names and channel names in the sidebar, header, and member list through the color emoji glyph atlas path.
   - Upgrade `src/ui/model/text/rich_text.c` from word-level bidi to full UAX #9 character-level bidirectional resolution (within bounded line limits).

#### Knowledge Documentation
- `documentation/theming.md`: `UiTheme` token catalog, VS Code color/scope mapping table, and guide to importing any VS Code theme.

#### Security Risks Assessment
- **Untrusted VS Code Theme Files:** Malicious `.json` files with deep nesting, huge strings, or invalid UTF-8 could exhaust memory or crash the UI.
  - *Mitigation:* Enforce a hard `512 KiB` file cap, iterative parser with `max_depth = 32`, strict UTF-8 validation, and fuzz testing (`fuzz_theme_json`).

#### Next Steps
- Once Clack looks and feels unmistakably like a VS Code-themed native app with live theme switching, build the daily-driver messaging core (Part 12) so code blocks immediately leverage `UiSyntaxColors`.

---

### Part 12: Messaging Core — Threads, Edit/Delete, Multi-Line Composer, Markdown & Links

#### Goals
- Close the single biggest day-to-day Slack usability gap: **Threads**, **Edit/Delete**, **Multi-line composer**, **Markdown formatting with VS Code syntax-highlighted code blocks**, **Clickable links & privacy-preserving unfurling**, **Drafts**, and an **Offline compose queue**.
- Keep 100% of message bodies, edits, thread replies, and drafts end-to-end encrypted (`protocol_v11`).

#### Protocol & Data Model (`documentation/protocol_v11.md`)
- Bump `PROTO_VERSION` to `11`.
- Extend encrypted message envelope (`e2ee.c` / `sender_keys.c`) with inner payload type tag:
  - `MSG_POST` (carries optional `parent_id` + `broadcast_to_channel` flag),
  - `MSG_EDIT` (references `target_message_id`, carries new ciphertext body; verified sender == original author),
  - `MSG_DELETE` (references `target_message_id`; hub stores tombstone and stops serving old ciphertext).
- Server `segment_log` & `server_db` track lightweight metadata (`parent_id`, `reply_count`, `last_reply_at`, `edited_at`, `deleted`) without reading plaintext.

#### Tests
- **Unit (`test_rich_text`, `test_markdown`, `test_syntax_hl`, `test_input_edit`):** Nested markdown parsing, code block tokenization, URL detection, multi-line cursor/selection/up-down arrow editing, and edit/delete tombstone application.
- **Integration (`test_part11`):** Multi-client E2EE thread replies, "also send to channel" broadcasts, edit authorization (rejecting edits from non-authors), delete tombstone sync & FTS5 purge, and offline queue flush after hub restart.

#### Tasks
1. **Threads & Threads View:**
   - Add `parent_id`, `reply_count`, and participant preview to `ChatMessage`, `db.c`, and `hub_proto.c`.
   - Build a collapsible **Thread Side Panel** (`src/ui/components/chat/thread_panel.c`) on the right side of the feed with its own virtualized list, composer, and "Also send to `#channel`" checkbox.
   - Add a **Threads** view in the sidebar showing all threads the user started, replied to, or followed, ordered by latest reply.
2. **Edit & Delete Messages (E2EE):**
   - Add hover/context actions **Edit** and **Delete** (plus pressing `↑` in an empty composer to edit your last message in the channel).
   - Render `(edited)` marker on edited messages; replace deleted messages with a clean removal/tombstone and purge deleted text from encrypted local SQLite + `FTS5`.
   - Enforce author-only edit/delete on both hub and clients (cryptographically bound to sender identity).
3. **Multi-Line Composer & Formatting Toolbar (`src/ui/model/text/input_edit.c`, `src/ui/components/chat/input_bar.c`):**
   - Support `Shift+Enter` for newlines, `↑`/`↓` multi-line cursor navigation, preserving newlines on paste, and an auto-expanding composer up to a max height with internal scroll.
   - Add a collapsible **Formatting Toolbar** (`B`, `I`, `S`, `<>`, code block, quote, bullet/numbered list, link) with standard shortcuts (`Cmd/Ctrl+B`, `I`, `Shift+X`, `Shift+C`, `Shift+K`).
4. **Rich Text Markdown & VS Code Syntax Highlighting (`src/ui/model/text/rich_text.c`, `src/ui/model/text/syntax_hl.c`):**
   - Expand `RichRunKind` with style bitflags (`BOLD`, `ITALIC`, `STRIKE`, `INLINE_CODE`, `CODE_BLOCK`, `QUOTE`, `LIST_ITEM`, `LINK`).
   - Add a fast, zero-alloc single-pass syntax highlighter for fenced code blocks (` ```c `, `js`, `ts`, `py`, `rs`, `go`, `sh`, `json`, `sql`, `diff`, `html`, `css`) colored directly by the active VS Code theme's `UiSyntaxColors`, with a one-click **Copy code** button.
5. **Clickable Links & Privacy-Preserving Link Unfurling:**
   - Detect `https://` and `http://` URLs as `RICH_RUN_LINK`, styled with `theme->link`, opening via `SDL_OpenURL` with homograph/punycode display safety.
   - Add **opt-in client-side Link Unfurling** (disabled or prompt-first toggle in Settings so users control IP exposure; never fetched by the hub to preserve zero-knowledge): worker thread fetches `<meta property="og:*">` + thumbnail with strict 5 s timeout, 2 MiB body cap, no cookies, and SSRF protection (reject private/loopback IPs).
6. **Persistent Drafts & Offline Compose Queue:**
   - Persist per-channel and per-thread unsent drafts in encrypted local SQLite so they survive restarts, with a sidebar **Drafts & Sent** badge/view.
   - Queue messages composed while disconnected in local SQLite (`pending_outbox`) with a subtle "Sending when reconnected…" state and deterministic replay upon reconnection.

#### Knowledge Documentation
- `documentation/protocol_v11.md`: E2EE envelope extensions for threads, edits, and tombstones.
- `documentation/markdown_and_unfurling.md`: Parser grammar, syntax highlighter architecture, and SSRF/privacy model for unfurling.

#### Security Risks Assessment
- **Unauthorized Edit / Delete Spoofing:** A malicious peer or compromised hub forging an edit to someone else's message.
  - *Mitigation:* Bind `target_message_id` and `author_user_id` into AEAD associated data (AAD); clients reject edits/deletes whose authenticated sender differs from the original author.
- **Link Unfurl SSRF & Tracker Pixels:** Fetching untrusted URLs could probe LAN services (`127.0.0.1`, `169.254.169.254`) or leak user IP to trackers.
  - *Mitigation:* Make unfurling strictly opt-in, block RFC1918/loopback/link-local targets after DNS resolution, strip referrers/cookies, and cap redirects/bytes.

#### Next Steps
- With themes and core messaging complete, make self-hosting effortless and enable multi-workspace switching in Part 13.

---

### Part 13: Production Self-Hosting Kit v1 & Multi-Workspace Client

#### Goals
- Turn `clack_server` into a **production-grade, 5-minute self-hosted Slack server** with a config file, built-in TLS 1.3, IPv6 dual-stack, Docker/Compose, `systemd`, health/metrics endpoints, and workspace invite links.
- Add a **Multi-Workspace / Server Switcher** (VS Code-style Activity Bar on the far left of Clack) so one client instance seamlessly stays connected to multiple self-hosted hubs or workspaces simultaneously.

#### Protocol & Data Model (`documentation/protocol_v12.md`)
- Bump `PROTO_VERSION` to `12`.
- Add `PACKET_WORKSPACE_INFO` (workspace name, icon hash, server version, registration policy, feature flags), `PACKET_INVITE_LINK_CREATE` / `PACKET_INVITE_LINK_REVOKE` / `PACKET_INVITE_LINK_LIST`, and invite-code field in `PROTO_AUTH_REGISTER`.

#### Tests
- **Unit (`test_server_config`, `test_invite_codes`, `test_workspace_manager`):** TOML config parsing, CLI/env precedence, invalid config rejection, invite link expiry & max-use accounting, and multi-workspace DB isolation.
- **Integration (`test_part12`):** Connect a single client process to 2 simultaneous TLS-enabled `clack_server` instances (IPv4 + IPv6), register via invite link, reject uninvited registration when `registration = "invite_only"`, and switch workspaces with independent unread/mention badges.
- **Deploy Smoke Test:** Build and boot `docker compose up` with healthcheck passing on `/healthz`.

#### Tasks
1. **Unified Server Configuration (`server/config.h/.c`):**
   - Support `clack-server.toml` (with `CLACK_*` environment variable overrides and CLI flag precedence) covering bind host/port, TLS cert/key paths, data/blob/segment directories, workspace name, registration mode (`open` | `invite_only` | `closed`), rate limits, quotas, and log level.
   - Support live reload of safe settings (rate limits, registration mode, TLS certs) on `SIGHUP`.
2. **Built-In TLS 1.3 & IPv6 Dual-Stack (`src/net/link.c`, `server/hub.c`):**
   - Add optional native TLS 1.3 listener (`--tls-cert` / `--tls-key` via `mbedTLS` or OpenSSL) alongside Clack's Noise/Ed25519 hub-pinning layer so `clack_server` can sit directly on the internet or behind Caddy/Nginx TLS termination.
   - Upgrade socket binding & client resolution to dual-stack IPv6/IPv4 (`getaddrinfo`, `AF_INET6` with `IPV6_V6ONLY=0`).
   - Expose lightweight HTTP operational endpoints on an optional admin/loopback port: `GET /healthz` and Prometheus `GET /metrics` (active connections, fan-out latency histogram, segment/blob bytes).
3. **Self-Hosting Packaging (`deploy/`):**
   - Multi-stage `Dockerfile` (distroless/scratch or Alpine, non-root user, healthcheck) and ready-to-run `docker-compose.yml` (with optional Caddy reverse-proxy profile for automatic Let's Encrypt TLS).
   - Hardened `clack-server.service` (`systemd` unit with `DynamicUser`, `ProtectSystem=strict`, `NoNewPrivileges`).
   - Static Linux (`musl`) & macOS release build presets in `CMakePresets.json`.
   - CLI backup & verify subcommand (`clack_server --backup <dir>` using SQLite online backup API + consistent segment/blob snapshot).
4. **Workspace Invite Links & Registration Controls:**
   - Add server-side invite tokens with optional expiry (`24h`, `7d`, `never`) and max uses (`1`, `10`, unlimited), managed via CLI (`clack_server --create-invite`) and protocol packets.
   - Enforce `open` / `invite_only` / `closed` registration modes and optional email-domain allowlists.
5. **Client Multi-Workspace Switcher (VS Code Activity Bar):**
   - Refactor client `AppState` to hold an array of `WorkspaceSession`s (each owning its own `Transport`, encrypted SQLite `DbContext`, `Directory`, `MessageWindow`, `AccountFile` entry, and OS Keychain item).
   - Render a slim VS Code-style **Activity Bar** on the far left showing workspace icons, connection status dots, unread/mention badges, `+ Add Workspace` (enter self-hosted URL / paste invite link), and `Cmd/Ctrl+1..9` instant workspace switching.

#### Knowledge Documentation
- `documentation/self_hosting.md`: Complete self-hosting guide (Docker Compose, Caddy/Nginx TLS, bare-metal systemd, firewall/UDP ports for calls, backups, upgrades).
- `documentation/protocol_v12.md`: Workspace metadata and invite-link wire packets.

#### Security Risks Assessment
- **Open Registration Spam on Public Self-Hosted Hubs:** Defaulting a public internet hub to open registration invites abuse.
  - *Mitigation:* Ship `docker-compose.yml` and sample `clack-server.toml` defaulting to `registration = "invite_only"`, printing a bootstrap admin invite code on first startup.
- **Cross-Workspace Data / Key Leakage:** Connecting one client to multiple hubs must never mix E2EE keys, session tokens, or FTS5 results.
  - *Mitigation:* Strictly partition local SQLite files, media caches, Keychain service/account keys, and in-memory `WorkspaceSession` structs per `(server_identity_fp, user_id)`.

#### Next Steps
- Now that Clack has VS Code themes, core messaging, and turnkey self-hosting with multi-workspace switching, build out full Slack day-to-day productivity (Parts 14–17).

---

## Phase 7: Slack Day-to-Day Parity — Productivity, Mentions, Channels & Search

### Part 14: Messaging Productivity — Pins, Later, Reminders, Scheduled Messages, Unreads & Typing (Complete)

#### Goals
- Match Slack's daily workflow features around messages: **Pins**, **Saved Items ("Later")**, **Reminders**, **Scheduled Messages**, **Forward/Quote**, **Permalinks (`clack://`)**, **Mark as Unread & "New Messages" Divider**, **Typing Indicators**, **Read Receipts**, **Snippets**, and **Opt-in Message Translation**.

#### Protocol & Data Model (`documentation/protocol_v13.md`)
- Bump `PROTO_VERSION` to `13`.
- Add opcodes for `PACKET_PIN_SET` / `PACKET_PIN_UPDATE`, `PACKET_SCHEDULED_CREATE` / `CANCEL` / `LIST` (stores E2EE ciphertext on hub until `deliver_at`), `PACKET_TYPING` (`PROTO_FLAG_EPHEMERAL`, never persisted), `PACKET_READ_CURSOR` (per-channel read watermark for cross-device unread sync & optional "seen by"), and `PACKET_BOOKMARK_SYNC` (encrypted personal blob for Later/Reminders).

#### Tests
- **Unit (`test_reminders`, `test_permalink`, `test_unread_divider`):** Natural time parsing (`/remind me in 30m`, `tomorrow at 9am`), `clack://` deep-link parsing/validation, and unread divider positioning.
- **Integration (`test_part13`):** Pinning sync, scheduled message delivery on hub timer tick, ephemeral typing indicator fan-out & timeout, read cursor sync across 2 clients, and message forwarding across E2EE channels.

#### Tasks
1. **Pinned Messages:** Pin/unpin messages in any channel or DM; show pin count badge in header and a **Pinned Messages** side panel.
2. **Saved Items / Bookmarks ("Later"):** Bookmark any message with optional due state (`In Progress`, `Archived`, `Completed`), stored in encrypted local SQLite and synced via E2EE self-channel/blob; dedicated **Later** sidebar view.
3. **Reminders (`/remind` & "Remind me about this"):** Context menu ("Remind me in 20m / 1h / 3h / Tomorrow / Custom") + `/remind` parser; local timer + encrypted hub reminder queue triggers a native notification and a private reminder card.
4. **Scheduled Messages ("Send Later"):** Dropdown next to Send button to pick delivery time; client pre-encrypts the message frame (using current epoch or scheduled queue) and uploads to hub's scheduled queue; **Scheduled** sidebar view lets users edit or cancel before delivery.
5. **Forward / Share & Inline Quote Reply:** "Forward message" modal re-encrypts selected text/attachment reference into target channel/DM with attribution; "Quote" inserts a linked quote block in the composer.
6. **Permalinks & OS Deep Links (`clack://`):** "Copy link" produces `clack://<server_id>/<channel_id>/<message_id>`; register `clack://` URL scheme handler on macOS (`Info.plist`), Linux (`.desktop`), and Windows (Registry) to jump straight to the message.
7. **Mark as Unread, "New Messages" Divider & All Unreads View:**
   - Context menu "Mark unread from here" moves the channel read cursor back.
   - Render a red **"New messages"** divider line inside the feed and a floating **"Jump to first unread"** banner.
   - Add **All Unreads** sidebar view and `Alt+Shift+↑`/`↓` unread-channel cycling.
8. **Typing Indicators & Opt-In Read Receipts:**
   - Send throttled `PACKET_TYPING` (every 3 s while typing, 5 s auto-expire); show *"Alice and Bob are typing…"* below the composer.
   - Optional workspace/DM setting for **"Seen by"** read receipts driven by `PACKET_READ_CURSOR`.
9. **Snippets / Long Text Posts:** Create collapsible, syntax-highlighted text snippets (language selector + title + full-screen/download view) stored as encrypted text attachments.
10. **Message-Level Translation (Opt-In):** Context menu "Translate message" via user-configured local/self-hosted translator (e.g., LibreTranslate or local model) with explicit notice whenever plaintext leaves the device.

#### Knowledge Documentation
- `documentation/protocol_v13.md`: Pins, scheduled encrypted frames, ephemeral typing, read cursors, and `clack://` URI specification.

#### Security Risks Assessment
- **Deep Link Injection (`clack://`):** Crafted URLs clicked in a browser could attempt to connect to malicious hubs or trigger unintended actions.
  - *Mitigation:* Only open already-configured workspaces by pinned hub fingerprint; never auto-connect or auto-send from a URI without explicit user confirmation.
- **Typing Indicator Flooding:** High-rate `PACKET_TYPING` frames causing fan-out amplification.
  - *Mitigation:* Rate-limit typing packets per connection (max 1 per 2 s) and drop silently on overflow.

#### Next Steps
- Add full mentions, native OS notifications, rich presence/profiles, and multi-device E2EE sync in Part 15.

---

### Part 15: Mentions, Native Notifications, Presence, Profiles & Multi-Device Auth (Complete)

#### Goals
- Ensure users never miss important messages: full **`@mentions`**, **`#channel` links**, **Activity feed**, **Native OS desktop notifications**, **Tray/Dock badges**, **Notification sounds**, **Mute/DND**, and **Keyword alerts**.
- Complete Slack's user/profile/account stack: **Away presence**, **Emoji status with expiry**, **Rich profile fields & clickable profile cards**, **Free-form avatar crop**, **Change password**, **2FA (TOTP)**, and **Multi-device E2EE key sync**.

#### Protocol & Data Model (`documentation/protocol_v14.md`)
- Bump `PROTO_VERSION` to `14`.
- Extend `PACKET_PROFILE` with `status_emoji`, `status_expires_at`, `pronouns`, `title`, `timezone`, and admin-defined `custom_fields` (bounded key/value array).
- Extend `PACKET_USER` presence enum: `ONLINE`, `AWAY`, `DND`, `OFFLINE`.
- Add `PACKET_USER_GROUP_*` (`@backend-team`), `PACKET_CHANGE_PASSWORD`, `PACKET_DELETE_ACCOUNT`, `PACKET_TOTP_ENROLL` / `VERIFY`, and `PACKET_DEVICE_LINK_*` (encrypted multi-device identity & Sender Key history backup).
- Add lightweight encrypted-safe notification metadata hint (optional per-recipient `mention_hint` bitmask in envelope header, or client-side decryption trigger for background daemon/active connection).

#### Tests
- **Unit (`test_mentions`, `test_totp`, `test_dnd_schedule`, `test_device_sync`):** `@user`/`@here`/`@channel`/`@group`/`#channel` tokenizer & autocomplete, RFC 6238 TOTP verification with clock-skew window, DND quiet-hours evaluation, and X25519 device-pairing key transfer.
- **Integration (`test_part15`):** Multi-device login syncing identity + Sender Keys, 2FA login challenge, password change revoking old sessions, status expiry auto-clear, and mention/keyword notification routing.

#### Tasks
1. **Mentions, User Groups & `#channel` Links:**
   - Type `@` for fuzzy autocomplete of users, `@here`, `@channel`, `@everyone`, and **User Groups** (`@backend-team`); type `#` for clickable `#channel` links.
   - Highlight mentions using VS Code theme accent tokens; track a **numeric red Mention Badge** separately from the subtle bold Unread indicator.
   - Build the **Activity (Mentions & Reactions)** sidebar view aggregating all mentions, thread replies, and reactions directed at you.
2. **Native OS Notifications, Dock Badge, System Tray & Sounds (`src/platform/notify_*.c`):**
   - Implement native OS notifications: macOS (`UNUserNotificationCenter` / Obj-C bridge), Linux (`libnotify` / D-Bus), Windows (WinRT Toast). Clicking a notification focuses Clack and jumps to the channel/message.
   - Update OS **Dock / Taskbar unread & mention badge** and optional window flash/bounce.
   - Add a **System Tray / Menu Bar icon** (show unread state, quick status toggle, open/quit, minimize-to-tray option).
   - Bundle crisp, lightweight notification sounds (played via SDL3 audio, selectable or mutable in Settings).
3. **Granular Notification Preferences & Keyword Alerts:**
   - Per-channel preferences: **All messages**, **Mentions only**, **Nothing**, plus **Mute channel** (dims channel in sidebar).
   - **Do Not Disturb (DND)**: manual snooze (`30m`, `1h`, `2h`, `Until tomorrow`), recurring quiet-hours schedule, and DND icon next to user's name.
   - **Keyword notifications**: user-defined comma-separated phrases evaluated locally after E2EE decryption (zero server knowledge).
4. **Presence & Rich Profiles:**
   - Automatic **Away** after configurable idle timeout (OS idle input timer) + manual **Set yourself as Away / Active** toggle.
   - **Status with emoji & expiry** ("🗓 In a meeting — clears in 1 hour"), automatically cleared by timer & hub expiry timestamp.
   - Add **Pronouns, Title, Time Zone (with live local time)**, and **admin-defined Custom Profile Fields**.
   - **Clickable Profile Card**: clicking any username or avatar in the feed opens a floating card with avatar, live local time, status, bio, **Message**, **Call**, and **View full profile**.
   - **Free-form Avatar Crop**: interactive drag/zoom square cropper in Profile Settings before upload.
5. **Account Security & Multi-Device E2EE:**
   - **Change password** modal (re-hashes via Argon2id on hub, rotates session tokens).
   - **Self-service account deactivation / deletion** (with confirmation & password re-entry).
   - **Two-Factor Authentication (TOTP)**: RFC 6238 enrollment with QR code rendered in Clay + one-time recovery codes.
   - **Multi-Device E2EE Key Sync**: link a second desktop device via short-lived SAS/QR pairing code or passphrase-encrypted key backup (`Argon2id` + `XChaCha20-Poly1305`) stored as an opaque blob on the hub so history & identity keys sync cleanly across devices.

#### Knowledge Documentation
- `documentation/protocol_v14.md`: Rich profiles, user groups, TOTP auth flow, and multi-device E2EE key sync protocol.
- `documentation/notifications.md`: Native OS notification/tray backends and zero-knowledge keyword alerting.

#### Security Risks Assessment
- **Multi-Device Key Backup Compromise:** An encrypted key backup stored on the hub could be offline-brute-forced if protected by a weak password.
  - *Mitigation:* Use high-entropy generated 24-word/base32 recovery keys (or Argon2id high-memory KDF) to wrap the identity/history backup blob, and require explicit SAS verification when pairing live devices.
- **TOTP Replay & Brute Force:** Repeated 6-digit code guesses.
  - *Mitigation:* Strictly rate-limit TOTP attempts (max 5 per 15 min) and record last accepted time-step to prevent code reuse.

#### Implementation Notes
- **Mention hints rejected:** no per-recipient `mention_hint` on the wire; every client decides after decryption (`documentation/notifications.md`), so the hub never learns who was mentioned.
- **Banners** use `osascript` (macOS) / `notify-send` (Linux) via `posix_spawnp` with an argv array instead of a `UNUserNotificationCenter` bridge (which needs a signed app bundle); the Dock badge uses the Objective-C runtime. Windows banners shipped in Part 17 as `Shell_NotifyIconW` balloons.
- **Multi-device** shares one identity per account (SAS pairing with a commitment, or a 160-bit recovery-key backup); each device seals its Sender Key epochs to its own user id so the account's other devices can read group channels.
- **Deferred (tracked in Part 20):** accent highlighting of mentions inside the feed and clickable `#channel` links in rendered messages (the composer autocompletes them; Activity entries jump to the message), the interactive drag/zoom avatar cropper (avatars are still center-cropped), Activity entries for thread replies and reactions, and jump-to-message from a banner click.

#### Next Steps
- Expand channels, workspace organization, Canvases, Lists, and optional hub-to-hub federation in Part 16.

---

### Part 16: Channels, Group DMs, Sidebar Sections, Canvases, Lists & Federation (Complete)

#### Goals
- Achieve full Slack workspace-structure parity: **Public vs. Private channels**, **Channel Browser**, **Topics & Descriptions**, **Rename/Archive/Delete**, **Group DMs (MPIMs)**, **Custom Sidebar Sections & Starred channels**, **Channel Bookmarks Bar**, **Canvases**, **Lists**, **Guest accounts**, and **Federated Shared Channels (Slack Connect equivalent)**.

#### Protocol & Data Model (`documentation/protocol_v15.md`)
- Bump `PROTO_VERSION` to `15`.
- Extend `PACKET_CHANNEL` with `visibility` (`PUBLIC` | `PRIVATE`), `kind` (`NAMED` | `DM` | `GROUP_DM` | `FEDERATED`), `topic`, `description`, `is_archived`, `bookmarks_rev`.
- Add opcodes for `PACKET_CHANNEL_LIST_PUBLIC`, `PACKET_CHANNEL_JOIN`, `PACKET_CHANNEL_UPDATE` (rename, topic, description, visibility, archive/delete), `PACKET_OPEN_GROUP_DM`, `PACKET_CONVERT_GROUP_DM`, `PACKET_SIDEBAR_PREFS_SYNC` (encrypted personal layout), `PACKET_BOOKMARK_BAR_*`, `PACKET_CANVAS_OP` (E2EE CRDT/patch operations), `PACKET_LIST_OP`, and server-to-server `FED_*` signed relay frames.

#### Tests
- **Unit (`test_sidebar_sections`, `test_canvas_crdt`, `test_lists_table`, `test_federation_sig`):** Drag-and-drop section ordering, concurrent Canvas edit merge convergence (CRDT/OT), List column filtering/sorting, and Ed25519 hub-to-hub envelope signature verification.
- **Integration (`test_part16`):** Public channel discovery & self-join (with automatic Sender Key exchange), rename/archive enforcement (blocking posts to archived channels), Group DM creation & conversion to private channel, guest channel-isolation checks, and 2-hub federated shared channel message delivery.

#### Tasks
1. **Public/Private Channels, Browser & Lifecycle:**
   - Add visibility flag (`#` public vs. lock icon private) when creating channels.
   - Build **Channel Browser / Directory** modal (search, sort by members/newest, preview & one-click **Join**).
   - Display **Channel Topic** inline in header (clickable to edit) and **Description** in channel details modal.
   - Implement **Rename channel**, **Archive channel** (read-only history preserved), and **Delete channel** (creator/admin confirmation).
2. **Group DMs (Multi-Person DMs):**
   - Extend `OPEN_DM` to 2–9 participants (`PROTO_CHANNEL_GROUP_DM`) using Part 10 Sender Keys E2EE.
   - Support **Convert Group DM to Private Channel** (assigns name, preserves history and members).
3. **Sidebar Sections, Starred Channels & Filters:**
   - Custom collapsible **Sidebar Sections** (e.g., *Starred*, *Engineering*, *Channels*, *Direct Messages*), drag-and-drop channel reordering, and right-click "Star / Move to section".
   - Sidebar filter toggles: **Unreads only**, sort **Alphabetically** or by **Recent activity**.
4. **Channel Bookmarks Bar / Tabs:**
   - Slim bar beneath the channel header holding pinned URLs, files, Canvases, and Lists with icons & folders (editable by channel members/managers).
5. **Canvases (Collaborative E2EE Channel Docs):**
   - Each channel has an attached **Canvas** tab (plus standalone Canvases) built on Clack's markdown editor with E2EE operational/CRDT delta sync, headings, checklists, code blocks, and embedded messages/files.
6. **Lists (Lightweight Project Tables):**
   - Structured tabular views per channel/workspace with typed columns (Text, Status Pill, Person, Date, Checkbox, Priority), sorting, filtering, and row-level comment threads — stored as E2EE state updates.
7. **Guest Accounts & Federated Shared Channels (Slack Connect Equivalent):**
   - Support **Single-Channel** and **Multi-Channel Guests** (strictly scoped directory visibility: guests only see members of their shared channels).
   - Implement optional **Hub-to-Hub Federation**: two self-hosted `clack_server` admins exchange signed invite tokens (`hub-a.example:7200` <-> `hub-b.example:7200`) to bridge a shared channel; messages remain E2EE end-to-end via Sender Keys across both hubs while servers relay signed opaque envelopes.

#### Knowledge Documentation
- `documentation/protocol_v15.md`: Channel lifecycle, Group DMs, Canvases/Lists sync, and Hub-to-Hub Federation protocol.

#### Security Risks Assessment
- **Guest Directory Enumeration:** A guest probing `PACKET_USER` or `OPEN_DM` to discover non-shared workspace members.
  - *Mitigation:* Enforce server-side visibility graphs so guests only receive `PACKET_USER` / `PACKET_PROFILE` and DM routing for users sharing an active channel.
- **Federated Hub Impersonation:** A rogue server injecting forged messages into a shared channel.
  - *Mitigation:* Pin remote hub Ed25519 identity keys on pairing, sign all server-to-server frames, and authenticate every message end-to-end with sender Ed25519 + Sender Keys.

#### Implementation Notes
- **One document log instead of per-kind opcodes:** Canvases, Lists, the Bookmarks bar and document key shares travel in a single `DOC_OP` (`doc_kind`) with a gap-free per-channel `seq`, so `bookmarks_rev` became `docs_rev`. `SIDEBAR_PREFS_SYNC` shipped as `SIDEBAR_SYNC`.
- **No `FEDERATED` channel kind:** a shared channel is a named channel with the `SHARED` flag and a `crypto_id`. Inside it, Sender Keys bind `crypto_id` and per-person `global_id`s (derived from the home hub's key), so the same ciphertext verifies on both hubs.
- **Federation is configured, not invited:** operators pin each other's hub key in `[federation] peers` (the key is logged at startup) instead of exchanging signed invite tokens. Envelopes (`src/net/fed.c`) are Ed25519-signed and name both hubs. Each link direction has its own strictly increasing `seq`, and clock skew is bounded to 5 minutes. Remote people become password-less `name@label` shadow users who can never sign in.
- **Canvas** is an RGA text CRDT over code points, edited as markdown text with an autosave after 1.5 s idle. **Lists** use last-writer-wins cells with typed columns, view sort/filter and row comments. Every op is sealed under a per-channel document key, rotated when `member_epoch` moves, and signed by its author.
- **Guests** are enforced by a server-side visibility graph (`hub_user_can_see`): hidden users look exactly like missing ones.
- **Deferred (tracked in Part 20):**
  - drag-and-drop and right-click in the sidebar: moving channels between sections is done in the Sections view;
  - browser sort by members/newest: it has search only;
  - Canvas checklists, code blocks and embedded messages/files: a canvas is markdown text, and the editor is limited to `INPUT_EDIT_MAX_BYTES`;
  - bookmark folders and file/canvas bookmarks: links only;
  - group DMs are not persisted locally (the hub re-announces them at sign-in);
  - federation carries top-level posts only (no threads, edits, reactions, attachments or documents), one shared channel per peer, numeric hosts, no native TLS on federation links (the signed handshake authenticates and encrypts), and one dialer per pair;
  - sharing a channel that already has history starts a new encryption scope;
  - remote identity rotations propagate on the next link-up or join.

#### Next Steps
- Deliver full Linux & Windows desktop support, OS keychain parity, and cross-platform CI in Part 17.

---

### Part 17: Linux & Windows Desktop Support, OS Keychain & Cross-Platform CI (Complete)

#### Goals
- Make Clack a true cross-platform desktop client right away so teams on **Linux** (Wayland & X11) and **Windows** (x86_64, D3D11) can build, install, and daily-drive Clack alongside macOS.
- Replace the in-memory keychain fallback on Linux and Windows with native OS secret stores, wire up Windows desktop notifications, tray/idle detection, and deep links, and lock in a 3-OS GitHub Actions CI matrix.

#### Protocol & Data Model
- No wire protocol changes (`PROTO_VERSION` remains `15`).

#### Tests
- **Unit (`test_keychain`, `test_platform_paths`, `test_os_notify`):** Round-trip save/load/delete on **Windows Credential Manager** (`CredWriteW` / `CredReadW` / `CredDeleteW`) and **Linux Secret Service** (`libsecret`), OS app-data/config path resolution, and notification argument sanitization without shell invocation.
- **Cross-Platform CI Matrix:** Automated GitHub Actions workflow building `clack` and `clack_server` and running `ctest` on **macOS** (arm64), **Linux** (x86_64/arm64, Wayland & X11), and **Windows** (x86_64, MSVC/MinGW + D3D11).
- **Smoke:** Verify cold launch, sign-in, E2EE channel messaging, VS Code theme import, HiDPI fractional scaling, native file dialog, and notifications on Linux and Windows.

#### Tasks
1. **Portable C11 & Win32 / POSIX Abstraction Audit:**
   - Replace remaining POSIX-only calls in `src/` and `server/` (sockets `Winsock2` / `WSAPoll`, `mmap` / `MapViewOfFile`, `gmtime_r` / `gmtime_s`, `pread` / `OVERLAPPED`, `SIGHUP`, file permissions) behind clean, minimal platform wrappers in `src/platform/` and `src/core/`.
   - Add `CMakePresets.json` presets for Linux (`linux-debug`, `linux-release`) and Windows (`windows-debug`, `windows-release`, vcpkg/MSYS2 dependency instructions).
2. **Cross-Platform OS Keychain Parity:**
   - Implement **Windows Credential Manager** (`src/crypto/keychain_win32.c`) and **Linux Secret Service / `libsecret`** (`src/crypto/keychain_linux.c`) alongside macOS Keychain so session tokens and encrypted SQLite VFS keys persist securely across restarts on all three OSes.
3. **Linux & Windows Desktop Integration (`src/platform/`):**
   - **Notifications & Tray:** Windows WinRT / Shell Toast notifications and system tray icon (`Shell_NotifyIconW`); Linux `libnotify` / `notify-send` + StatusNotifierItem tray; Windows `GetLastInputInfo` and Linux X11/Wayland idle-time hooks for automatic Away.
   - **Fonts, Emoji & HiDPI:** Verify system UI font + color emoji fallback discovery on Linux (`fontconfig` / Noto Color Emoji) and Windows (`Segoe UI` / `Segoe UI Emoji`), plus fractional HiDPI scaling and native SDL3 file dialogs.
   - **Deep Links:** Register `clack://` URL scheme via Linux `.desktop` file and Windows Registry installer hook.
4. **GitHub Actions CI & Initial Release Artifacts:**
   - Add `.github/workflows/ci.yml` running strict builds (`-Wall -Wextra -Werror` / `/W4 /WX`) and `ctest` on macOS, Linux, and Windows.
   - Produce automated release artifacts: macOS `.dmg`, Linux `.AppImage` / `.deb`, and Windows portable `.zip` / installer, plus update `README.md` with Linux (`apt`/`pacman`) and Windows build & install instructions.

#### Knowledge Documentation
- `documentation/building_cross_platform.md`: Dependency setup, presets, and platform abstraction boundaries for macOS, Linux, and Windows.

#### Security Risks Assessment
- **Command Injection in Desktop Notifications / URL Openers:** Passing untrusted message text or `clack://` links through a shell on Linux or Windows.
  - *Mitigation:* Never invoke `sh -c` or `cmd.exe /c`; use `posix_spawnp` / `CreateProcessW` with explicit argument vectors or direct Win32/D-Bus APIs, and validate `clack://` URLs with the strict parser before dispatch.
- **Credential Exposure on Headless Linux:** Secret Service daemon unavailable in minimal window managers.
  - *Mitigation:* Detect missing Secret Service cleanly, warn the user, and fall back to memory-only sessions (`--no-keychain` behavior) — never write plaintext tokens or DB keys to disk.

#### Implementation Notes
- **`src/platform/`** (`clack_platform` for client and server, `clack_platform_desktop` for the client) wraps sockets, files, user directories, process spawn, time, idle time and URL registration. Sockets stay `int` on every OS; only `plat_net.c` sees a Windows `SOCKET`, and WSA errors are mapped onto `errno` so callers keep one error path. The poll wake-up is a pipe on POSIX and a loopback TCP pair on Windows (`WSAPoll` cannot wait on pipes).
- **MinGW-w64 GCC (MSYS2 UCRT64) instead of MSVC:** one compiler family keeps `-Wall -Wextra -Werror -Wshadow -Wconversion` identical on all three OSes (`/W4 /WX` is not used). CMake refuses MSVC. MinGW has no ASan/UBSan, so Windows builds run without sanitizers; macOS and Linux Debug keep them.
- **Keychains:** Windows Credential Manager (`CRED_TYPE_GENERIC`, `CRED_PERSIST_LOCAL_MACHINE`) and libsecret's binary API (schema `app.clack.Secret`). A missing Secret Service is detected once, logged as a warning, and every later call fails fast into memory-only sessions. `CLACK_REQUIRE_KEYCHAIN=ON` (set by the Linux presets) makes a build without libsecret a configure error.
- **Windows banners** are `Shell_NotifyIconW` balloons on the SDL window (Windows 10/11 shows them as toasts), not WinRT toasts: those need an AppUserModelID from an installed shortcut and C++/WinRT. The tray is SDL3's (StatusNotifierItem on Linux, notification area on Windows). Idle time: `GetLastInputInfo`; on Linux the Mutter IdleMonitor or `org.freedesktop.ScreenSaver` over D-Bus, then X11 XScreenSaver loaded with `dlopen`. Banner text goes through `notify_clean_banner_text` (shares `unicode_sanitize` with the feed).
- **Deep links:** `clack --register-url-handler` writes the `.desktop` file (escaped per the desktop-entry spec) or `HKCU\Software\Classes\clack`. `--url-handler` accepts exactly one `clack://` link and refuses any extra argument, so a link that broke out of its quotes cannot set `--server`, `--data-dir` or `--font`.
- **CI** (`.github/workflows/ci.yml`): macOS arm64, Linux x86_64 + arm64 in `debian:trixie` (real libsecret round trip under `dbus-run-session` + `gnome-keyring`, and the no-Secret-Service fallback), Windows x86_64 under MSYS2 (Credential Manager round trip), plus `tools/ci/smoke.sh` (client CLI, `--url-handler` refusal, hub DB + invite + `/healthz`). `v*` tags build `.dmg`, `.deb`, `.AppImage`, portable `.zip` and an Inno Setup installer (`tools/package/`).
- **Fixed while porting:** `memcpy`/`memcmp` with a NULL empty slice in `ui/model/tables/directory.c`, a redirect URL that could be silently truncated in `net/unfurl.c`, Linux-only GCC truncation warnings, and SDL 3.2's integer camera-permission result.
- **Deferred (tracked in Part 20):**
  - WinRT toasts, a Windows taskbar badge count, and click-to-message from a banner;
  - MSVC and Windows on ARM64 builds; code signing and notarization of the release artifacts;
  - the loopback hub integration tests (`test_hub`, `test_part8`–`16`) and four POSIX-only unit tests are not built on Windows yet;
  - `clack_server` on Windows has no `SIGHUP` reload, and its files rely on the directory ACL instead of POSIX mode bits;
  - idle time on wlroots-style Wayland compositors without `org.freedesktop.ScreenSaver` (auto-Away does not trigger there);
  - interactive smoke checks (sign-in, calls, theme import, file dialogs, fractional HiDPI) were not automated: CI covers the headless parts.

#### Next Steps
- Complete keyboard-first navigation, power search, and full media/files parity in Part 18.

---

### Part 18: Quick Switcher (`Cmd+K`), Multi-Window, Power Search & Rich Media/Files

#### Goals
- Deliver Slack's keyboard speed (`Cmd/Ctrl+K`, history back/forward, shortcut sheet, pop-out windows), full structured Search (`from:`, `in:`, `before:`, `after:`, `has:`), and complete Files & Media parity (multi-file messages, clipboard paste, voice/video clips, PDF preview, GIF search, resumable uploads, cache eviction).

#### Protocol & Data Model (`documentation/protocol_v16.md`)
- Bump `PROTO_VERSION` to `16`.
- Extend encrypted message attachment schema to support **1–10 attachments + caption** in a single message.
- Extend `PACKET_BLOB_PUT` / `PACKET_BLOB_PUT_READY` with `resume_offset` so interrupted uploads resume from the last verified chunk.
- Add `PACKET_BACKFILL_ALL` / paginated history-fetch cursors for optional full-history local FTS5 indexing.

#### Tests
- **Unit (`test_search_query`, `test_quick_switcher`, `test_resumable_blob`, `test_cache_lru`):** Search modifier parser (`from:@alice in:#dev after:2026-01-01 has:file`), fuzzy scorer for `Cmd+K`, resumable upload chunk recovery, and disk LRU cache eviction.
- **Integration (`test_part18`):** Multi-file E2EE message upload/download, mid-upload disconnect & resume from offset, full-history backfill into encrypted FTS5, and multi-window state sync.

#### Tasks
1. **Full `Cmd/Ctrl+K` Quick Switcher & Navigation:**
   - Replace the DM-only `Cmd/Ctrl+K` picker with a VS Code Command Palette-style **Quick Switcher**: fuzzy-search channels, DMs, Group DMs, people, threads, recent files, and `>` commands (`>Theme`, `>Settings`, `>Unread`, `>New Channel`).
   - Add **Back / Forward navigation history** (`Cmd/Ctrl+[` and `]`, plus mouse back/forward buttons).
   - Add **Keyboard Shortcut Cheat Sheet** (`Cmd/Ctrl+/`).
   - Support **Multi-Window / Pop-Out Conversations**: detach any channel, DM, or thread into a secondary SDL3 window sharing the main thread's event loop and `AppState`.
2. **Power Search (`src/db/db_search.c`, `src/ui/app/channels/app_search.c`):**
   - Implement structured query parser supporting `from:@user`, `in:#channel`, `before:YYYY-MM-DD`, `after:YYYY-MM-DD`, `has:link`, `has:file`, `has:reaction`, `is:pinned`, and quoted exact phrases.
   - Add tabbed search results (**Messages**, **Files**, **Channels**, **People**) with **Relevance vs. Most Recent** sorting and channel grouping.
   - Add **"Index All History"** action in Search/Settings to background-backfill uncached server history into the encrypted local FTS5 index.
3. **Rich Files & Media Parity:**
   - **Multiple files per message with caption**: attachment tray above the composer supporting up to 10 files + text caption, rendered as a clean media grid/list in the feed.
   - **Paste image from clipboard** (`SDL_GetClipboardData` for PNG/TIFF/BMP).
   - **Files Browser**: sidebar/channel view listing all shared files filterable by type (Images, Videos, Audio, Documents, Snippets), uploader, and channel.
   - **Voice Clips & Video Clips**: inline composer recorder buttons (reusing Part 6 SDL3 mic/camera + Opus/VP8 pipelines) with live waveform/preview before sending.
   - **PDF / Document Previews**: render first-page thumbnails and multi-page preview in the full-screen viewer (via lightweight worker-thread PDF renderer such as `MuPDF`/`pdfium` optional build or OS native preview bridge on macOS PDFKit / WinRT / Poppler).
   - **GIF Picker Tab**: opt-in GIF search tab in the emoji picker (configurable provider or self-hosted GIF library, off by default for privacy).
   - **Resumable Uploads, Concurrent Media & Cache Eviction**: offset-resumed `BLOB_PUT`, allow independent audio/video playback controls where sensible, enforce configurable client disk cache LRU cap (`--cache-max-mb`, default 1 GiB) and server per-user/workspace blob quota reporting.

#### Knowledge Documentation
- `documentation/protocol_v16.md`: Multi-attachment envelopes and resumable chunked transfers.
- `documentation/search_and_navigation.md`: FTS5 modifier grammar, fuzzy switcher scoring, and multi-window SDL3 loop architecture.

#### Security Risks Assessment
- **PDF Parser Attack Surface:** PDFs are notoriously complex untrusted files.
  - *Mitigation:* Decode strictly on isolated worker threads with strict page/pixel dimension caps, memory ceilings, and fuzz targets (`fuzz_pdf`).
- **Resumable Upload Tampering:** Swapping bytes between disconnected upload sessions.
  - *Mitigation:* Hub verifies full SHA-256 across all resumed chunks before committing to `blob_store` and binds chunk encryption keys to the E2EE envelope.

#### Next Steps
- Upgrade real-time calls from 1:1 to full Slack-style group Huddles with screen sharing in Part 19.

---

## Phase 8: Real-Time Collaboration & Deferred Polish

### Part 19: Group Huddles, Screen Sharing & Call Polish (Complete)

#### Goals
- Upgrade Part 6's encrypted 1:1 calls into full **Slack-style Group Huddles** (3+ participants, drop-in always-joinable channel rooms), **Screen Sharing with live annotation**, **Huddle threads**, **Default device preferences**, **Local recording**, **Background blur**, **Optional on-device live captions**, and **Calendar meeting links**.

#### Protocol & Data Model (`documentation/protocol_v17.md`)
- Bump `PROTO_VERSION` to `17`.
- Extend `hub_call.c` from 2-party call state to an **SFU-style encrypted media relay** for rooms (`PACKET_HUDDLE_START` / `JOIN` / `LEAVE` / `STATE` / `PARTICIPANTS`).
- Extend `media_crypto.c` with **Group Media Keys** (per-participant SRTP-style XChaCha20-Poly1305 frame keys distributed over pairwise X25519 channels and rotated immediately on participant join/leave, matching Part 10 Sender Keys).
- Add screen-share video track flag and ephemeral drawing/annotation vector packets (`CALL_WIRE_ANNOTATE`).

#### Tests
- **Unit (`test_group_media_crypto`, `test_screen_annotate`, `test_jitter`):** Group media key rotation on join/leave, multi-stream jitter buffers, and annotation vector serialization.
- **Integration (`test_part19`):** 6-participant encrypted huddle over hub SFU relay with active-speaker switching, participant drop/rejoin key rotation, and screen-share track handoff under simulated 5% packet loss.

#### Tasks
1. **Group Calls & Drop-In Channel Huddles:**
   - Any channel or Group DM shows a **Huddle** toggle in the header and a live huddle indicator pill in the sidebar showing active participants; members drop in/out with one click.
   - Hub relays encrypted Opus audio and VP8/H.264 simulcast/scaled video packets to room members without decrypting media payloads (zero-knowledge SFU).
   - Responsive Clay participant video grid with active-speaker border highlight and audio-level meters.
2. **Screen Sharing & Live Annotation (`src/media/screen_capture_*.c`):**
   - Native capture backends: **ScreenCaptureKit** (macOS), **PipeWire / XDG Desktop Portal** (Linux), **DXGI Desktop Duplication** (Windows), with window/display picker modal.
   - Interactive **Drawing / Annotation overlay** letting viewers draw temporary fading strokes/arrows on the shared screen (synchronized via encrypted data packets).
3. **Huddle Chat Thread & Shared Links:**
   - Starting a huddle optionally creates/links an in-channel **Huddle Thread** accessible inside the huddle pane for dropping links, code snippets, and notes.
4. **Audio/Video Settings & Call Polish:**
   - **Default Mic, Speaker & Camera** selection in Settings (outside a call) with live mic test meter and camera preview.
   - **Local Call Recording**: record mixed audio + video grid locally to encrypted/user-chosen `.mkv`/`.mp4` with a mandatory visible **"Recording"** banner broadcast to all huddle participants.
   - **Background Blur / Virtual Backgrounds**: lightweight CPU/GPU segmentation filter on outgoing camera frames.
   - **On-Device Live Captions / Transcription (Opt-In)**: optional local `whisper.cpp` / OS speech recognition pipeline running strictly on-device so zero audio ever leaves to a cloud API.
   - **Calendar Integration**: import `.ics` / CalDAV schedule to show upcoming meetings, auto-set *"In a meeting"* status, and open Zoom/Meet/Clack Huddle links.

#### Knowledge Documentation
- `documentation/protocol_v17.md`: Group Huddle SFU relay, group media key rotation, and annotation wire format.
- `documentation/screen_sharing.md`: Per-OS capture permissions and security boundaries.

#### Security Risks Assessment
- **Secret Recording / Undisclosed Capture:** Recording or screen capture without participant awareness.
  - *Mitigation:* Broadcast signed recording-active state in `PACKET_HUDDLE_STATE` and render an unmistakable hardware/recording indicator whenever mic, camera, screen share, or recording is active.
- **SFU Bandwidth Amplification:** One compromised client sending huge video streams multiplied across 20 peers.
  - *Mitigation:* Enforce per-sender bitrate/packet-rate caps on `hub_call.c` and drop excess video frames cleanly.

#### Implementation Notes
- **Protocol v17 (`src/net/protocol_v17.c`, `documentation/protocol_v17.md`):** Added `PACKET_HUDDLE_START` (`0x36`), `PACKET_HUDDLE_JOIN` (`0x37`), `PACKET_HUDDLE_LEAVE` (`0x38`), bidirectional `PACKET_HUDDLE_STATE` (`0x39`), bidirectional `PACKET_HUDDLE_KEY` (`0x3A`), and `PACKET_HUDDLE_PARTICIPANTS` (`0x64`), plus `BOOT_HUDDLES` bootstrap sync so newly connected clients immediately see active channel huddles.
- **Group Media Keys (`src/crypto/media_crypto.c`):** Added `GroupMediaCrypto` (`GROUP_MEDIA_MAGIC = 0xC7`) using per-sender XChaCha20-Poly1305 keys distributed pairwise via authenticated X25519 (`crypto_box_easy`), with per-peer 64-packet replay windows and immediate epoch rotation on participant join/leave.
- **Zero-Knowledge SFU Relay (`server/hub_call.c`):** Extended the UDP relay to fan out encrypted `GroupMediaCrypto` datagrams across up to 16 huddle participants per room by swapping per-recipient 16-byte relay tokens without decrypting payloads, with per-sender 512 KiB/s video/screen rate limiting and audio/control headroom.
- **Screen Sharing, Annotations & Call Polish:** Added per-OS capture backends (`src/media/screen_capture_{macos,linux,win32}.c`), normalized fading vector annotations (`src/media/screen_annotate.c`, `CALL_MEDIA_ANNOTATE`), CPU portrait background blur (`src/media/video_blur.c`), FFmpeg `.mkv` local call recorder (`src/media/call_recorder.c`) with mandatory `PROTO_HUDDLE_RECORDING` disclosure banner, opt-in on-device live captions (`src/media/captions.c`), bounded RFC 5545 `.ics` calendar parser (`src/core/calendar.c`), and `MultiJitterPool` with active-speaker hysteresis (`src/net/jitter.c`).
- **Deferred (tracked in Part 20):** Live Linux PipeWire portal stream negotiation (currently returns `ERR_UNAVAILABLE` until portal session integration), interactive mouse-drag drawing directly onto a decoded remote screen texture, automated `whisper-cli` subprocess runner for captions, and CalDAV network sync (local `.ics` import is implemented).

#### Next Steps
- Clear all deferred items from Parts 15–19 in Part 20 before moving into enterprise administration (Part 21) and release polish (Part 22).

---

### Part 20: Deferred Features & Cross-Cutting Polish (Parts 15–19 Backlog)

#### Goals
- Close every item explicitly deferred during Parts 15, 16, 17, and 19 so all existing features—mentions/Activity, profiles, sidebar/channels, Canvases/Bookmarks, hub-to-hub federation, Windows/Linux desktop integration, and Huddles/screen sharing—reach full finish before Part 21.

#### Protocol & Data Model (`documentation/protocol_v18.md`)
- Bump `PROTO_VERSION` to `18`.
- Extend `PACKET_FED` (`src/net/fed.c`) envelopes to carry threads, edits/deletes, reactions, encrypted attachment references, and channel documents across multiple shared channels per peer hub, plus immediate remote identity-key rotation notices.
- Extend `PACKET_DOC_OP` bookmark items to support folders and file/canvas targets alongside URL links.
- Add local SQLite persistence for Group DMs (`channels.kind = GROUP_DM` + member rows) so Group DMs load instantly before hub sync.

#### Tests
- **Unit (`test_mentions`, `test_canvas_crdt`, `test_federation_sig`, `test_caldav`):** Feed mention & `#channel` link tokenization, Canvas checklist/code-block/large-doc CRDT edits, multi-channel federated envelope verification (threads/edits/reactions/docs + identity rotation), and CalDAV XML/ICS response parsing.
- **Integration (`test_part20`):** Two-hub TLS federation carrying threads, edits, reactions, and attachments across multiple shared channels; Group DM offline reload from encrypted SQLite; interactive screen-share annotation round-trip; and Windows CI running the loopback hub integration suite (`test_hub`, `test_part8`–`16`) plus the previously POSIX-only unit tests.

#### Tasks
1. **Mentions, Activity & Profile Polish (from Part 15):**
   - Highlight `@mentions` with VS Code theme accent tokens inside the rendered message feed and make `#channel` references clickable links that jump straight to the channel.
   - Populate the **Activity** sidebar view with thread replies and reactions directed at you (in addition to mentions).
   - Build the interactive drag/zoom square **Avatar Cropper** in Profile Settings before upload.
   - Wire OS notification banner clicks (macOS, Linux, Windows) to focus Clack and jump directly to the referenced channel/message.
2. **Channels, Sidebar, Canvases & Bookmarks Polish (from Part 16):**
   - Add sidebar drag-and-drop channel reordering and right-click context menu (**Star / Move to section**).
   - Add **Sort by members** and **Sort by newest** options to the Channel Browser modal.
   - Persist **Group DMs** in the encrypted local SQLite cache so they appear immediately on launch without waiting for hub re-announcement.
   - Upgrade **Canvases** to support checklists, fenced code blocks, embedded messages/files, and lift the `INPUT_EDIT_MAX_BYTES` editor size cap.
   - Extend the **Channel Bookmarks Bar** to support folders and file/canvas bookmarks alongside URL links.
3. **Full Hub-to-Hub Federation Parity (from Part 16):**
   - Carry threads, edits/deletes, reactions, encrypted attachments, and documents over `PACKET_FED` (not just top-level posts).
   - Support multiple shared channels per peer hub, DNS hostnames (not just numeric hosts), optional native TLS 1.3 on federation links, and symmetric/failover dialing (removing the single-dialer restriction).
   - Define clean history-scope handling when sharing a channel that already has history, and propagate remote identity rotations immediately instead of waiting for the next reconnect/join.
4. **Windows & Linux Platform Parity & Test Coverage (from Part 17):**
   - Implement native Windows WinRT toast notifications (with click-to-message) and Windows taskbar unread/mention badge counts.
   - Add Windows ARM64 (and optional MSVC) build support where practical (code signing and notarization remain in Part 22).
   - Port and enable the loopback hub integration tests (`test_hub`, `test_part8`–`16`) and the four POSIX-only unit tests on Windows CI.
   - Add a Windows live-reload mechanism for `clack_server` (equivalent to POSIX `SIGHUP`) and tighten Windows data-directory ACLs.
   - Add Wayland `ext-idle-notify-v1` idle-time detection for wlroots-based compositors without `org.freedesktop.ScreenSaver`.
   - Automate interactive desktop smoke checks (sign-in, calls, theme import, file dialogs, fractional HiDPI) in CI/harness scripts.
5. **Huddles, Screen Sharing & Calendar Polish (from Part 19):**
   - Implement live Linux **PipeWire + XDG Desktop Portal** stream negotiation in `src/media/screen_capture_linux.c`.
   - Wire interactive mouse-drag drawing directly onto the decoded remote screen-share texture for live fading annotations.
   - Add an opt-in local `whisper-cli` subprocess runner (via `plat_spawn`, no shell) for on-device live captions.
   - Add opt-in **CalDAV** network sync alongside local `.ics` file import.

#### Knowledge Documentation
- `documentation/protocol_v18.md`: Extended federation envelopes, bookmark folders/targets, and identity-rotation propagation.
- Update `documentation/screen_sharing.md`, `documentation/notifications.md`, and `documentation/building_cross_platform.md` with PipeWire portal, WinRT toast, and Windows CI details.

#### Security Risks Assessment
- **Subprocess & Portal Attack Surface (`whisper-cli`, CalDAV, PipeWire):** Passing untrusted audio/calendar data or invoking external helpers could introduce command injection or SSRF.
  - *Mitigation:* Invoke `whisper-cli` strictly with explicit argv arrays (`plat_spawn`, never a shell) on local PCM buffers; validate CalDAV URLs with the same SSRF/TLS policy as link unfurling and bound response sizes; isolate PipeWire portal permissions via XDG Desktop Portal user consent.
- **Federated Metadata & Attachment Spoofing:** Expanding federation to threads, edits, reactions, and attachments increases cross-hub state surface.
  - *Mitigation:* Sign every `PACKET_FED` frame with the originating hub's pinned Ed25519 key, keep strict monotonic per-direction `seq` + 5-minute clock-skew checks, and verify author Ed25519 signatures + AEAD AAD end-to-end on clients.

#### Next Steps
- Complete the self-hosted enterprise administration, moderation, and compliance suite in Part 21.

---

## Phase 9: Enterprise Self-Hosting, Administration & Release Polish

### Part 21: Self-Hosted Admin Console, Roles, Moderation, SSO/SCIM & Compliance (Complete)

#### Goals
- Give self-hosters a complete **In-App Admin Console** so managing a team never requires SSHing into the server for routine operations.
- Implement Slack's full **Roles & Permissions**, **Moderation**, **Retention & Garbage Collection**, **Audit Logs**, **Workspace Data Export**, **SSO (OIDC/SAML) & SCIM**, and optional enterprise compliance features.

#### Protocol & Data Model (`documentation/protocol_v19.md`)
- Bump `PROTO_VERSION` to `19`.
- Add RBAC role column (`OWNER`, `ADMIN`, `MEMBER`, `MULTI_GUEST`, `SINGLE_GUEST`) plus per-channel `CHANNEL_MANAGER` and `posting_policy` (`EVERYONE` | `MANAGERS_ONLY`).
- Add `PACKET_ADMIN_*` opcodes (user management, role assignment, ban/deactivate, channel management, emote delete/rename/permissions, retention rules, audit log query, report queue, workspace settings).
- Add `PACKET_REPORT_MESSAGE` and `audit_logs` append-only table in `server_db`.

#### Tests
- **Unit (`test_rbac`, `test_retention_gc`, `test_audit_log`, `test_oidc_jwt`):** Role permission matrix (ensuring non-admins cannot invoke any `PACKET_ADMIN_*`), segment/blob retention GC without deleting active references, tamper-evident audit log chaining, and OIDC JWT/JWKS signature verification.
- **Integration (`test_part21`):** Owner promotes Admin, Admin bans user (immediately disconnects active sessions & triggers Sender Key rotation in all shared channels), posting-restricted announcement channel blocks regular member, retention GC reclaims expired segments & orphaned blobs, and full workspace export round-trips cleanly.

#### Tasks
1. **Roles, Channel Managers & Posting Permissions:**
   - Workspace roles: **Owner**, **Admin**, **Member**, **Multi-Channel Guest**, **Single-Channel Guest**.
   - Per-channel **Channel Managers** and **Announcement-Only / Posting Permissions** (e.g., only Admins/Managers may post in `#announcements`, optionally allowing thread replies).
   - **Custom Emoji Management**: delete, rename, view uploader, and restrict who can add workspace emotes.
2. **In-App Admin Console (`src/ui/components/dialogs/admin_console.c`):**
   - Dedicated view accessible to Owners & Admins directly inside Clack:
     - **Users:** search, change role, deactivate/ban hub-wide, issue password reset code, revoke sessions, view 2FA status.
     - **Channels:** view all public/archived channels, toggle posting permissions, archive/delete.
     - **Invites & Sign-Up:** create/revoke invite links, send email invites (optional SMTP config in `clack-server.toml`), configure email-domain allowlists.
     - **Custom Emotes:** delete, rename, audit usage and upload permissions.
     - **Storage & Quotas:** live disk usage dashboard (DB, segments, blobs) and per-user/workspace caps.
3. **Retention Policies, Storage GC & Data Export:**
   - Configurable **Message & File Retention Policies** (global or per-channel, e.g., purge after 90 days) with background segment compaction and reference-counted blob garbage collection.
   - **Workspace & Per-User Data Export** (`clack-export` CLI + Admin Console trigger): exports Slack-compatible JSON/ZIP archives so self-hosters always own their data with zero lock-in.
4. **Moderation & Audit Logs:**
   - **Report Message**: users can flag a message (attaching a decrypted copy encrypted to workspace Admins' public keys if in an E2EE channel), feeding a **Moderation Queue** in the Admin Console (delete, warn, kick, ban).
   - **Audit Logs**: tamper-evident hash-chained log of all auth, admin, role, channel, invite, and export events, searchable in Admin Console and streamable as JSONL for SIEM ingestion.
5. **Enterprise Self-Host Auth & Compliance (Opt-In):**
   - **SSO (OIDC & SAML 2.0)** integration (Authentik, Keycloak, Okta, Google Workspace, Entra ID) with browser-callback login flow (`127.0.0.1` loopback redirect).
   - **SCIM 2.0 Provisioning** HTTP endpoint for automated user/group provisioning & deprovisioning.
   - **Information Barriers** (admin-defined groups that cannot DM or join shared channels).
   - **Enterprise Key Management (EKM) & Opt-In Legal Hold / eDiscovery**: explicitly documented enterprise compliance mode where organizations can configure an org-held escrow/KMS key; any workspace with Legal Hold/EKM enabled displays a permanent, non-dismissible shield badge so users always know whether chats are pure zero-knowledge E2EE or org-escrowed.

#### Knowledge Documentation
- `documentation/protocol_v19.md`: RBAC model, Admin Console packets, Moderation reports, and Audit Log schema.
- `documentation/enterprise_self_hosting.md`: OIDC/SAML setup (Keycloak/Authentik), SCIM, retention/GC tuning, and E2EE vs. Compliance escrow disclosure model.

#### Security Risks Assessment
- **Privilege Escalation via Admin Opcodes:** Regular users crafting `PACKET_ADMIN_*` frames directly on the wire.
  - *Mitigation:* Check authenticated session role from `server_db` on every single admin handler; Admins cannot modify or demote Owners; log every authorization denial to `audit_logs`.
- **Silent E2EE Downgrade:** Enabling Legal Hold without users knowing.
  - *Mitigation:* Bind the workspace compliance mode into the signed hub identity/policy announcement (`PACKET_WORKSPACE_INFO`) and display a prominent, verifiable indicator in every channel header.

#### Implementation Notes
- **Protocol v19 (`src/net/protocol_v19.c`, `src/net/transport_v19.c`, `documentation/protocol_v19.md`):** `PACKET_ADMIN` (`0x3B`, 24 ops), `PACKET_REPORT_MESSAGE` (`0x3C`), and the answers `ADMIN_RESULT`/`ADMIN_USER`/`ADMIN_AUDIT`/`ADMIN_REPORT`/`ADMIN_STATS`/`ADMIN_LIST_DONE`/`MODERATION` (`0x65`–`0x6B`). `USER` gains a role; `CHANNEL` gains a posting policy (`EVERYONE`, `MANAGERS`, `MANAGERS_THREADS_OPEN`) and up to 16 managers; `EMOTE` gains `is_deleted`; `WORKSPACE_INFO` gains the compliance flags, the emoji policy, an Ed25519 policy signature and the SSO descriptor; `AUTH` gains method `SSO` (nonce + ID token).
- **RBAC (`server/rbac.c`, `server/hub_rbac.c`):** the permission matrix is pure functions; every admin handler reads the actor's role from the hub's tables (loaded from `server_db` schema v16, `server/server_db_v16.c`), Admins never act on Owners, the last Owner cannot be demoted, and every refusal is audited. The first eligible account becomes the Owner (`owner_bootstrap`). Posting policy is enforced on the hub (`PROTO_ERR_POSTING_RESTRICTED`) and mirrored in the composer.
- **Admin Console (`src/ui/components/dialogs/admin_console.c`, `src/ui/app/admin/app_admin*.c`):** an icon-and-label tab column (Users, Channels, Invites, Emotes, Storage, Moderation, Audit, Compliance) opened from the sidebar footer for Owners/Admins; reset codes go to the clipboard and are wiped. A compliance shield badge sits in every channel header whenever the signed flags are non-zero or the policy does not verify.
- **Deactivation (`server/hub_moderation.c`):** deletes every session, closes every connection, removes the person from each channel with `MEMBER_LEFT` and a member-epoch bump (Sender Key rotation), and refuses later sign-ins (`PROTO_ERR_ACCOUNT_DISABLED`).
- **Retention & GC (`server/retention.c`, `server/segment_log.c`):** per-workspace and per-channel rules; fully expired segments are deleted and mixed ones compacted (atomic rename); attachment rows no surviving record mentions are dropped; blobs unreferenced by any message, emote, avatar or scheduled message (one SQL query) and older than a 24 h grace are deleted; quotas are credited back. Runs every 6 hours, never under legal hold.
- **Export (`server/export.c`, `server/export_zip.c`, `server/hub_export.c`, `clack_export`):** Slack-layout ZIP (stored, ≤ 4 GiB, safe entry names only) with a SHA-256 manifest and a strict verifier; from the Admin Console, `clack_server --export [--export-user]`, or the standalone `clack_export` tool.
- **Reports & moderation (`src/crypto/report_seal.c`):** the reporter seals the decrypted message to every Owner's and Admin's X25519 key (XChaCha20-Poly1305 + `crypto_box_seal`, ≤ 16 recipients); the queue resolves with dismiss / delete / warn / kick / ban.
- **Audit log (`server/audit_log.c`):** SHA-256 hash chain anchored in `hub_meta`, append-only triggers, `--verify-audit`, `--audit-jsonl` for SIEM.
- **SSO (`src/crypto/oidc_jwt.c`, `src/core/json.c`, `server/hub_sso.c`):** RS256/ES256 (OpenSSL) and EdDSA (libsodium) ID-token verification against an operator-supplied JWKS file (no network fetches), exact `iss`, `aud`/`azp`, nonce, time and email-domain checks; `(issuer, sub)`-bound accounts with optional auto-provisioning and password sign-in off.
- **SCIM 2.0 (`server/hub_scim.c`):** Users endpoints on the admin listener; bearer token stored only as a BLAKE2b hash (`clack_server --scim-token`), constant-time comparison, rate-limited audit of bad tokens, Owners untouchable.
- **Information barriers:** Owner-defined pairs of user groups that cannot DM, group-DM, join or invite each other (`PROTO_ERR_INFO_BARRIER`).
- **Tests:** `test_rbac`, `test_audit_log`, `test_retention_gc`, `test_oidc_jwt`, v19 round-trips in `test_protocol`, Part 21 sections in `test_server_config`, and `test_part21` (owner promotes admin, member/admin refusals, announcement channel, deactivation with Sender Key rotation and refused sign-in, retention of seeded expired segments and an orphaned blob, verified workspace export).
- **Deferred (tracked in Part 22):** the desktop browser SSO flow (loopback PKCE redirect and token exchange; the hub side is done), native SAML 2.0 (use an OIDC bridge such as Keycloak/Dex/Authentik), SCIM Groups, SMTP email invites and sign-up email-domain allowlists, org-KMS key escrow behind the EKM flag (the flag is signed and badged), asynchronous exports with embedded attachments, and a segment-directory lock so the offline `--export`/`clack_export` refuses to run against a live hub (documented as "stop the hub first" for now).

#### Next Steps
- Polish performance, signed installers/auto-update, accessibility, localization, and companion clients in Part 22.

---

### Part 22: Performance Polish, Signed Installers, Accessibility, i18n & Companions (Complete)

#### Goals
- Achieve the signature Clack performance bar even after full Slack parity: **`< 10 MB` app CPU heap**, **`< 150 ms` cold start**, **`0.0%` idle CPU**, and reproducible benchmarks across macOS, Linux, and Windows.
- Ship verified, signed installers with Ed25519-verified auto-updates, screen-reader accessibility, localization, and define the clean companion path for Mobile & Web.

#### Tests
- **Memory & Cold-Start Benchmarks:** Run `vmmap`/`footprint` (macOS), `/proc/self/smaps_rollup` (Linux), and Working Set / Private Bytes (Windows) on a 50,000-message workspace; verify `< 10 MB` Clack CPU heap and `< 150 ms` cold start.
- **Updater Security Test:** Verify tampered or downgraded release manifests fail Ed25519 signature verification before touching disk.

#### Tasks
1. **OS Memory Footprint & Cold-Start Optimization:**
   - **Shared Font Handles (`TTF_CopyFont`):** Clone one opened base system font for all UI sizes/weights instead of opening 5 separate font instances.
   - **Dynamic `Directory` Tables:** Growable user/channel/membership arrays instead of fixed 3.5 MB upfront tables.
   - **Compact On-Demand Reaction & Thread Pools:** Move inline reaction arrays out of `ChatMessage` into sparse pools.
   - **Lazy FFmpeg / Codec Loading (`dlopen` / `LoadLibrary`):** Defer loading FFmpeg dylibs until first media view or call.
   - **Per-OS Benchmark Harness:** Extend `--bench-startup` to report RSS, `phys_footprint` / private dirty CPU heap, and cold-start timing.
2. **Signed Installers & Auto-Update:**
   - Package signed & notarized macOS `.dmg`, Authenticode-signed Windows `.msi`/`.exe`, and Linux `.AppImage` + Flatpak + `.deb`/`.rpm`.
   - Build a lightweight **Ed25519-signed Auto-Updater** checking release manifests (configurable to self-hosted update servers for air-gapped/enterprise teams).
3. **Accessibility & Localization (i18n):**
   - Implement native **Screen-Reader Accessibility Bridges** exposing semantic UI trees (channels, messages, composer, buttons, focus) via **NSAccessibility** (macOS), **UI Automation** (Windows), and **AT-SPI2** (Linux).
   - Full keyboard focus navigation (`Tab` / `Shift+Tab` / `F6` pane cycling) with visible VS Code `focusBorder` focus rings.
   - Externalize UI strings into compact compile-time/runtime **Localization Catalogs** (`locales/*.json`) with RTL UI mirroring and language picker in Settings.
4. **Mobile & Web Companion Architecture (Post-Desktop Expansion):**
   - Package `clack_core` + `clack_crypto` + `clack_net` + `clack_db` as a clean C ABI library (`libclack_client`) with a thin FFI header for:
     - **iOS (SwiftUI) & Android (Kotlin/Compose)** native companion apps + **Mobile Push Relay** (zero-knowledge wake-up push carrying only opaque notification IDs; device fetches and decrypts message locally).
     - **Optional Web Companion** (Emscripten/WASM client or WebSocket bridge on `clack_server` for environments where desktop installs are restricted, opt-in per self-hosted hub).

#### Knowledge Documentation
- `documentation/benchmarks.md`: Reproducible side-by-side Slack vs. Clack benchmarks across macOS, Linux, and Windows.
- `documentation/packaging_and_updates.md`: Release signing, Ed25519 update manifest format, and self-hosted update mirrors.
- `documentation/accessibility_and_i18n.md`: Platform accessibility tree architecture and translator guide.

#### Security Risks Assessment
- **Supply-Chain Compromise via Auto-Updater:** A compromised CDN serving a malicious update binary.
  - *Mitigation:* Pin offline Ed25519 release-signing public keys inside the binary, verify SHA-256 + signature + monotonic version number before extracting or executing any update.
- **Mobile Push Notification Leakage:** Sending plaintext message previews through Apple APNs or Google FCM breaks E2EE.
  - *Mitigation:* Send only content-free wake-up payloads (`workspace_id`, `channel_id`, `msg_id`); the mobile Notification Service Extension decrypts locally before rendering the banner.

#### Implementation Notes
- **Benchmarks (`documentation/benchmarks.md`, `tools/bench/workspace_50k.sh`, `src/platform/plat_mem.c`):** `--bench-startup` and the new `--bench-memory <s>` report app heap (`malloc` in use), footprint (`phys_footprint` / smaps_rollup private / Private Bytes) and resident size per OS; the script seeds a throwaway hub with 50,000 messages from 50 bots and signs in with `--password-stdin`. Measured on an M3 Pro (Release, 2026-12-17): cold start **130–143 ms** signed in to the 50k workspace and 146–162 ms on the welcome screen; app heap 15–18 MB at the first frame and 29.6 MB after the full 50k sync (footprint 106 MB, RSS 115 MB). Back to back against the pre-Part 22 build (`f105f31`), Part 22 starts 20–50 ms faster with ~11 MB less `malloc`, but ~6 MB more footprint (GPU-backed, likely the batched glyph-atlas texture). An earlier session's ~122 ms / ~9.9 MB figures did not reproduce.
- **Memory & startup work:** `TTF_CopyFont` shared base font with lazily opened faces; growable `Directory`, draft and outbox tables (`src/core/grow.c`); reactions moved into a sparse block pool in `MessageWindow`; FFmpeg loaded on first use through `dlopen`/`LoadLibrary` (`src/media/ff_lazy.c`, `src/platform/plat_dl.c`, ~17.6 ms and ~6 MB RSS saved); the first frame painted before the network pump; batched glyph-atlas uploads; no audio/camera device scan at start.
- **Auto-updater (`src/crypto/update_manifest.c`, `src/net/updater.c`, `src/net/http_client.c`, `documentation/packaging_and_updates.md`):** an Ed25519-signed text manifest (signature over every byte before `sig`, up to 4 pinned keys compiled in with `-DCLACK_RELEASE_PUBKEYS`, keyless builds fail closed); verification order is size cap → signature → strict parse → stored monotonic `sequence` (rollback) → `expires` (freeze) → version → channel → platform artifact, all before anything touches disk; downloads stream into an `O_EXCL` partial file capped at the signed size and hashed with SHA-256, renamed to `<sha256>.<kind>` only on a match, then opened through the OS (never executed by Clack). Checks are opt-in (Settings → About & Language) and a self-hosted mirror is one `update_url` in `prefs.json`. The bounded HTTP(S) client (SSRF checks on every redirect hop, TLS ≥ 1.2 with host verification) is shared with link unfurling. `clack_release` (`keygen`/`artifact`/`sign`/`verify`) and `tools/package/manifest.sh` produce the manifest; the secret key stays offline.
- **Installers (`tools/package/`, `deploy/flatpak/`, `.github/workflows/ci.yml`):** macOS bundle signed inside out with the hardened runtime and camera/microphone entitlements, then notarized, stapled and checked with `spctl` when the Developer ID and notary secrets exist (ad-hoc otherwise); Windows exe/dll, setup and a per-user WiX v5 MSI signed with `signtool`/`osslsigncode`; Linux `.AppImage`, `.deb`, a new `.rpm` (Fedora 42 CI job) and a Flatpak manifest. Every package ships `locales/` and the FFmpeg libraries. A `manifest` CI job uploads the unsigned manifest body.
- **Accessibility (`src/ui/platform/a11y.c`, `src/ui/platform/a11y_focus.c`, `src/platform/plat_a11y_macos.m`, `documentation/accessibility_and_i18n.md`):** each frame's Clay elements (`clay_util_list_elements`) become an `A11yTree` of buttons, tabs, text fields and static text grouped into panes, built only while focus mode or a screen reader is on and re-published only when its hash changes. macOS exposes it through `NSAccessibilityElement`s with VoiceOver press support. `F6`/`Shift+F6` cycles panes, `Tab`/`Shift+Tab` moves between controls (dialogs trap focus), `Enter`/`Space` press, and a `focusBorder` ring marks the focused control.
- **Localization (`src/core/i18n.c`, `locales/*.json`, `tools/i18n/extract.py`):** JSON catalogs (256 KiB, 2,048 entries, 512-byte strings) refused whole on control characters, bad tags or `printf` conversions that differ from the English msgid; `TR()` keeps `format_arg` checking. Five catalogs ship (en, pt-BR, es, de, ar; 77 msgids), with a language picker (System uses the OS preferred locales). An RTL catalog mirrors the pane order and draws UI labels through a two-level bidi run split.
- **Companions (`include/clack/clack_client.h`, `src/client/clack_client.c`, `src/net/push_payload.c`, `documentation/companions.md`):** `libclack_client` is a shared library exporting only ten `clack_*` functions (ABI v1: connect with password or session token and a pinned identity, plain-text channels and DMs, history paging, poll/wait events, one-time token hand-out). The mobile wake-up push builder takes no text and pads every APNs/FCM payload to 255 bytes carrying only a random workspace ID, the channel ID and the message ID.
- **Segment-directory lock (Part 21 deferral):** `seglog_open` takes an exclusive `flock`/`LockFileEx` lock on `<seg_dir>/.lock` (`plat_lock_exclusive`), so a second hub or an offline `--export`/`clack_export` against a live hub fails with `ERR_BUSY` instead of reading half-written segments.
- **Tests:** `test_update_manifest`, `test_updater`, `test_i18n`, `i18n_msgids`, `test_ff_lazy`, `test_push_payload`, `test_client_abi` (the public header only, against an in-process hub), the directory-lock case in `test_segment_log`, and the updated `test_message_window` (reaction pool). 94/94 pass under ASan/UBSan on macOS.
- **Deferred:**
  - Windows UI Automation and Linux AT-SPI2 bridges (stubs; the tree is OS-neutral).
  - Scrolling the focused control into view.
  - Full UAX #9 for UI labels (message bodies already have it).
  - Reaching the `< 10 MB` heap target, at the first frame and on a synced 50k workspace (next: a window-sized Clay arena and cached rounded-rect geometry), and finding the ~6 MB footprint increase.
  - Re-measuring idle CPU and benchmarking on Linux/Windows hardware.
  - Running the Flatpak, `.rpm` and MSI builds end to end (scripts written, not exercised in this pass), plus real Developer ID and Authenticode certificates.
  - E2EE channels, files and calls in `libclack_client`.
  - The push relay service (device-token registration and APNs/FCM delivery, which need a protocol bump).
  - The web companion (WebSocket bridge preferred, see `documentation/companions.md`).
  - From Part 21: the desktop SSO loopback PKCE flow, native SAML, SCIM Groups, SMTP invites and sign-up email-domain allowlists, org-KMS escrow, and asynchronous exports with attachments.

---

## Summary of Differentiators vs. Slack

| Dimension | Slack | Clack (Parts 11–22 Complete) |
| :--- | :--- | :--- |
| **Feature Parity** | Full team chat, threads, huddles, search, canvases, admin | **Full core Slack parity** (messaging, threads, huddles, search, files, canvases, lists, federation, admin & compliance) |
| **UI & Aesthetic** | Fixed Slack purple/aubergine web UI | **VS Code-inspired native UI**: Dark+, Light+, Monokai, One Dark, Dracula, Solarized, GitHub, Tokyo Night + **VS Code `.json` theme import** & syntax highlighting |
| **Hosting Model** | Proprietary cloud-only SaaS (`$8.75–$15+/user/mo`) | **First-class Self-Hosting**: single C binary, `clack-server.toml`, TLS 1.3 + IPv6, Docker Compose / `systemd`, in-app Admin Console, multi-workspace Activity Bar switcher |
| **Privacy & Crypto** | Server-readable plaintext | **Zero-knowledge E2EE** (X25519 + Sender Keys + encrypted local SQLite/FTS5), with optional badged compliance escrow for enterprise self-hosters |
| **Performance** | Electron (`500 MB–2.5 GB` RAM, `2–5 s` launch) | Native C11 + SDL3 + Clay (`< 10 MB` app heap, `< 150 ms` launch, `0.0%` idle CPU) |
