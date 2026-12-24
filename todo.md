# Clack Engineering & Operations TODO

Actionable backlog covering **UI cleanup**, **server monitoring tools**, **easy desktop app downloads**, **easy VPS server deployment**, **Slack-style bots & integrations**, and **server code refactoring**.

---

## 1. UI Cleanup & Polish

### Code Structure & Modularity
- [x] **Split oversized UI files** so functions stay small (~40–50 lines) and responsibilities are clear:
  - [x] `src/ui/app/app.h` (~75 KB) — extracted subsystem state structs into focused headers (`app_auth_state.h`, `app_call_state.h`, `app_e2ee_state.h`, `app_media_state.h`, `app_messaging_state.h`, `app_notify_state.h`, `app_productivity_state.h`; `app_admin.h`, `app_channels.h`, and `app_polish.h` were already extracted).
  - [x] `src/ui/app/personal/app_productivity_b.c` (~59 KB) — split into `app_personal_sync.c`, `app_later.c`, `app_reminders.c`, `app_scheduled.c`, `app_forward.c`, `app_snippets.c` and `app_translate.c`; the original keeps lifecycle and dispatch.
  - [x] `src/ui/app/input/app_input.c` (~59 KB) — split into keyboard (`app_keyboard.c`, `app_shortcuts.c`), clicks (`app_click*.c`), text editing (`app_text_input.c`, `app_composer.c`) and dialogs (`app_modal.c`, `app_modal_submit.c`).
  - [x] `src/ui/components/chat/chat_feed.c` (~58 KB) — split into `chat_feed_row.c`, `chat_feed_media.c`, `chat_feed_cards.c`, `chat_feed_actions.c` and `chat_feed_hit.c`.
  - [x] `src/ui/components/settings/settings_modal.c` (~40 KB) — one `settings_*.c` file per tab plus `settings_widgets.c` (Notifications and Security were already in `account_views.c`).
- [x] **Enforce UI control conventions** across all panels (`claude.md` rule): audited sidebars, headers, lists, and settings panes so navigation/actions use icon + label rows or bare icons, reserving filled buttons strictly for dialog actions (Save, Cancel, Confirm), and enforced exact per-item hover (`Clay_PointerOver(id)` instead of `Clay_Hovered()`) across all UI components.
- [x] **Wire or prune dormant modules:** pruned the unwired `src/media/pdf.c` (with `fuzz_pdf`) and `src/net/caldav.c` (with `test_caldav`); local `.ics` import in `src/core/calendar.c` stays.
- [x] **Clean up dev launcher scripts:** `run-admin.sh` now rebuilds the `debug` CMake preset (`build/debug`) on every run (`--no-build` skips it).

### Accessibility, Layout & Performance
- [x] **Keyboard focus scrolling (`src/ui/platform/a11y_focus.c`):** automatically scrolls the active list/feed/modal scroll container (`a11y_scroll_target_y` in `src/ui/platform/a11y.c` + `a11y_focus_scroll_into_view` in `src/ui/platform/a11y_focus.c`) whenever `Tab`, `Shift+Tab`, or `F6` moves focus to an off-screen control.
- [x] **Screen-reader backends:** implemented Windows UI Automation (`src/platform/plat_a11y_win.c`) and Linux AT-SPI2 over D-Bus (`src/platform/plat_a11y_linux.c`), wired them in `CMakeLists.txt` and `a11y_focus_create` (`SDL_PROP_WINDOW_WIN32_HWND_POINTER` / Linux handle).
- [x] **Memory & footprint pass (Part 22 gap):**
  - [x] Reduced Clay layout arena (`CLAY_MAX_ELEMENTS` 8192→2048, `CLAY_MAX_MEASURE_WORDS` 32768→8192), `FRAME_ARENA_BYTES` (4 MiB→1 MiB), `WIDTH_CACHE_SLOTS` (8192→2048), `GLYPH_BATCH_QUADS` (2048→512), and removed redundant `memset` of `calloc`-zeroed `AppState`.
  - [x] Split ASCII text glyphs onto a dedicated `512×512` (1 MiB) GPU texture (`text_page`) with a 256 KiB staging buffer, keeping the `1024×1024` (4 MiB) emoji atlas pages strictly lazy — cutting welcome-screen `phys_footprint` by **6.4 MB** (`70.24 → 63.81 MB`), `malloc in use` by **11.6 MB** (`55.17 → 43.58 MB`), and `app heap` by **3.4 MB** (`21.09 → 17.67 MB`).
- [x] **Visual QA pass:** verified WCAG 2.1 contrast across Dark+, Light+, High Contrast Dark, and High Contrast Light (added automated `test_wcag_contrast` in `tests/unit/test_theme.c`), fixed RTL (`ar.json`) border/nav/indicator mirroring and truncation clipping across panes & Settings, and unified cross-platform HiDPI scaling (`SDL_GetWindowDisplayScale` + pixel-to-point coordinate mapping) for macOS, Linux, and Windows.

---

## 2. Server Monitoring Tools

`clack_server` already exposes `GET /healthz` and Prometheus `GET /metrics` on the loopback admin listener (`server/hub_metrics.c`). The goal now is turnkey observability for operators.

### Ready-to-Use Observability Stack (`deploy/monitoring/`)
- [x] **Docker Compose monitoring profile:** added `--profile monitoring` to `deploy/docker-compose.yml` running loopback-bound Prometheus (`prom/prometheus:v3.2.1`) + Grafana (`grafana/grafana-oss:11.5.2`) with zero-wiring configs in `deploy/monitoring/` (`prometheus.yml`, auto-provisioned Prometheus datasource and dashboard provider).
- [x] **Pre-built Grafana dashboard (`deploy/monitoring/dashboards/grafana-clack-dashboard.json`):** set as Grafana's default home dashboard (`Clack Server Overview`, 15 panels, 5s refresh):
  - Health & uptime (`clack_up`, `clack_tls_enabled`, registered accounts, channels & messages).
  - Traffic & concurrency (`clack_connections_active`, `clack_users_online`, `rate(clack_messages_stored_total[1m])`, `rate(clack_connections_accepted_total[1m])`).
  - Performance (`clack_fanout_latency_seconds` p50 / p95 / p99).
  - Storage (`clack_segment_bytes`, `clack_blob_bytes`, `clack_blob_files`).
  - Security (`clack_auth_refusals_total`, `clack_tls_handshake_failures_total`, `clack_registrations_total`, `clack_invites_redeemed_total`).
- [x] **Starter Prometheus alert rules (`deploy/monitoring/alerts.yml`):** wired into `prometheus.yml`, `docker-compose.yml`, and `run-admin.sh`:
  - Hub down (`ClackHubDown`: `clack_up == 0` for 1m).
  - Fanout p99 latency > 250 ms (`ClackFanoutLatencyHigh`).
  - Spike in `clack_auth_refusals_total` or `clack_tls_handshake_failures_total` (`ClackAuthRefusalsSpike`, `ClackTlsHandshakeFailuresSpike`).
  - Disk / blob storage approaching configured limit (`ClackStorageHigh`: > 10 GiB).
  - TLS certificate expiring within 14 days (`ClackTlsCertExpiringSoon` using `clack_tls_cert_expiry_timestamp_seconds`).

### Additional Hub Metrics & Logging (`server/hub_metrics.c`)
- [x] Export `clack_process_uptime_seconds` and `clack_process_resident_memory_bytes`.
- [x] Export `clack_tls_cert_expiry_timestamp_seconds` so alerts fire before certificates expire.
- [x] Export `clack_huddles_active`, `clack_udp_relay_packets_total`, and `clack_udp_relay_drops_total`.
- [x] Export `clack_federation_peer_up{peer="..."}` for federated hubs.
- [x] Export `clack_sqlite_wal_bytes` and `clack_last_backup_timestamp_seconds`.
- [x] Add optional structured JSON log output (`[log] format = "json"`) for `journald`, Loki, and log shippers.

### Lightweight Monitoring (No Prometheus Needed)
- [x] **CLI status view (`clack_server --status` and `tools/clack-status.sh`):** fetches loopback `/healthz` and `/metrics` and prints a concise terminal summary (status, uptime, RSS, online users, connections, huddles, message count, storage/WAL/backup state, TLS cert expiry, federation peers, fanout p50/p95/p99, auth refusals, UDP relay).
- [x] **Admin Console → Server Health view (`src/ui/components/dialogs/admin_console.c`):** surfaces hub health, uptime/RSS, online user count, storage/WAL/blob/backup usage, federation status, and TLS cert expiry directly inside the desktop Admin Console.

---

## 3. Easy Desktop App Downloads

Packaging scripts (`tools/package/`) and CI release jobs (`.github/workflows/ci.yml`) exist; now make downloading and installing effortless for end users.

### Signing, Versioning & First Official Release
- [x] **Unify version numbers:** aligned `server/version.h` to inherit `CLACK_VERSION_STRING` from `CMakeLists.txt` (`project(clack VERSION ...)`).
- [ ] **Generate offline update keypair (owner, offline):** CI now checks the variable's format (`tools/package/preflight.sh`). Run `clack_release keygen` offline and set the `CLACK_RELEASE_PUBKEYS` GitHub repository variable so auto-update verification is active in official builds.
- [x] **Code-signing certificates: decided against.** The project stays free, so official builds are unsigned and the README and site explain the first-launch warning. The pipeline still accepts, for forks:
  - macOS Developer ID certificate + Apple Notarization (`MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`, `MACOS_SIGN_IDENTITY`, `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`) so `.dmg` installs without Gatekeeper warnings.
  - Windows Authenticode certificate (`WIN_CERT_PFX`, `WIN_CERT_PASSWORD`) so `.exe`/`.msi` installs without SmartScreen warnings.
- [ ] **End-to-end package verification:** test every release artifact on clean VMs/machines. `tools/package/verify-{linux.sh,macos.sh,windows.ps1}` do it and gate the draft release in CI; still to run: the first real tag (Windows and x86_64 packages have never been run).
  - [x] macOS `.dmg` (arm64, run locally; consider universal or Intel if needed)
  - [ ] Windows `-setup.exe`, `.msi`, and portable `.zip`
  - [x] Linux arm64 `.AppImage` (Ubuntu 24.04, Fedora), `.deb` (Debian 13), `.rpm` (Fedora), and Flatpak (`deploy/flatpak/dev.clack.Clack.yml`, freedesktop 26.08), each in a clean container

### Download UX & Package Managers
- [x] **Prominent Download section on the site & README:**
  - Added an OS-detecting primary download CTA + platform cards (resolving live GitHub Release assets) to `docs/index.html` and `docs/style.css`.
  - Added a "Download" table near the top of `README.md` (above "Build from source").
- [x] **macOS Homebrew Cask template:** added `tools/package/clack.rb` ready to publish to a Homebrew tap on first tagged release.
- [ ] **Windows Winget / Scoop:** manifests are generated per release by `tools/package/pkg-managers.sh`; after the first release, submit manifest to `winget-pkgs` (`winget install clack`) and a Scoop bucket.
- [ ] **Linux Flathub & AUR:** manifests are generated the same way; after the first release (and deciding the Flathub app ID, see `documentation/release_checklist.md` §5), submit `deploy/flatpak/dev.clack.Clack.yml` to Flathub (`flatpak install flathub dev.clack.Clack`) and maintain an AUR `clack-bin` package.
- [x] **Release checklist automation:** documented the end-to-end tag, signing, manifest, and Homebrew steps in `documentation/release_checklist.md`.

---

## 4. Easy VPS Server Build & Run

Make going from a fresh \$5 Linux VPS to a live, TLS-secured Clack workspace take under 5 minutes—without compiling C++ or FFmpeg on the server.

### Prebuilt Server Distribution
- [x] **Publish official Docker images to GHCR:** add a CI job pushing multi-arch (`linux/amd64`, `linux/arm64`) images to `ghcr.io/gnatal/clack-server:latest` and `:vX.Y.Z` on every release, and update `deploy/docker-compose.yml` to pull the prebuilt image by default (with `build:` as an override). Done: `.github/workflows/server-image.yml` runs when a release is published; `deploy/docker-compose.build.yml` is the build override. **Owner, first release only:** make the GHCR package public (`documentation/release_checklist.md` §4).
- [x] **Publish prebuilt Linux server tarballs & packages on GitHub Releases:** ship `clack-server-<ver>-linux-x86_64.tar.gz`, `linux-arm64.tar.gz`, and server-only `.deb`/`.rpm` packages containing `clack_server`, `clack_export`, `clack-server.service`, and `clack-server.toml.example`. Done: `tools/package/server.sh`; the CI job `server` builds, installs and runs them on every push.
- [x] **True zero-dependency static server binary:** replace or make optional the server's FFmpeg dependency for avatar resizing (e.g., lightweight single-header image resize or `-DCLACK_SERVER_AVATAR_FFMPEG=OFF`) so `cmake --preset linux-musl-static` builds cleanly on stock Alpine with zero external shared libraries. Done: FFmpeg replaced with libpng (`src/media/avatar_normalize.c`).
- [x] **Fix systemd doc path:** install `documentation/self_hosting.md` to `/usr/share/doc/clack/self_hosting.md` in server packages (or point `Documentation=` in `deploy/clack-server.service` to the hosted docs URL). Done: both.

### Turnkey VPS Installer & Operations
- [x] **Interactive VPS setup script (`deploy/install-vps.sh`):**
  - Checks OS/arch and lets the operator pick **Docker + Caddy (recommended)** or **systemd + prebuilt binary**.
  - Prompts for domain name (e.g., `chat.example.com`) and workspace name.
  - Generates `deploy/.env` or `/etc/clack/clack-server.toml` with hardened defaults (`registration = "invite_only"`, loopback admin port).
  - Prints exact `ufw` / firewall commands (`7200/tcp`, `7200/udp`, `80/tcp`, `443/tcp`).
  - Starts the server, waits for `GET /healthz == 200`, and prints the one-time bootstrap `clack://invite/...` link.
- [x] **Automated backup timer (`deploy/clack-backup.service` + `deploy/clack-backup.timer`):** ready-to-enable daily `clack_server --backup` + `--verify-backup` with configurable retention (e.g., keep last 14 days). Done: `deploy/clack-backup.sh`, also in the Docker image.
- [x] **"Deploy on a VPS in 5 Minutes" guide:** add a concise, step-by-step quickstart at the top of `documentation/self_hosting.md` (and link from `docs/index.html` and `README.md`) covering:
  1. DNS A/AAAA record setup.
  2. One-command install & start.
  3. Opening ports (`7200/tcp`, `7200/udp`, `80/443`).
  4. Redeeming the bootstrap invite in the desktop app.
  5. Zero-downtime upgrades (`docker compose pull && docker compose up -d` or binary swap + `systemctl restart`).
- [x] **IPv6 UDP call relay:** lift the IPv4-only limitation on the UDP call relay (`documentation/self_hosting.md` §7) so IPv6-only VPS hosts work for voice/video calls too. Done: `src/platform/plat_udp.c`, used by the hub and the client.

---

## 5. Integrations & Bots (Slack-Style Ecosystem)

Bring Slack-style automation (bots, webhooks, slash commands, and third-party app integrations) to Clack without sacrificing E2EE or self-hosted simplicity.

### Bot Accounts & E2EE-Native Runtime
- [x] **First-class Bot accounts & badge:** add a `is_bot` flag on users (distinct `BOT` pill next to author names in the feed and member list), separate per-bot rate limits, and non-interactive scoped API tokens managed by workspace admins.
- [x] **Channel-scoped permissions:** restrict each bot to explicitly invited channels and least-privilege scopes (`messages:write`, `messages:read`, `reactions:write`, `files:upload`, `commands:handle`).
- [ ] **E2EE-native bots via `libclack_client`:** extend `libclack_client` (`include/clack_client.h`) so bots connect as real E2EE participants with their own X25519/Ed25519 keys and Sender Keys—keeping encrypted channels end-to-end encrypted even with bots present. *Not started: bots connect through `libclack_client`, but what they post is plaintext to the hub.*

### Webhooks & Event Subscriptions
- [ ] **Incoming Webhooks (Slack-compatible payload):** add an opt-in HTTPS endpoint (`POST /hooks/<secret>`) accepting Slack-compatible JSON (`text`, `username`, `icon_emoji`, `blocks`/`attachments`) so existing GitHub Actions, GitLab, Grafana, Alertmanager, and PagerDuty webhooks work out of the box (routed either into designated non-E2EE notification channels or through a local E2EE bot bridge). *Done: the opt-in listener, `text`, `attachments`, `blocks` and Clack cards, and the bridge in `tools/bots/`. Left: `username` and `icon_emoji` are ignored, and PagerDuty has no adapter.*
- [ ] **Outgoing Event Subscriptions:** signed HTTP POST delivery (`X-Clack-Signature` HMAC-SHA256 + timestamp replay window) for subscribed channel events (`message`, `reaction`, `member_join`, `slash_command`) with strict SSRF / private-IP blocking and bounded retry backoff.

### Slash Commands & Interactive Cards
- [x] **Custom `/commands`:** allow bots to register slash commands (e.g., `/deploy`, `/jira`, `/poll`, `/standup`) with autocomplete hints in the composer and ephemeral (only-visible-to-caller) or public channel responses.
- [x] **Interactive message attachments (safe Block-Kit subset):** render structured bot cards (title, fields, status accent bar, action buttons, and select menus) in `chat_feed_cards.c` with strict size/nesting caps and signed button-click callbacks back to the bot.

### Starter Integrations & Admin UI
- [x] **Bot SDKs & templates (`tools/bots/`):** ship minimal, copy-pasteable starter bots in Python and C (wrapping `libclack_client`) plus ready-made integrations for:
  - **GitHub / GitLab:** PR reviews, CI build status, and release notifications.
  - **Monitoring & Ops:** Prometheus Alertmanager / Grafana / Uptime Kuma alerts.
  - **Issue Trackers & Productivity:** Linear / Jira / GitHub Issues unfurling & updates, daily standups, and quick polls.
- [x] **Admin Console → Apps & Integrations:** add an Integrations tab in `src/ui/components/dialogs/admin_console.c` to create/revoke bot tokens, generate incoming webhook URLs, assign channels/scopes, and inspect recent delivery errors.

---

## 6. Server Code Refactoring & Hardening (`server/`)

Bring the same modularity and readability pass done on `src/ui/` to `server/` (currently ~60 flat files in one folder with several 35–60 KB files).

### Directory Organization & Modularity
- [x] **Organize `server/` by domain** (feature slices, mirroring `src/ui/`): `server/hub/` (event loop, routing, send helpers, bootstrap, worker, rate limiter, `config/`), `server/storage/` (ServerDb core and migrations, blob rows, segment log, blob store, backup, retention), `server/features/<domain>/` (`auth`, `account`, `channels`, `messaging`, `calls`, `media`, `docs`, `productivity`: handlers + `db_*.c` repository + `*_api.h` / `*_state.h`), `server/enterprise/`, `server/ops/` and `server/export/`, each with its own `NOTES.md`. Layout and patterns are described in `documentation/server_architecture.md`.
- [x] **Replace the packet `switch` with a route table** (`server/hub/hub_routes.c`): a const `HubRoute {access, handle}` per packet type plus one connection-phase guard; `tests/unit/test_hub_routes.c` fails if a packet type has no route.
- [x] **Split oversized server files** so functions stay under ~40–50 lines and each file owns one clear responsibility:
  - [x] `server/server_db.c` (60 KB) — split into a core with a prepared-statement registry (`storage/server_db.c`), an ordered migration table (`storage/db_migrate.c`) and one repository per feature (`db_users`, `db_sessions`, `db_invites`, `db_channels`, `db_messages`, `db_emoji`, `db_productivity`, `db_docs`, `db_admin`, `db_audit`, `db_reports`, `storage/db_blobs`); the version-numbered `server_db_v14/15/16.c` are gone.
  - [x] `server/hub_fed.c` (42 KB) — `hub_fed_link.c` (transport/signing), `hub_fed_outbound.c` and `hub_fed_inbound.c` (event relay).
  - [x] `server/config.c` (41 KB) — `hub/config/config_settings.c` (registry + validation), `config_toml.c` (parser) and `config_load.c` (file/env/flag merging, reload).
  - [x] `server/hub_proto.c` (39 KB) — dispatch in `hub/hub_routes.c`; `hub/hub_send.c`, `hub/hub_bootstrap.c`, `features/messaging/hub_messages.c` and `hub_sync.c`, `features/channels/hub_channel_create.c`.
  - [x] `server/segment_log.c` (38 KB) — `segment_format.c`, `segment_recover.c`, `segment_read.c` (mmap reader/cursor) and `segment_compact.c`.
  - [x] `server/hub.c` (36 KB) & `server/hub_call.c` (35 KB) — `hub_state.c`, `hub_load.c`, `hub_loop.c`, `hub_lifecycle.c`; `hub_call.c` (signaling), `hub_huddle.c`, `hub_udp_relay.c` (relay forwarding).
  - [x] Bring the functions over 50 lines under the limit: none left in `server/` (largest was `hub_handle_send_e2ee`, 156 lines).
- [x] **Trim monolithic internal headers:** `hub_internal.h` split into `hub/hub_ctx.h`, `hub_model.h`, `hub_limits.h` and per-feature `*_state.h` / `*_api.h`; `server_db.h` reduced to shared types and the core API (22 KB → 7 KB), with one header per repository.

### Performance, Scalability & Robustness
- [x] **Replace `poll()` with `epoll` / `kqueue` / `WSAPoll` abstraction:** `platform/plat_poller.h` with compile-time backends (`plat_poller_{kqueue,epoll,poll}.c`) and the `plat_pollset` adapter used by `hub_iterate`; conformance test `test_poller_<backend>`. keep `poll()` as the portable fallback while adding an `O(1)` readiness backend behind `platform/` so `clack_server` scales comfortably past `HUB_MAX_CONNS = 1,000`.
- [x] **Audit hot-path allocations & error paths:** results in `server/hub/NOTES.md` (`hub_routes.c`); new `HUB_ROUTE_LIMIT_SIGNAL` rate class for call/huddle signals, a token per password job. verify every packet handler uses bounded stack/arena buffers, uniform `ErrCode` + `goto cleanup` teardown, and consistent rate-limit + RBAC checks before touching SQLite or `SegmentLog`.
- [x] **Expand server fuzzing & fault-injection tests:** `tests/fuzz/fuzz_server_config.c`, `fuzz_scim.c` (a real in-memory hub; unauthenticated requests must get 400/401) and `fuzz_segment_log.c` (raw and CRC-fixed segment files; recovery must reopen, accept the next id and recover again with no truncation), replayed by ctest over `tests/fixtures/{server_config,scim,segment_log}` in full and server-only builds; `tests/unit/test_seglog_crash.c` cuts segment files at every byte of a torn append, rotation and compaction. add fuzz targets for `config.c` (TOML parser), `hub_scim.c` (SCIM JSON), and `segment_log.c` (corrupted/truncated segment recovery), plus crash-recovery tests for partial writes.
