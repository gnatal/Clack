# Clack

### Chat is not a $5,000-a-year problem.

**A free, open-source native desktop team chat client in C11 & SDL3 — with a self-hosted 650 KB C hub server, zero-knowledge end-to-end encryption, and VS Code color themes. No Electron. No browser inside. $0 per seat.**

<p>
  <a href="https://github.com/gnatal/Clack/releases/latest"><strong>Download Desktop App</strong></a> ·
  <a href="https://gnatal.github.io/Clack/"><strong>Project Website &amp; Live Theme Preview</strong></a> ·
  <a href="#why-clack">Why Clack</a> ·
  <a href="#slack-vs-clack">Slack vs. Clack</a> ·
  <a href="#vs-code-theme-engine">VS Code Themes</a> ·
  <a href="#build-and-run">Build from Source</a> ·
  <a href="documentation/self_hosting.md">Self-Host on a $5 VPS</a> ·
  <a href="LICENSE">MIT License</a>
</p>

![Your editor's theme. Now in your chat. Import any VS Code color theme JSON into Clack.](docs/assets/clack-vscode-themes.jpg)

---

## Download

Prebuilt native desktop installers are published on **[GitHub Releases](https://github.com/gnatal/Clack/releases/latest)** with SHA-256 checksums and opt-in Ed25519-signed auto-updates ([details](documentation/packaging_and_updates.md)):

| Platform | Architecture | Packages |
| :--- | :--- | :--- |
| **macOS** | Apple Silicon (`arm64`), macOS 15+ | [`.dmg` installer](https://github.com/gnatal/Clack/releases/latest) · [Homebrew Cask template](tools/package/clack.rb) |
| **Windows** | `x86_64` | [`-setup.exe`](https://github.com/gnatal/Clack/releases/latest) · [`.msi`](https://github.com/gnatal/Clack/releases/latest) · [portable `.zip`](https://github.com/gnatal/Clack/releases/latest) |
| **Linux** | `x86_64` & `arm64` | [`.AppImage`](https://github.com/gnatal/Clack/releases/latest) · [Debian/Ubuntu `.deb`](https://github.com/gnatal/Clack/releases/latest) · [Fedora/RHEL `.rpm`](https://github.com/gnatal/Clack/releases/latest) · [Flatpak manifest](deploy/flatpak/dev.clack.Clack.yml) |

Clack is free and has no paid Apple or Microsoft signing certificate, so the first launch shows a warning. Check the file against the release's `SHA256SUMS`, then:

- **macOS:** try to open Clack once, then go to **System Settings → Privacy & Security** and choose **Open Anyway**.
- **Windows:** in the SmartScreen window, choose **More info → Run anyway**.

Want to run your own hub on a $5 VPS? See the [5-minute guide](documentation/self_hosting.md#deploy-on-a-vps-in-5-minutes). Want to compile from source? Jump to [Build and Run](#build-and-run).

---

## Why Clack

> **I am sick of paying $8.75 a month, per human, so my team can send each other text.**
>
> **TEXT.** IRC servers were moving that around in the 90s on hardware weaker than your phone.

Do the math with me. A 50-person team on Slack Pro, billed monthly, pays **$437.50 a month**. That's **$5,250 a year**. For chat.

Now price a VPS: **$5 to $15 a month**. A message is a few hundred bytes and presence is a heartbeat. A 50-person team won't make a small box sweat.

So what is the seat actually paying for? A browser pretending to be a desktop app, an AI upsell, and a pricing model that bills you per head to read your own words. Stop paying, and anything older than 90 days vanishes from view.

I've been a CTO and a Head of Engineering. I've shipped real-time chat for streamers and queue systems on Kubernetes. **Chat is not a $5,000-a-year problem.**

So I built **Clack**, a native desktop client in **C11 and SDL3**. No Electron, no browser inside. The hub server is **C** too, and it runs on your machine with your data. I'm putting the public hub on a **$5 VPS** to prove the point.

It's open source and free. I'm not selling seats. I'm giving away the tool I wanted to exist. You're not alone in this, either — 37signals walked out of the cloud and published what they saved. Teams are taking their stack back.

If you're one of us — the engineers who get annoyed when a chat app takes longer to open than the conversation lasts — this is yours too. It's early, and the people who show up now get to decide what Clack becomes.

**One small ask.** If you've ever groaned at a Slack invoice, you already agree with me. Browse the repo, [**read the C server code**](server/), and tell me if chat still looks like it needs $8.75 a head.

---

## Slack vs. Clack

Measured live on the same machine (Apple M3 Pro, macOS, Release `-O2`) — full methodology in [`documentation/History_slack_vs_clack.md`](documentation/History_slack_vs_clack.md):

| Metric | Slack (Electron + Cloud) | Clack (Native C11 + Self-Hosted) |
| :--- | :--- | :--- |
| **50-person team cost** | **$5,250 / year** ($8.75/seat/mo) | **$60–$180 / year** ($5–$15 VPS, **$0/seat**) |
| **Message history** | 90-day cutoff if you stop paying | **Unlimited** (your disk, your server) |
| **Client idle RAM** | ~800 MB across 6 processes (~514 MB CPU heap) | **80 MB · 1 process** (~5 MB Clack CPU heap; 3.0–3.5 MB at frame 1, 50k-msg workspace) |
| **Idle CPU & wakeups** | ~3.2% CPU · ~67 wakeups/s (~134 threads) | **0.0% CPU · 0 UI wakeups** (0.01% CPU in `--bench-idle 10`; 8 threads) |
| **Cold start to UI** | 2–5 seconds | **113–132 ms** (signed in to a 50k-message workspace; 128–164 ms welcome screen) |
| **Install / binary size** | 503 MB app bundle (client only) | **1.6 MB client + 650 KB server** (`11.45 MiB` RSS) |
| **1,000 encrypted msgs** | Throttled at ~1 msg/s/channel | **48.43 ms total · 98 µs p99** (60,419 msgs/s burst) |
| **250 clients × 20 ch** | Multi-tier SaaS fleet | **4.33 ms p99 fan-out** on one 650 KB C binary |
| **Privacy & search** | Plaintext on vendor cloud | **Zero-knowledge E2EE** + **~1 ms** encrypted local FTS5 |
| **UI theming** | Sidebar color tweaks only | **12 VS Code presets + `.json` theme import** |

---

## VS Code Theme Engine

Import any Visual Studio Code `*-color-theme.json` file straight into Clack and restyle the entire client live — no restart, no plugin, no Electron:

- **Import any `.json` theme:** Press **Cmd/Ctrl+,** (or click the gear icon in the sidebar) → **Appearance** → **Import VS Code Theme (.json)...** and pick any theme from `~/.vscode/extensions/` (or export your active VS Code theme via *Developer: Generate Color Theme From Current Settings*), or drop `.json` files into `<data-dir>/themes/`.
- **12 built-in VS Code presets:** Dark+, Light+, One Dark Pro, Monokai, Dracula, Solarized Dark & Light, GitHub Dark & Light, Tokyo Night, High Contrast Dark & Light — switch live at runtime with auto-contrast text.
- **Full workbench + syntax mapping:** Maps VS Code `colors` (surfaces, focus rings, buttons, links) and TextMate `tokenColors` (syntax-highlighted fenced code blocks in chat).
- **Hardened C11 JSONC parser:** Supports `//` and `/* */` comments and trailing commas, with UTF-8 validation, a 512 KiB size cap, a 32-level nesting bound, sanitized IDs, and dedicated fuzzing (`fuzz_theme_json`).

Try the interactive preset switcher on the **[project website](https://gnatal.github.io/Clack/#themes)** or read [`documentation/theming.md`](documentation/theming.md).

---

## Screenshots

| Live session: color emoji, RTL text, custom animated emotes, inline media & reactions | Emoji picker & custom server emotes |
| :---: | :---: |
| ![Clack main window](docs/assets/clack-feed.jpg) | ![Clack emoji picker](docs/assets/clack-picker.jpg) |

---

## What Works Today

**Status:** **Part 22 is complete (`PROTO_VERSION = 20`).** Clack targets **macOS, Linux and Windows**, with a CI build and test job for each. It is already a daily-driver native chat stack with zero-knowledge E2EE:

- **Channels, Workspace Structure & Federation:** Public & private channels with a channel browser and one-click join, topics, descriptions, rename, read-only archive, and delete. Group DMs (3–9 people) convertible to private channels. Encrypted custom sidebar sections, starred channels, *All Unreads* filter, and A–Z / recent sorting synced across devices. **Bookmarks bar**, **E2EE Canvases** (CRDT markdown docs with clickable checklists), **E2EE Lists** (typed tables with sort, filter, and row comments), scoped **guest accounts**, and signed **hub-to-hub federation** for shared channels.
- **Messaging Core & Productivity:** E2EE **threads** with side panel and **Threads** inbox, author-authenticated edit & delete tombstones, multi-line composer with Markdown & VS Code syntax-highlighted code blocks, clickable links with opt-in unfurling, **Pinned messages**, **Later** bookmarks, `/remind` **reminders**, **Scheduled messages**, forward & inline quote, collapsible **Code/Text Snippets**, opt-in translation, typing indicators, opt-in read receipts, `clack://` permalinks, persistent drafts, and an offline compose queue.
- **Mentions, Native Notifications & Presence:** `@mentions`, **@groups**, `@here`/`@channel`/`@everyone`, and `#channel` links evaluated locally after decryption (the hub never learns who was mentioned), **Activity** view, native desktop banners, Dock badge, menu-bar/tray icon, sounds, per-channel notification levels & mute, **DND** snooze & quiet hours, keyword alerts, automatic idle **Away**, expiring emoji statuses, and rich clickable **profile cards**.
- **Zero-Knowledge E2EE & Account Security:** Ed25519 + X25519 identities with TOFU pinning and 60-digit safety numbers, **Sender Keys** hash ratchet for group channels (with rotation on leave/kick), encrypted attachments, page-by-page XChaCha20-Poly1305 encrypted SQLite cache with **~1 ms local FTS5 search** (`Cmd/Ctrl+F`), Argon2id password hashing, **TOTP 2FA** with Clay-rendered QR codes & recovery codes, password change & account deletion, SAS 6-digit **multi-device linking**, and 160-bit recovery-key backups.
- **Calls, Media & Emoji:** Real-time E2EE **voice and video calls** (Opus VoIP, NLMS echo cancellation, noise suppression, adaptive jitter buffer, VP8 video grid, Relay-Only IP privacy mode, mid-call device hot-plug). Inline images, audio, video & file attachments (up to 25 MB) decoded off the UI thread, full color emoji (ZWJ, skin tones, flags), UAX #9 character-level bidi, and custom animated emotes.
- **Administration & Compliance (Part 21, `protocol_v19`):** Owner/Admin/Member/Guest roles, channel managers and announcement-only channels, an in-app **Admin Console** (users, channels, invites, emotes, storage, moderation, audit), end-to-end encrypted message reports, retention with segment compaction and blob GC, a hash-chained audit log (`--verify-audit`, JSONL for SIEM), Slack-compatible ZIP export (`clack_export`), SCIM 2.0, OpenID Connect (PKCE) and SAML 2.0 single sign-on in the browser, information barriers, and a signed legal-hold shield badge — [`documentation/enterprise_self_hosting.md`](documentation/enterprise_self_hosting.md), [`documentation/protocol_v19.md`](documentation/protocol_v19.md)
- **Bots & Integrations (`protocol_v20`):** Bot accounts with scoped tokens and a `BOT` badge, slash commands with autocomplete and only-you answers, interactive cards with buttons and menus, Slack-compatible incoming webhooks, and an **Apps & Integrations** tab in the Admin Console. Python and C starter bots, polls, standups, issue lookups, and a bridge for GitHub, GitLab, Alertmanager, Grafana, Uptime Kuma, Linear and Jira are in [`tools/bots/`](tools/bots/README.md). What bots post is not end-to-end encrypted ([`documentation/bots.md`](documentation/bots.md)).
- **Performance, Installers, Accessibility & i18n (Part 22):** **113–132 ms** signed-in cold start on a 50k-message workspace (`128–164 ms` welcome screen), **3.0–3.5 MB** frame-1 app heap, **77–80 MB** idle footprint after syncing 50k messages, and **0.01% idle CPU / 0 UI wakeups** ([`documentation/benchmarks.md`](documentation/benchmarks.md)), FFmpeg loaded only on first use, `.dmg`, `.exe`/`.msi`, `.AppImage`/`.deb`/`.rpm`/Flatpak, an opt-in **Ed25519-signed auto-updater** with rollback/freeze protection and self-hosted mirrors ([`documentation/packaging_and_updates.md`](documentation/packaging_and_updates.md)), VoiceOver support, `Tab`/`F6` keyboard focus with focus rings, and five UI languages including right-to-left Arabic ([`documentation/accessibility_and_i18n.md`](documentation/accessibility_and_i18n.md)). Companions get **`libclack_client`**, a small C ABI, plus a content-free mobile wake-up push format ([`documentation/companions.md`](documentation/companions.md)).
- **Production Self-Hosting & Multi-Workspace:** One 650 KB C binary (`clack_server`) with TOML config, `SIGHUP` reload, native TLS 1.3 & IPv6 dual-stack, `/healthz`, Prometheus `/metrics`, invite-only registration (`clack://invite/…`), hot verified backups, Docker Compose + Caddy & `systemd` packaging, rolling `mmap` segment logs with CRC-32 crash recovery, and up to **9 simultaneous workspaces** in one window (`Cmd/Ctrl+1`–`9`).

<details>
<summary><strong>Part-by-part history &amp; protocol documentation (Parts 1–22)</strong></summary>

- **Part 22:** Benchmarks & memory work (shared fonts, growable tables, reaction pool, lazy FFmpeg), native installers & Ed25519 auto-updater, accessibility tree + NSAccessibility, keyboard focus, `locales/*.json` with RTL, `libclack_client` C ABI, zero-knowledge push payloads, segment-directory lock — [`documentation/benchmarks.md`](documentation/benchmarks.md), [`documentation/packaging_and_updates.md`](documentation/packaging_and_updates.md), [`documentation/accessibility_and_i18n.md`](documentation/accessibility_and_i18n.md), [`documentation/companions.md`](documentation/companions.md)
- **Part 21 (`protocol_v19`):** Admin Console, roles, moderation, retention, audit log, export, SCIM, OIDC and SAML — [`documentation/enterprise_self_hosting.md`](documentation/enterprise_self_hosting.md), [`documentation/protocol_v19.md`](documentation/protocol_v19.md)
- **Part 17:** Linux (Wayland/X11, x86_64 & arm64) and Windows (x86_64) builds behind a small `src/platform/` layer, Secret Service & Windows Credential Manager keychains, Windows banners & idle detection, `clack://` registration on Linux & Windows, 3-OS GitHub Actions CI, `.dmg`/`.deb`/`.AppImage`/`.zip`/installer artifacts — [`documentation/building_cross_platform.md`](documentation/building_cross_platform.md)
- **Part 16 (`protocol_v15`):** Public/private channels, browser, topics, archive/delete, group DMs, encrypted sidebar sections & stars, Bookmarks bar, E2EE Canvases & Lists, guests, hub-to-hub federation — [`documentation/protocol_v15.md`](documentation/protocol_v15.md)
- **Part 15 (`protocol_v14`):** Client-side `@mentions`, `@groups`, Activity view, native notifications, tray/Dock badge, DND, keyword alerts, Away/expiring emoji status, rich profile cards, password change/delete account, TOTP 2FA, SAS multi-device linking & recovery-key backup — [`documentation/protocol_v14.md`](documentation/protocol_v14.md), [`documentation/notifications.md`](documentation/notifications.md)
- **Part 14 (`protocol_v13`):** Pinned messages, Later bookmarks, `/remind` reminders, Scheduled messages, forward/quote, snippets, opt-in translation, Mark Unread / All Unreads, typing indicators, opt-in read receipts, `clack://` permalinks — [`documentation/protocol_v13.md`](documentation/protocol_v13.md)
- **Part 13 (`protocol_v12`):** Production self-hosting kit (TOML, `SIGHUP`, TLS 1.3, IPv6, `/healthz`, `/metrics`, invite-only registration, hot backups, Docker/systemd) & 9-workspace Activity Bar — [`documentation/self_hosting.md`](documentation/self_hosting.md), [`documentation/protocol_v12.md`](documentation/protocol_v12.md)
- **Part 12:** E2EE threads & Threads inbox, author-authenticated edit/delete, multi-line Markdown composer with syntax highlighting, opt-in link unfurling, persistent drafts & offline queue — [`documentation/markdown_and_unfurling.md`](documentation/markdown_and_unfurling.md)
- **Part 11:** Runtime VS Code theme engine (`UiTheme`, 12 presets, `*-color-theme.json` import), 5-tab Preferences, live zoom (75%–150%), density, Reduced Motion, color emoji in names, UAX #9 bidi — [`documentation/theming.md`](documentation/theming.md)
- **Part 10:** Group E2EE (Sender Keys hash ratchet), page-encrypted SQLite VFS, ~1 ms local FTS5 search — [`documentation/sender_keys.md`](documentation/sender_keys.md)
- **Part 9:** Ed25519 + X25519 identities, TOFU pinning, 60-digit safety numbers, E2EE DMs & attachments — [`documentation/e2ee_protocol.md`](documentation/e2ee_protocol.md)
- **Part 8:** `TCP_NODELAY`, append-only `mmap` `SegmentLog` with CRC-32 crash recovery, zero-copy single-encode fan-out, per-user byte quotas — [`documentation/storage_engine.md`](documentation/storage_engine.md)
- **Part 7:** 24-byte binary wire framing over socket `RingBuf`s, 64 KiB `MessageWindow` arenas, `SlabRing`, `SDL_WaitEventTimeout(-1)` 0-wakeup idle, Page 0 GPU glyph/emoji batching — [`documentation/wire_protocol_v2.md`](documentation/wire_protocol_v2.md), [`documentation/memory_arenas.md`](documentation/memory_arenas.md)
- **Part 6 (`protocol_v7`):** E2EE real-time voice & video calls (Opus, NLMS AEC, VP8, Relay-Only privacy) — [`documentation/realtime_media.md`](documentation/realtime_media.md), [`documentation/protocol_v7.md`](documentation/protocol_v7.md)
- **Part 5 (`protocol_v5`–`v6`):** Argon2id accounts, macOS Keychain tokens, hub identity pinning, profiles & EXIF-stripped avatars, DMs, full-window media viewer — [`documentation/auth_and_profiles.md`](documentation/auth_and_profiles.md), [`documentation/protocol_v5.md`](documentation/protocol_v5.md), [`documentation/protocol_v6.md`](documentation/protocol_v6.md)
- **Parts 1–4 (`protocol_v2`–`v4`):** C hub server, channels, virtualized 3-pane UI, media pipeline, inline audio/video, color emoji, RTL, animated custom emotes & reactions — [`documentation/architecture.md`](documentation/architecture.md), [`documentation/media_pipeline.md`](documentation/media_pipeline.md), [`documentation/server_architecture.md`](documentation/server_architecture.md), [`documentation/text_rendering.md`](documentation/text_rendering.md), [`documentation/db_schema.md`](documentation/db_schema.md)

</details>

---

## Build and Run

Prebuilt packages for every OS are attached to each tagged [release](https://github.com/gnatal/Clack/releases). To build from source:

### Dependencies

**macOS (Homebrew)**

```sh
brew install cmake ninja pkgconf sdl3 sdl3_ttf libsodium sqlite ffmpeg opus libpng openssl@3
```

**Debian 13 / Ubuntu 25.04+ (apt)**

```sh
sudo apt install build-essential cmake ninja-build pkg-config \
    libsdl3-dev libsdl3-ttf-dev libsqlite3-dev libsodium-dev libssl-dev libxml2-dev libpng-dev \
    libopus-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev \
    libswresample-dev libsecret-1-dev libpipewire-0.3-dev fonts-noto-core fonts-noto-color-emoji
```

**Arch Linux (pacman)**

```sh
sudo pacman -S --needed base-devel cmake ninja pkgconf sdl3 sdl3_ttf sqlite \
    libsodium openssl libxml2 opus ffmpeg libpng libsecret libpipewire noto-fonts noto-fonts-emoji
```

**Windows (MSYS2 UCRT64 shell)**

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,sdl3,sdl3-ttf,sqlite3,libsodium,ffmpeg,opus,libpng,openssl,libxml2}
```

Fedora, older distributions, MSVC status and packaging are covered in [`documentation/building_cross_platform.md`](documentation/building_cross_platform.md).

Clay v0.14 is vendored in `third_party/clay.h`.

### Build and test

```sh
git clone https://github.com/gnatal/Clack.git
cd Clack

# Debug: strict warnings + AddressSanitizer + UndefinedBehaviorSanitizer
cmake --preset debug
cmake --build --preset debug
ctest --preset debug

# Release (optimised, hardening flags, no sanitizers)
cmake --preset release
cmake --build --preset release

# Linux: linux-debug / linux-release (fail if libsecret is missing)
# Windows (MSYS2 UCRT64): windows-debug / windows-release (no sanitizers)
cmake --preset linux-debug && cmake --build --preset linux-debug && ctest --preset linux-debug

# Linux & Windows: make clack:// links open this build
./build/linux-debug/clack --register-url-handler

# Leak check (macOS has no LeakSanitizer; use the built-in `leaks` tool)
for t in build/release/test_*; do leaks --atExit -- "$t" | grep "leaks for"; done

# Fuzz targets: replay drivers run in ctest. With an LLVM clang that ships
# libFuzzer (brew install llvm), CLACK_FUZZ=ON also builds real fuzzers:
#   cmake -B build/fuzz -DCLACK_FUZZ=ON -DCMAKE_C_COMPILER="$(brew --prefix llvm)/bin/clang"
#   cmake --build build/fuzz --target fuzz_media fuzz_protocol fuzz_theme_json \
#       fuzz_server_config fuzz_scim fuzz_segment_log
#   ./build/fuzz/fuzz_media -max_total_time=600 tests/fixtures/media
#   ./build/fuzz/fuzz_segment_log -max_total_time=600 tests/fixtures/segment_log
```

### Run a hub and two clients on one machine

The quick way: `./run.sh` builds the debug preset, starts a hub on `127.0.0.1:7200`, and opens two clients (`alice` and `bob`). Close every window or press `Ctrl+C` to stop everything.

```sh
./run.sh                         # build debug, start hub + alice & bob
./run.sh carol dave              # other usernames
./run.sh --release               # run release build
./run.sh --no-keychain           # isolated sandbox on port 7201 (no keychain prompts)
./run.sh --no-keychain --fresh   # wipe sandbox first
```

On macOS, run `tools/dev-codesign-setup.sh` once so rebuilds keep the same code-signing identity and don't re-prompt the keychain.

Or start the pieces by hand in three terminals:

```sh
# Terminal 1: the hub (messages in clack-server.db, files in clack-server-blobs/)
./build/release/clack_server --port 7200 --local --registration open

# Terminal 2: first user (opens on the welcome screen)
./build/release/clack

# Terminal 3: second user on the same machine
./build/release/clack --data-dir /tmp/clack-bob
```

> **macOS note:** avoid ports 5000 and 7000 (used by AirPlay Receiver).

### Build only the client or only the server

The client and the hub are separate programs. Build just the one a machine needs (works on macOS, Linux, and Windows from the MSYS2 UCRT64 shell):

```sh
cmake --preset client-release && cmake --build --preset client-release   # -> build/client-release/clack
cmake --preset server-release && cmake --build --preset server-release   # -> build/server-release/clack_server
```

### Hub on this machine, client on another (ngrok)

Run the hub here and expose it with an [ngrok](https://ngrok.com) TCP tunnel, then connect from any other machine (for example Windows):

```sh
# Machine A (the hub). --local: only the ngrok agent can reach it directly.
mkdir -p ~/clack-hub && cd ~/clack-hub          # the hub keeps its database here
/path/to/Clack/build/server-release/clack_server --port 7200 --local

# Machine A, second terminal: public TCP tunnel to the hub.
ngrok tcp 7200
#   Forwarding  tcp://0.tcp.ngrok.io:12345 -> localhost:7200

# Machine A, third terminal (same directory as the hub): one invite.
cd ~/clack-hub && /path/to/Clack/build/server-release/clack_server --create-invite
#   Share as: clack://invite/<host>:7200/55ZGF-7AX3W-F6E5E-0AYQD
```

On machine B, start `clack` (or `clack.exe`) and paste the invite into the server field, with `<host>:7200` replaced by the ngrok address: `clack://invite/0.tcp.ngrok.io:12345/55ZGF-7AX3W-F6E5E-0AYQD`. Then pick a name and password and **Create an account**. For a quick private test you can skip invites with `--registration open` instead, and type `0.tcp.ngrok.io:12345` as the server.

Notes:
- Use `ngrok tcp`, not `ngrok http`: Clack speaks its own binary protocol, not HTTP. ngrok asks for a verified account before it opens TCP tunnels.
- The tunnel is plain TCP, which is fine: messages are end-to-end encrypted, and the client pins the hub's key on first connect (compare the fingerprint in the sign-in dialog with the one `clack_server` logs).
- The ngrok address changes each time ngrok restarts unless you reserve one. After it changes, edit the server address in the client.
- Calls will not connect through the tunnel: the call relay uses UDP, and ngrok forwards TCP only. Chat, files and everything else work.

### Self-host on a $5 VPS

Point a domain at the server, then (from the first published release on):

```sh
curl -fsSLO https://github.com/gnatal/Clack/releases/latest/download/install-vps.sh
sudo bash install-vps.sh
```

It sets up Docker + Caddy or systemd + a static binary, with a TLS certificate and daily backups, and ends with a one-time invite link. The [5-minute guide](documentation/self_hosting.md#deploy-on-a-vps-in-5-minutes) covers DNS, ports and upgrades. From a checkout, with Compose:

```sh
cd deploy && cp .env.example .env      # set CLACK_DOMAIN and TLS paths
docker compose -f docker-compose.yml -f docker-compose.build.yml --profile caddy up -d --build
docker compose logs clack              # one-time bootstrap invite
docker compose exec clack clack_server --create-invite --expires 7d --max-uses 1
```

Paste the printed `clack://invite/…` link into the client's server field to auto-fill host, TLS, and invite code. A hardened `systemd` unit and commented `clack-server.toml.example` live in [`deploy/`](deploy/). See [`documentation/self_hosting.md`](documentation/self_hosting.md).

---

### Load testing & benchmarks

```sh
# Hub with limits raised for bots (the defaults are for humans)
./build/release/clack_server --port 7200 --rate-burst 1000 --rate-per-sec 1000 \
    --register-burst 1000 --register-per-sec 1000

# 50 bots, 5 channels, a post every 100 ms per bot; alice is invited to all
./build/release/clack_loadgen --bots 50 --channels 5 --interval-ms 100 --invite alice

# Measure frame cost while it runs (scrolls through history as it goes)
./build/release/clack --name alice --channel <prefix>-0 --bench-frames 3000

# Part 7 wire framing throughput (> 6M frames/sec) & 10k switches / 50k messages stress test
./build/release/test_bench_part7

# Measure cold-start to first interactive frame and RSS
./build/release/clack --bench-startup --no-keychain

# Part 22: cold start + memory on a throwaway 50,000-message workspace
tools/bench/workspace_50k.sh build/release
```

### Controls

| Key / action | Does |
| :--- | :--- |
| `Cmd/Ctrl+,` or gear icon in sidebar | Open Preferences (VS Code themes, Display, Profile, Notifications, Security, Audio/Cam, Account) |
| `Cmd/Ctrl +` / `Cmd/Ctrl -` / `Cmd/Ctrl 0` | Zoom text (75%–150%) / reset zoom |
| `Cmd/Ctrl+1`–`9` | Switch between up to 9 self-hosted workspaces |
| Click a channel, or `Alt+↑` / `Alt+↓` | Switch channel |
| `Alt+Shift+↑` / `Alt+Shift+↓` | Jump to next / previous unread channel |
| `Cmd/Ctrl+N`, or `+` in sidebar | Create a channel |
| `Cmd/Ctrl+I`, or `+ Invite` in header | Invite a user to the current channel |
| `Cmd/Ctrl+F`, or search icon in header | Search local encrypted history (`↑`/`↓`, `Enter` to jump) |
| `Enter` / `Shift+Enter` | Send (or confirm dialog) / insert newline in composer |
| `Escape` | Close dialog or clear selection |
| `Cmd/Ctrl+O`, `+` in composer, or drag & drop | Attach a file (up to 25 MB) |
| `Cmd/Ctrl+E`, or smiley icon in composer | Emoji picker (last tab holds custom emotes & **Add emote...**) |
| Type `@`, `#`, or `:` (2+ letters) | Autocomplete mentions/groups, `#channels`, or `:emoji:` shortcodes |
| Hover a message | React, reply in thread, forward, pin, save for Later, or copy link |
| `F6` / `Shift+F6` | Move keyboard focus between sidebar, feed, composer and side panel |
| `Tab` / `Shift+Tab` (empty composer or focus mode) | Move between controls; `Enter`/`Space` presses, `Escape` leaves |

### Client & Hub CLI Options

<details>
<summary><strong>Client options (<code>clack --help</code>)</strong></summary>

```text
--name <user>            1-32 of A-Z a-z 0-9 . _ - (optional: defaults to last signed-in account)
--server <host:port>     Hub address (default 127.0.0.1:7200; IPv6 as [::1]:7200)
--tls                    Connect with TLS 1.3 (verified against system store)
--tls-ca <file>          TLS with custom CA bundle (self-signed hubs; implies --tls)
--channel <name>         Channel to open at startup (default general)
--db <path>              Local cache, requires --name (attachments in <path>-media/)
--data-dir <dir>         Data directory instead of OS app-data folder
--font <path.ttf>        Use a specific font
--screenshot <file.bmp>  Render ~1.5 s, save a screenshot and exit
--bench-frames <n>       Profile n frames while scrolling, log stats, exit
--bench-startup          Measure cold-start to first frame, log RSS & batch stats, exit
--bench-memory <s>       Log app heap, footprint and resident size after s seconds, exit
--bench-idle <s>         Settle, then measure idle CPU and UI wakeups over s seconds, exit
--password-stdin         Read the password for --name from standard input (scripts, benchmarks)
--no-keychain            No OS keychain (session in memory; empty local cache every launch)
--forget-hub-key         Trust a new hub identity key once (after a confirmed reinstall)
```

</details>

<details>
<summary><strong>Hub options (<code>clack_server --help</code>)</strong></summary>

Every setting is a CLI flag, a `CLACK_*` environment variable, and a TOML key (see [`deploy/clack-server.toml.example`](deploy/clack-server.toml.example)):

```text
--config <file.toml>     Read settings from a TOML file (or CLACK_CONFIG)
--port <n>               Listen port (default 7200)
--bind <addr>            Listen address (default :: = IPv4 + IPv6)
--local                  Bind loopback only
--registration <mode>    open | invite_only | closed (default invite_only)
--tls-cert / --tls-key   Serve TLS 1.3 with these PEM files
--admin-port <n>         Serve /healthz and /metrics on 127.0.0.1:<n>
--db / --blob-dir / --seg-dir   Storage paths
```

Maintenance commands (safe while the hub is running):

```text
--create-invite [--expires 7d] [--max-uses 1]   Print a new invite code and clack://invite/ link
--list-invites / --revoke-invite <code>
--reset-code <name>      One-time password reset code (valid 1 hour)
--backup <dir> / --verify-backup <dir>
--set-role <name> --role member|admin|owner
--verify-audit / --audit-jsonl <file|->        Check the audit hash chain / export it for SIEM
--verify-export <zip>    Check an export archive against its manifest
--scim-token             Print a new SCIM bearer token and the hash for [scim] token_hash
```

With the hub stopped (a live hub exports from the Admin Console instead):

```text
--export <file.zip> [--export-user <name>]      Slack-compatible export (also: clack_export)
```

</details>

---

## Known Limitations

- **Linux without a Secret Service:** On a desktop with no GNOME Keyring/KWallet/KeePassXC (or over SSH), the session stays in memory and the password is asked on each launch. Nothing is written to disk in its place.
- **Linux screen sharing:** tested with a real PipeWire daemon and a simulated desktop portal, not yet on a real GNOME, KDE or wlroots desktop ([`documentation/screen_sharing.md`](documentation/screen_sharing.md#linux-desktop-portal-and-pipewire)).
- **Auto-Away on Wayland:** tested on a headless Sway, not yet on Hyprland. With older compositors (Sway 1.10), it stops after the first call or video until Clack restarts ([`documentation/building_cross_platform.md`](documentation/building_cross_platform.md#6-desktop-integration)).
- **Windows:** native toasts have not been checked on a Windows desktop yet, and the taskbar badge is a red dot without a number. `clack_server --reload` replaces `SIGHUP`; the data-folder permissions have only been tested in memory, not on a Windows disk. Build with MinGW-w64 (MSYS2); MSVC builds are untested.
- **Notification clicks:** clicking a banner opens the message on Windows only ([`documentation/notifications.md`](documentation/notifications.md#10-known-limits)).
- **Hub TOFU key:** The hub's Ed25519 identity key is trusted on first use; compare the fingerprint in the sign-in dialog with your hub operator on first connect.
- **Avatar rotation:** Photos cannot be rotated, and EXIF orientation is ignored, so some phone photos come out sideways.
- **Single sign-on:** browser sign-in (OpenID Connect with PKCE) is tested against a simulated identity provider, not yet against Okta, Entra ID, Google or Keycloak. SAML 2.0 was also checked against Keycloak 26, without single logout, encrypted assertions or sign-in from the provider's portal. A provider that insists on a client secret is not supported ([`documentation/enterprise_self_hosting.md`](documentation/enterprise_self_hosting.md#signing-in-from-the-desktop-client)).
- **Screen readers:** VoiceOver (macOS) works. The Windows UI Automation bridge is built but has not been tested with Narrator or NVDA. The Linux AT-SPI2 bridge is incomplete: Clack does not register with the accessibility registry, so Orca does not find it ([`documentation/accessibility_and_i18n.md`](documentation/accessibility_and_i18n.md#platform-bridges)).
- **Benchmarks & memory:** Frame-1 app heap is **3.0–3.5 MB** and Clack's own allocations on a synced 50,000-message workspace are **~4.5–5.5 MB** dirty (**77–80 MB** footprint); on macOS 27, `--bench-memory 20` reports **11.4 MB** raw delta above the pre-pump SDL baseline because AppKit/ColorSync allocates ~5.8 MB dirty when painting native window chrome (`9.2–9.7 MB` under `MallocSpaceEfficient=1`). Physical Linux and Windows hardware benchmarks have not been run yet (see [`documentation/benchmarks.md`](documentation/benchmarks.md)).
- **Companions:** `libclack_client` does not implement E2EE yet (sending text works for bot accounts; people need E2EE support before posting through it), and the mobile push relay service and the web companion are designed but not built ([`documentation/companions.md`](documentation/companions.md)).
- **Bots:** what bots post, and the commands and presses people send them, can be read by the server; bots cannot read encrypted messages. Outgoing event subscriptions and editing a posted card are not built yet ([`documentation/bots.md`](documentation/bots.md)).
- **Direct calls try one address:** Peer-to-peer call media works over IPv4 and IPv6, but Clack only tries the address each person connects to the hub from; when that fails, the call goes through the hub's relay.
- **Encrypted cache:** An older copy of the local database is detected on the next start, but a deleted database, a deleted keychain entry or a copy made and restored within one crashed session is not (see [`documentation/sender_keys.md`](documentation/sender_keys.md#known-limitations)).
- **Attachments:** Interrupted uploads resume, but downloads start again from the beginning; one audio/video file plays at a time (see [`documentation/media_pipeline.md`](documentation/media_pipeline.md#7-known-limitations)).

---

## License

Clack is released under the [MIT License](LICENSE). The vendored [`third_party/clay.h`](third_party/clay.h) keeps its own zlib/libpng license, stated at the end of that file.
