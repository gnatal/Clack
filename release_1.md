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
- [ ] Members without a verified key cannot read your channel messages, and you are not told.
- [ ] An admin warns someone: that person never sees the warning.
- [ ] A file that is too large or unreadable disappears from the message box.

**Smaller fixes**

- [ ] Reminders: add **Restore** in the Archived tab.
- [ ] Add an automated test for clicks. A click on a command or card button was broken and no test noticed.
- [ ] `--no-keychain` starts with an empty local cache on every launch. Say so in the app or in `run-admin.sh`.

**Built but not connected to the app**

- [ ] Sidebar drag and drop (`sidebar_channel_reorder`).
- [ ] Avatar crop with zoom and pan (`media_avatar_crop_region`).
- [ ] Live captions through `whisper-cli` (`captions_transcribe_*`).
- [ ] Canvas checklists that toggle on click (`canvas_toggle_checklist`).
- [ ] Drawing on a shared screen (`annotate_drag_*`).

**Out-of-date documentation**

- [ ] README "Known Limitations", `documentation/architecture.md`, `media_pipeline.md`, `text_rendering.md`, `notifications.md` and `accessibility_and_i18n.md` list limits that have since been lifted, such as screen readers and the Windows taskbar badge.
- [ ] The "Roadmap" and "Still ahead" sections of `docs/index.html`.
- [ ] `CLAUDE.md` and `agents.md` tell readers to follow a "Phased Roadmap (Section 6)" that is not in the file.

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

- [ ] **Linux screen sharing:** read the PipeWire stream. The portal request exists, but capture returns `ERR_UNAVAILABLE`.
- [ ] **Linux idle time on Sway, Hyprland and similar:** auto-Away never triggers there.
- [ ] **Windows notifications:** native toasts instead of tray balloons.
- [ ] **Windows server:** reload the config without a restart, and restrict data folder permissions.
- [ ] **Windows tests:** run the hub integration tests in CI.
- [ ] **Windows on ARM64:** presets exist. Add it to CI and packaging.
- [ ] **Automated desktop checks:** sign-in, calls, theme import, file dialogs and display scaling.
- [ ] Calendar sync (CalDAV). Only local `.ics` import exists, and an earlier unused version was removed.

## 5. Performance

- [ ] **App heap under 10 MB.** Measured: about 15 MB at the first frame and 26.5 MB with a synced 50,000-message workspace.
- [ ] **Benchmarks on Linux and Windows hardware**, and a new idle CPU measurement.

## 6. Security and storage limits

- [ ] Stop accepting unencrypted messages from people in named channels. Older clients and `loadgen` still send them.
- [ ] Detect when the local database is replaced by an older copy.
- [ ] Direct calls over IPv6. They work today, but only through the server's relay.

## 7. Enterprise self-hosting

- [ ] **Browser SSO sign-in (PKCE).** The server side is done.
- [ ] Native SAML 2.0. An OIDC bridge works today.
- [ ] SCIM Groups.
- [ ] Email invites (SMTP) and allowed email domains for sign-up.
- [ ] Key escrow to an organization's KMS. The compliance flag and badge exist, the escrow does not.
- [ ] Exports that run in the background and include attachments.

## 8. Mobile and web

- [ ] **`libclack_client`:** encrypted channels, files, calls and reactions.
- [ ] **Push relay:** device registration and APNs/FCM delivery without message content. Needs a protocol bump.
- [ ] iOS and Android apps.
- [ ] Web companion over a WebSocket bridge.
