# Clack Add-Ons & Integrations Plan

This document outlines how to bring Slack-style integrations (webhooks, bots, slash commands, DevOps alerts, and calendar sync) to Clack **without breaking Clack's zero-knowledge E2EE model** or bloating the native C11 client.

---

## 1. Architectural Principle: Zero-Knowledge Integrations

In Slack, the central server reads plaintext messages and executes webhooks/apps server-side. In Clack, `clack_server` is **zero-knowledge**: messages, attachments, and sender keys are end-to-end encrypted before leaving the client.

To preserve that invariant, integrations follow three rules:

1. **Bots are first-class E2EE participants.** An integration connects to the hub using `libclack_client` (`include/clack/clack_client.h`), holds its own Ed25519/X25519 identity keys, is explicitly invited to specific channels, and encrypts/decrypts via Sender Keys like any other member. The hub never sees plaintext.
2. **External HTTP webhooks terminate in a bridge, never in `clack_server`.** A separate, lightweight `clack-bridge` daemon (self-hosted alongside the hub or on a private network) receives HTTP webhooks from GitHub, Alertmanager, Linear, etc., verifies their signatures, and posts encrypted messages into Clack channels over `libclack_client`.
3. **Explicit scope & auditability.** Every bot or webhook is visible in the channel member list with a `BOT` badge, can be kicked by channel admins, is rate-limited, and has its creation/revocation logged in the hub audit log.

```text
GitHub / Alertmanager / CI / Custom HTTP
        │  HTTPS POST (HMAC-verified)
        ▼
  clack-bridge  (separate lightweight C daemon + libclack_client)
        │  Clack TLS 1.3 + Sender Keys E2EE
        ▼
  clack_server  (zero-knowledge relay — never sees plaintext)
        │
        ▼
  Clack Desktop / Companion Clients
```

---

## 2. Core Integration Primitives

### A. Bot Accounts & Scoped Tokens
- Add an `is_bot` flag on workspace accounts (created by workspace admins via the Admin Console or `clack_server --create-bot <name>`).
- Bots authenticate with revocable Ed25519 keypairs or scoped bearer tokens (no interactive password or TOTP flow).
- Per-bot capability scopes:
  - `chat:write` — post messages, thread replies, and reactions to channels the bot belongs to.
  - `chat:read` — receive decrypted events in channels the bot belongs to (omit for write-only alert bots).
  - `commands:register` — advertise slash commands to workspace members.
  - `files:upload` — attach build logs, charts, or screenshots (subject to existing size caps).
- Display a clear `BOT` pill next to bot display names in the chat feed, thread panel, and member list.

### B. `libclack_client` E2EE & Event Hooks
`libclack_client` (`include/clack/clack_client.h`) already exposes a clean 10-function C ABI. Extend it so bots and bridges can run headlessly with full security:
- Support E2EE group channels (Sender Keys ratchet + key rotation) and E2EE DMs inside `libclack_client`.
- Expose callbacks for incoming messages, `@bot` mentions, thread replies, reactions, and slash-command invocations.
- Provide thin language bindings (Python, Go, TypeScript/Node) over the C ABI so teams can write custom bots in any language.

### C. Incoming Webhooks (`clack-bridge`)
A dedicated, optional C binary (`clack_bridge`, built alongside `clack_server` with zero SDL dependency) that maps incoming HTTP endpoints to Clack channels:
- **Route config (`clack-bridge.toml`):** maps `/hooks/<random-token>` → target channel, bot identity, payload template (`generic`, `github`, `gitlab`, `alertmanager`, `sentry`, `grafana`), and optional HMAC secret.
- **Security invariants:**
  - Strict body cap (`<= 64 KiB`), UTF-8 validation, constant-time HMAC verification (`libsodium`), and per-route token-bucket rate limiting.
  - Constant-time token comparison; never log webhook tokens or secrets.
  - Optional TLS or loopback-only bind behind Caddy/nginx.
- **Rich formatting:** converts incoming JSON payloads into clean Clack Markdown (status emoji, title link, author, fields, collapsible/code blocks) with optional thread grouping (e.g., all CI updates for PR #42 reply to the same root message).

### D. Slash Commands
- **Local built-in commands** (handled in the client composer, no server round-trip): `/status`, `/dnd`, `/mute`, `/remind`, `/invite`, `/topic`, `/shrug`, `/me`, `/clear-cache`.
- **Bot slash commands:** bots with `commands:register` declare command name, short description, and usage hint. Typing `/` in the composer opens an autocomplete popup (reusing the `:emoji:` / `@mention` autocomplete pattern).
- Invoking `/deploy staging` sends an encrypted command payload to the owning bot in that channel; the bot responds either publicly in-channel or as an ephemeral message visible only to the invoker.

### E. Outbound Events & CLI Tool (`clack-send`)
- **`clack-send` CLI:** tiny command-line utility for cron jobs, shell scripts, and CI pipelines (`echo "Backup OK" | clack-send --channel ops --config bot.toml`).
- **Outbound webhook forwarder (in `clack-bridge`):** opt-in forwarding of channel messages matching a keyword or `@bot` mention to an internal HTTP endpoint, with SSRF protection (reusing Clack's URL validator) and retry backoff.

---

## 3. Priority Add-On Catalog

| Category | Add-On | Mechanism | Key Features |
| :--- | :--- | :--- | :--- |
| **Code & CI** | **GitHub / GitLab** | `clack-bridge` incoming webhook | PR opened/merged/reviewed, CI pass/fail, release tags, thread-per-PR grouping. |
| **Monitoring** | **Prometheus Alertmanager / Grafana** | `clack-bridge` incoming webhook | Firing/resolved alerts with severity badge, silence/dashboard links, resolved updates in thread. |
| **Error Tracking** | **Sentry** | `clack-bridge` incoming webhook | New issue / regression alerts with stack snippet and direct issue link. |
| **Uptime** | **Uptime Kuma / Healthchecks** | `clack-bridge` generic webhook | Service down/up notifications into `#ops`. |
| **Issue Trackers** | **Linear / Jira** | `clack-bridge` webhook + bot command | Issue state updates, `/linear` quick issue lookup or creation. |
| **Calendars** | **CalDAV / `.ics` Sync** | Built-in client (`.ics` import in `src/core/calendar.c`; CalDAV client to be built) | Add a CalDAV sync client and wire it with the `.ics` module into Settings to auto-set "In a meeting" status, 5-min reminders, and one-click Huddle links. |
| **Feeds** | **RSS / Atom / Statuspages** | `clack-bridge` poller | Periodic polling of release feeds or cloud status pages (AWS, Cloudflare, GitHub Status). |
| **Scripting** | **Generic Webhook + `clack-send`** | `clack-bridge` / `libclack_client` | Drop-in Slack-compatible `{ "text": "..." }` payload format so existing scripts migrate with a URL swap. |

---

## 4. Client UI Touchpoints

Following Clack's UI guidelines (icon + label rows in panels; filled buttons only in dialogs):
- **Admin Console → Integrations tab:** list workspace bots, create/revoke bot tokens, inspect last-seen timestamp and channel memberships.
- **Channel Details → Integrations section:** add/remove bots for the current channel (triggering standard Sender Key rotation on removal).
- **Composer `/` Autocomplete:** unified slash-command picker alongside `:emoji:` and `@mention` popups.
- **Settings → Calendar:** configure CalDAV URL/credentials (stored in OS keychain) and toggle auto-status for active meetings.
- **Message Feed:** render `BOT` badge and clean structured card/blockquote formatting for webhook alerts.

---

## 5. Phased Implementation Plan

### Phase 1: Foundation (Bots + `libclack_client` E2EE)
- [ ] Add `is_bot` account flag, scoped bot tokens, and Admin Console / CLI bot management (`--create-bot`, `--revoke-bot`).
- [ ] Add Sender Keys + E2EE DM support to `libclack_client` (`src/client/`).
- [ ] Render `BOT` badge in `chat_feed.c`, `thread_panel.c`, and `member_list.c`.
- [ ] Ship `clack-send` CLI tool as the first consumer of `libclack_client`.

### Phase 2: `clack-bridge` Incoming Webhooks
- [ ] Build `clack_bridge` C daemon (`tools/bridge/` or `bridge/`) with strict payload limits, HMAC verification, and rate limiting.
- [ ] Implement Slack-compatible generic JSON payload adapter (`{"text": "...", "username": "..."}`).
- [ ] Add built-in payload formatters for **GitHub**, **GitLab**, **Prometheus Alertmanager**, **Grafana**, and **Sentry**.
- [ ] Add a `bridge` profile to `deploy/docker-compose.yml` and a systemd unit in `deploy/`.

### Phase 3: Calendar Wiring & Slash Commands
- [ ] Build an SSRF-safe, size-bounded CalDAV client (`src/net/`) and wire it with `src/core/calendar.c` into Settings → Calendar + automatic meeting status.
- [ ] Add composer `/` command autocomplete for local built-in commands.
- [ ] Add bot-registered slash commands and ephemeral responses in protocol + UI.

### Phase 4: SDK & Outbound Automation
- [ ] Publish thin Python and Node/TypeScript bindings wrapping `libclack_client`.
- [ ] Add opt-in outbound event webhooks in `clack-bridge` with SSRF guards and retry queues.
- [ ] Document authoring custom bots and webhooks in `documentation/integrations.md`.

---

## 6. Security Checklist for Every Integration
- [ ] Hub remains zero-knowledge: no plaintext webhook endpoint on `clack_server`.
- [ ] All incoming HTTP payloads capped (`<= 64 KiB`), UTF-8 validated, and parsed without banned C functions.
- [ ] Webhook HMAC signatures verified in constant time via `libsodium`.
- [ ] Bot removal from a channel rotates the channel's Sender Key immediately.
- [ ] Bot tokens and CalDAV credentials stored only in OS keychain / mode `0600` credential files, never logged.
- [ ] All new C code passes `-Wall -Wextra -Werror -Wshadow -Wconversion -Wswitch -fsanitize=address,undefined` plus fuzz targets for every external payload parser.
