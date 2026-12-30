# Clack Release 1

The only task list for Clack. It replaces `todo.md` and `roadmap.md`, whose full text, including the finished work, is in git history: `git show 6b073cb:roadmap.md`.

- Tick a task when it is built, tested and documented.
- **(owner)** marks steps that need the project owner's accounts, keys or machines.

---

## Constant task: clean up code and bugs

Never ticked. Do some of it alongside every other task.

- Fix bugs as they are found, each with a test that fails without the fix.
- Keep every build free of warnings and every test passing under ASan/UBSan.
- Split long functions (the limit is 50 lines). 95 in `src/` are over it. The largest are in `src/net/transport.c`, `src/net/protocol.c`, `src/ui/app/account/app_e2ee.c` and `src/ui/components/chat/thread_panel.c`.
- Connect or delete code that nothing uses.
- Keep the README, `documentation/` and `docs/` true to the code.

### Known bugs and leftovers

**Failures the app does not explain**

- [x] The server's identity key changed: the app refuses to connect, and only says why if the sign-in window is open.
- [x] A contact's key changed: sending is blocked and Send gives no reason.
- [x] Members without a verified key cannot read your channel messages, and you are not told.
- [x] An admin warns someone: that person never sees the warning.
- [x] A file that is too large or unreadable disappears from the message box.
- [x] Huddles carry no sound, camera or shared screen, and recordings are empty.

**Smaller fixes**

- [x] Reminders: add **Restore** in the Archived tab.
- [x] Add an automated test for clicks. A click on a command or card button was broken and no test noticed.
- [x] `--no-keychain` starts with an empty local cache on every launch. Say so in the app or in `run-admin.sh`.

**Built but not connected to the app**

- [x] Sidebar drag and drop (`sidebar_channel_reorder`).
- [x] Avatar crop with zoom and pan (`media_avatar_crop_region`).
- [x] Live captions through `whisper-cli` (`captions_transcribe_*`).
- [x] Canvas checklists that toggle on click (`canvas_toggle_checklist`).
- [x] Drawing on a shared screen (`annotate_drag_*`).

**Out-of-date documentation**

- [x] README "Known Limitations", `documentation/architecture.md`, `media_pipeline.md`, `text_rendering.md`, `notifications.md` and `accessibility_and_i18n.md` list limits that have since been lifted, such as screen readers and the Windows taskbar badge.
- [x] The "Roadmap" and "Still ahead" sections of `docs/index.html`.
- [x] `CLAUDE.md` and `agents.md` tell readers to follow a "Phased Roadmap (Section 6)" that is not in the file.

---

## 1. Needed to publish release 1

Follow [`documentation/release_checklist.md`](documentation/release_checklist.md).

- [ ] **Update signing key (owner, offline):** run `clack_release keygen` and set the GitHub variable `CLACK_RELEASE_PUBKEYS`. Without it, the updater refuses every update.
- [ ] **First version tag (owner):** let CI build and verify every package. The Windows (`-setup.exe`, `.msi`, `.zip`) and Linux x86_64 packages have never been run.
- [ ] **Sign the update manifest offline and publish the draft release (owner).**
- [ ] **Make the server image public (owner):** GitHub creates `ghcr.io/gnatal/clack-server` as private.
- [ ] **Try the 5-minute VPS guide on a fresh server**, including the automatic TLS certificate and x86_64, which are both unproven.
- [ ] **Test the bots release on Linux and Windows:** bots, webhooks and cards have only been run on macOS.

## 2. Right after publishing

- [ ] **Homebrew (owner):** publish the cask to the tap.
- [ ] **Winget and Scoop (owner):** submit the generated manifests.
- [ ] **AUR (owner):** publish `clack-bin`.
- [ ] **Flathub (owner):** choose the app ID first. `dev.clack.Clack` needs control of `clack.dev`; otherwise use `io.github.gnatal.Clack`.

## 3. Bots and integrations

- [ ] **End-to-end encrypted bots:** give bots their own keys through `libclack_client`. Today the server can read what bots post.
- [ ] **Outgoing event subscriptions:** signed HTTP POSTs (`X-Clack-Signature`, HMAC-SHA256 and a replay window) for messages, reactions, joins and commands, with private addresses blocked and limited retries.
- [ ] **Incoming webhooks:** support `username` and `icon_emoji`, and add PagerDuty and Sentry adapters.
- [ ] Edit or update a card after it is posted.
- [ ] `clack-send` command-line tool for cron jobs, scripts and CI.
- [ ] Run the webhook bridge from Docker Compose and systemd.
- [ ] More built-in commands next to `/remind`, such as `/status`, `/dnd`, `/invite` and `/topic`.
- [ ] Show and manage a channel's bots in its details panel.
- [ ] Node/TypeScript bindings for `libclack_client`, and feed (RSS, status page) alerts.
- [ ] `clack-import` for Slack exports.
- [ ] Workflow Builder.

## 4. Desktop platforms

- [x] **Linux screen sharing:** the desktop portal asks which screen or window to share and PipeWire delivers its frames. Tested in a container with a real PipeWire daemon and a fake portal; see [`documentation/screen_sharing.md`](documentation/screen_sharing.md#linux-desktop-portal-and-pipewire).
- [x] **Linux idle time on Sway, Hyprland and similar:** auto-Away uses the compositor's `ext-idle-notify-v1` events. Tested in containers with a real headless Sway 1.10 and 1.11, not yet on Hyprland; see [`documentation/building_cross_platform.md`](documentation/building_cross_platform.md#6-desktop-integration).
- [x] **Windows notifications:** native toasts instead of tray balloons, and a click opens the message in that toast. Cross-compiled and partly tested under Wine, not yet seen on a Windows desktop; see [`documentation/notifications.md`](documentation/notifications.md#7-os-integration-srcuiplatformos_notifyc).
- [x] **Windows server:** `clack_server --reload` applies the config without a restart, also when the hub runs as a service, and data files are closed to other accounts. Reload was tested with the real `clack_server.exe` under Wine; the permissions still need the Windows CI run, because Wine does not store them. See [`documentation/building_cross_platform.md`](documentation/building_cross_platform.md#7-server-differences-on-windows).
- [ ] **Windows tests:** run the hub integration tests in CI.
- [ ] **Windows live captions:** `plat_run_filter` cannot start `whisper-cli` there yet.
- [ ] **Windows on ARM64:** presets exist. Add it to CI and packaging.
- [ ] **Automated desktop checks:** sign-in, calls, theme import, file dialogs and display scaling.
- [ ] Calendar sync (CalDAV). Only local `.ics` import exists, and an earlier unused version was removed.

## 5. Performance

- [x] **App heap under 10 MB.** Measured on Apple M3 Pro (macOS 27.0.1, Release `-O2`): **3.0–3.5 MB** at frame 1 and **~4.5–5.5 MB** Clack-owned dirty heap on a synced 50,000-message workspace (**77.4 MB** footprint, down from 15 MB / 26.5 MB / 99.2 MB). Raw `--bench-memory 20` delta above pre-pump `baseline_mem` is **11.4 MB** under the default macOS 27 allocator due to ~5.8 MB of post-pump AppKit/ColorSync window-chrome cache (`9.2–9.7 MB` under `MallocSpaceEfficient=1`); see [`documentation/benchmarks.md`](documentation/benchmarks.md).
- [x] **New idle CPU measurement** and cross-platform benchmark harness: **0.01% CPU** (`0.76 ms` / 10 s) and **0 UI wakeups** in `--bench-idle 10` on the synced 50,000-message workspace (`0.0%` CPU, 8 threads, 80 MB footprint in `top`), plus `plat_mem.c` Linux/Windows heap fixes, cross-platform `tools/bench/workspace_50k.sh`, and `.github/workflows/benchmarks.yml`.
- [ ] **Benchmarks on Linux and Windows hardware (owner):** run `tools/bench/workspace_50k.sh build/release` on physical Linux and Windows desktops and add the results to [`documentation/benchmarks.md`](documentation/benchmarks.md).

## 6. Security and storage limits

- [x] Stop accepting unencrypted messages from people in named channels. Older clients and `loadgen` still send them.
- [x] **Detect when the local database is replaced by an older copy.** The database and the OS keychain both hold a generation number that rises on every open and close. An older file is set aside, a banner says so, and history loads again from the server. Tested on macOS with an in-memory keychain; see [`documentation/sender_keys.md`](documentation/sender_keys.md#older-copies-of-the-file).
- [x] **Direct calls over IPv6.** The server passes on each caller's IPv4 or IPv6 address (protocol v21), and a call that loses its direct path moves to the relay. Tested on loopback only, not yet between two real IPv6 networks; see [`documentation/realtime_media.md`](documentation/realtime_media.md#2-nat-traversal-stun-lite-and-zero-knowledge-udp-relay-turn-equivalent).

## 7. Enterprise self-hosting

- [x] **Browser SSO sign-in (PKCE).** Tested end to end against a real hub and a simulated identity provider, not yet with a commercial one; see [`documentation/enterprise_self_hosting.md`](documentation/enterprise_self_hosting.md#signing-in-from-the-desktop-client).
  - [x] **Server:** the hub sends the identity provider's addresses when it refuses an SSO sign-in, or a password while passwords are off, so a new client can start. It also refuses an SSO sign-in under a user name that is not the account's own. No protocol bump, but hubs must be updated: with an older one, the client says that the server does not offer single sign-on. See [`documentation/protocol_v19.md`](documentation/protocol_v19.md#4-sso-sign-in-packet_auth-method-proto_auth_sso--4).
- [x] **Native SAML 2.0.** The hub is the SAML service provider and clients sign in as with OpenID Connect, with no protocol bump. Keycloak 26 answers were accepted by a real hub, and the full sign-in is tested with a simulated provider; not yet with Okta, Entra ID, Google or AD FS. Needs libxml2, and an HTTPS proxy in front of `/saml/*`. See [`documentation/enterprise_self_hosting.md`](documentation/enterprise_self_hosting.md#saml-20).
- [ ] SCIM Groups.
- [ ] Email invites (SMTP) and allowed email domains for sign-up.
- [ ] Key escrow to an organization's KMS. The compliance flag and badge exist, the escrow does not.
- [ ] Exports that run in the background and include attachments.

## 8. Mobile and web

- [ ] **`libclack_client`:** encrypted channels, files, calls and reactions.
- [ ] **Push relay:** device registration and APNs/FCM delivery without message content. Needs a protocol bump.
- [ ] iOS and Android apps.
- [ ] Web companion over a WebSocket bridge.
