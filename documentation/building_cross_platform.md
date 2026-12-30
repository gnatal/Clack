# Building Clack on macOS, Linux and Windows (Part 17)

Clack is one C11 code base for three desktop OSes. This document covers the
dependencies for each OS, the CMake presets, what CI runs, and where the
platform-specific code lives.

## 1. Supported targets

| OS | Architectures | Toolchain | Sanitizers | Keychain backend |
| --- | --- | --- | --- | --- |
| macOS 13+ | arm64 | Apple clang | ASan + UBSan (Debug) | Keychain Services (`keychain_macos.c`) |
| Linux (glibc, Wayland or X11) | x86_64, arm64 | GCC or clang | ASan + UBSan (Debug) | Secret Service through libsecret (`keychain_linux.c`) |
| Windows 10/11 | x86_64 | MinGW-w64 GCC (MSYS2 UCRT64) | none (MinGW has no sanitizer runtime) | Credential Manager (`keychain_win32.c`) |

Use MinGW-w64 on Windows, not MSVC. The code relies on GCC/clang attributes (printf
format checks), C11 atomics and pthreads, and one GCC toolchain on Windows
keeps the warning set identical to Linux. CMake has flags for MSVC (`/W4 /WX`),
but no CI job builds with it, so expect it to need work.

The renderer is SDL3's GPU/2D renderer on every OS. On Windows SDL picks
Direct3D 11 or 12; on Linux it picks Vulkan or OpenGL and runs natively on
Wayland, falling back to X11.

## 2. Dependencies

### macOS (Homebrew)

```sh
brew install cmake ninja pkgconf sdl3 sdl3_ttf sqlite libsodium ffmpeg opus libpng openssl@3
```

### Debian 13 (trixie) / Ubuntu 25.04+

`tools/ci/install-deps-debian.sh` is the exact list CI uses:

```sh
sudo apt install build-essential cmake ninja-build pkg-config \
    libsdl3-dev libsdl3-ttf-dev libsqlite3-dev libsodium-dev libssl-dev libxml2-dev libpng-dev \
    libopus-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev \
    libswresample-dev libsecret-1-dev libpipewire-0.3-dev \
    fonts-noto-core fonts-noto-color-emoji
```

Older releases (Debian 12, Ubuntu 24.04) do not package SDL3; build SDL3 and
SDL3_ttf from source first or use the AppImage.

### Arch Linux

```sh
sudo pacman -S --needed base-devel cmake ninja pkgconf sdl3 sdl3_ttf sqlite \
    libsodium openssl libxml2 opus ffmpeg libpng libsecret libpipewire noto-fonts noto-fonts-emoji
```

### Fedora 42+

```sh
sudo dnf install gcc cmake ninja-build pkgconf-pkg-config SDL3-devel SDL3_ttf-devel \
    sqlite-devel libsodium-devel openssl-devel libxml2-devel libpng-devel opus-devel ffmpeg-free-devel \
    libsecret-devel pipewire-devel google-noto-sans-fonts google-noto-color-emoji-fonts
```

### Windows (MSYS2)

1. Install MSYS2 from <https://www.msys2.org/> and open the **UCRT64** shell.
2. Install the toolchain and libraries:

```sh
pacman -S --needed git zip \
    mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-sdl3 mingw-w64-ucrt-x86_64-sdl3-ttf \
    mingw-w64-ucrt-x86_64-sqlite3 mingw-w64-ucrt-x86_64-libsodium \
    mingw-w64-ucrt-x86_64-ffmpeg mingw-w64-ucrt-x86_64-opus mingw-w64-ucrt-x86_64-libpng mingw-w64-ucrt-x86_64-openssl \
    mingw-w64-ucrt-x86_64-libxml2
```

Build from the same UCRT64 shell. To run `clack.exe` outside it, either add
`C:\msys64\ucrt64\bin` to `PATH` or use `tools/package/windows.sh`, which
copies the needed DLLs next to the executables.

## 3. Presets

| Preset | OS | Build type | Notes |
| --- | --- | --- | --- |
| `debug` / `release` | any | Debug / Release | The original presets; Debug has ASan + UBSan. |
| `release-macos` | macOS | Release | arm64, macOS 13 deployment target. |
| `linux-debug` / `linux-release` | Linux | Debug / Release | Ninja; `CLACK_REQUIRE_KEYCHAIN=ON`, so configuring fails if libsecret is missing instead of quietly building without a keychain. |
| `windows-debug` / `windows-release` | Windows | Debug / Release | Ninja + MinGW GCC; sanitizers off. |
| `client-release` | any | Release | The `clack` desktop client only (`CLACK_CLIENT_ONLY=ON`): no `clack_server`, no hub tests. |
| `server-release` | any | Release | `clack_server` only (`CLACK_SERVER_ONLY=ON`): no SDL, fonts or Opus needed. |
| `linux-server` / `linux-musl-static` | Linux | Release | `clack_server` only (Docker image / static musl binary, built on stock Alpine after `tools/ci/install-deps-alpine-static.sh`). |

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
```

The client and the server are independent programs that only talk over the
network, so each machine builds only what it runs:

```sh
cmake --preset client-release && cmake --build --preset client-release   # build/client-release/clack
cmake --preset server-release && cmake --build --preset server-release   # build/server-release/clack_server
```

On Windows run these from the MSYS2 UCRT64 shell; the outputs are
`clack.exe` and `clack_server.exe`.

## 4. Where platform code lives

All OS differences sit behind small wrappers so the rest of the code never
includes `<windows.h>`, `<winsock2.h>` or `<sys/socket.h>` directly.

| Module | Depends on | Contents |
| --- | --- | --- |
| `src/core/compat.h` | nothing | `CLACK_PRINTF` (format checking that matches MinGW's C99 printf). |
| `src/platform/plat_net.*` | `core` | Sockets as plain `int` on every OS, `plat_poll` (`poll` / `WSAPoll`), send/recv/sendto/recvfrom with `errno` set from WSA errors, a wake channel (pipe on POSIX, loopback TCP pair on Windows), `SO_EXCLUSIVEADDRUSE` on Windows. |
| `src/platform/plat_fs.*` | `core` | UTF-8 paths (converted to UTF-16 on Windows), binary-mode `open`, `pread`/`pwrite` (`OVERLAPPED` on Windows), `fsync`/`ftruncate`, private permissions, directory listing, read-only file mapping (`mmap` / `MapViewOfFile`). |
| `src/platform/plat_paths.*` | `core` | Per-user data/config/cache directories: `~/Library/Application Support` (macOS), XDG dirs (Linux), `%APPDATA%` (Windows). `plat_resolve_dir` is pure and unit-tested for all three OSes on any host. |
| `src/platform/plat_proc.*` | `core` | `posix_spawnp` with an argv array (`plat_spawn`), child reaping, server process setup (`SIGPIPE`, `RLIMIT_NOFILE`, Winsock start-up). |
| `src/platform/plat_time.*` | `core` | `localtime_r`/`gmtime_r` vs `localtime_s`/`gmtime_s`, UTC offset. |
| `src/platform/plat_acl_win.*` | `core` | Windows access lists behind `plat_mkdir_private` and `plat_chmod_private_*`. |
| `src/platform/plat_reload.h`, `plat_reload_{win,none}.c` | `core` | `clack_server --reload` on Windows: a named event per hub. |
| `src/platform/plat_idle.c`, `plat_idle_wayland.c` | `core` (client only) | Milliseconds since last input (see §6). |
| `src/platform/plat_url_scheme.*` | `core` (client only) | `clack --register-url-handler`. |
| `src/platform/plat_toast_xml.c`, `plat_toast_win.c` | `core` (client only) | Windows toasts. The XML builder is portable, so its tests run on every OS. |
| `src/crypto/keychain_{macos,linux,win32}.c` | `core` | One is compiled, chosen by CMake. |

`src/platform/` follows the same rule as `crypto/`, `db/`, `net/` and
`media/`: it may use `core/` and nothing else. The library is split in two:
`clack_platform` (used by the server too) and `clack_platform_desktop`
(idle time and URL registration, client only).

## 5. OS keychain

All three backends implement `src/crypto/keychain.h`. Session tokens and the
key of the encrypted SQLite cache are stored there; nothing secret is ever
written to a plain file.

- **Windows:** a `CRED_TYPE_GENERIC` credential named `<service>/<account>`
  with `CRED_PERSIST_LOCAL_MACHINE` (kept for this Windows user on this
  machine, not roamed). Buffers are wiped with `SecureZeroMemory`.
- **Linux:** the libsecret schema `app.clack.Secret` with `service` and
  `account` attributes, stored in the default collection (GNOME Keyring,
  KeePassXC, KWallet 6 and other Secret Service providers).
- **No Secret Service** (a bare window manager, SSH session, container):
  the first keychain call logs one warning and every later call fails fast.
  Clack then behaves as with `--no-keychain`: the session and database key
  stay in memory, the password is asked again, and the local cache starts
  empty on the next launch (noted on the welcome screen and in Account
  settings). It never falls back to a file.

`test_keychain` does a real round trip. CI runs it on Linux inside
`dbus-run-session` with an unlocked `gnome-keyring-daemon`, and again with
no session bus to check the fallback. Set `CLACK_SKIP_KEYCHAIN=1` to skip the
round trip (macOS CI does, because its runners have no unlocked keychain).

## 6. Desktop integration

| Feature | Linux | Windows |
| --- | --- | --- |
| Banners | `notify-send` through `plat_spawn` (argv array, `--` before positional arguments) | native toast (`src/platform/plat_toast_win.c`); see [`notifications.md`](notifications.md#7-os-integration-srcuiplatformos_notifyc) |
| Tray | SDL3 tray (StatusNotifierItem; needs an SNI host) | SDL3 tray (notification area) |
| Idle time for auto-Away | Wayland `ext-idle-notify-v1`, then `org.gnome.Mutter.IdleMonitor` and `org.freedesktop.ScreenSaver` over D-Bus (250 ms timeout, needs GIO at build time), then, in X11 sessions, XScreenSaver. The Wayland and X11 libraries are loaded with `dlopen` | `GetLastInputInfo` |
| `clack://` links | `.desktop` file + `xdg-mime` | `HKCU\Software\Classes\clack` |
| Fonts | DejaVu, Noto Sans or Liberation; Noto Color Emoji | Segoe UI, Segoe UI Symbol, Consolas; Segoe UI Emoji |
| HiDPI | `SDL_WINDOW_HIGH_PIXEL_DENSITY` (fractional scaling on Wayland) | same (per-monitor DPI awareness) |

**Idle time on Wayland.** Sway, Hyprland and other compositors with
`ext-idle-notify-v1` report when input stops and returns.
`src/platform/plat_idle_wayland.c` listens on its own connection and thread.
`tools/ci/idle_wayland.sh <build-dir>` tests it in a headless Sway (needs
`sway` and `wtype`); CI runs it.

- Away can come up to 10 seconds later than the chosen timeout.
- With version 1 of the protocol (Sway 1.10), a visible window that keeps the
  screen on counts as activity. Version 2 (Sway 1.11) ignores such windows.
- Clack lets the screen turn off, except during calls, huddles and video
  playback. SDL 3.2 cannot undo that on Wayland, so with version 1 auto-Away
  stops after the first call or video until Clack restarts.
- If a compositor offers none of these sources, only input to the Clack
  window counts, so working in another app can set you to Away.

### `clack://` registration

Run once per user:

```sh
clack --register-url-handler
```

- **Linux** writes `~/.local/share/applications/clack.desktop` with
  `Exec="<absolute path>" --url-handler %u` (escaped per the desktop-entry
  spec), then runs `update-desktop-database` and
  `xdg-mime default clack.desktop x-scheme-handler/clack` with argv arrays.
  The `.deb` installs an equivalent entry system-wide.
- **Windows** writes `HKCU\Software\Classes\clack\shell\open\command` =
  `"<exe>" --url-handler "%1"`. The installer writes the same keys.
- **macOS** uses `CFBundleURLTypes` in the app bundle's `Info.plist`
  (`tools/package/macos.sh`), so the command reports that there is nothing to do.

`--url-handler` must be the first argument and be followed by exactly one
`clack://` link. Anything more is refused: a link that escaped the
registry's or `.desktop` file's quotes would arrive as extra arguments, and
must not be able to set `--server`, `--data-dir` or `--font`. With no link at
all (an app-menu launch, where `%u` expands to nothing) Clack starts
normally. The link is then checked by the same strict permalink parser as a
pasted link.

## 7. Server differences on Windows

- `SIGHUP` does not exist. Run `clack_server --reload` with the same `--config`
  (or `--db`) as the hub, from the same folder if the database path is relative.
  It checks the file first, then signals the hub that uses that database. It
  also reaches a hub in another session, such as a service. Only the hub's own
  account, SYSTEM and administrators may do this; use an elevated prompt if the
  hub runs elevated or under another account.
- Ctrl+C and `SIGTERM` stop the hub cleanly.
- The data files keep their POSIX permission bits on macOS/Linux (`0600`
  for the database, `0700` for data directories). On Windows the
  server restricts the same files and folders with access lists:
  - Broad groups (Everyone, Users, Authenticated Users, Domain Users, all
    services) lose access, and nothing is inherited from the parent folder.
  - The hub's account and SYSTEM get full access. Administrators and any account
    or service that had its own entry keep it, so an operator can still run
    commands on a hub that runs as a service.
  - This covers the database with its `-wal` and `-shm` files, the attachment and
    segment folders, and backups. The folder that holds the database is left
    alone, because it may hold other files.
  - If access cannot be restricted (a FAT drive, or a folder the hub's account may
    not manage), the log says so and the hub still starts.
- The UDP call relay disables `SIO_UDP_CONNRESET`, so one client's ICMP
  "port unreachable" does not break the relay socket for everyone.

## 8. CI and release artifacts

`.github/workflows/ci.yml` runs on every push and pull request:

| Job | Runner | Steps |
| --- | --- | --- |
| macOS arm64 | `macos-15` | `debug` preset, `ctest`, smoke test |
| Linux x86_64 / arm64 | `ubuntu-24.04(-arm)` in a `debian:trixie` container | `linux-debug`, `ctest`, libsecret round trip and fallback, screen sharing with a real PipeWire daemon, smoke test |
| Windows x86_64 | `windows-2022` + MSYS2 UCRT64 | `windows-debug`, `ctest` (includes the Credential Manager round trip), smoke test |

`tools/ci/smoke.sh` checks the client's command line, refuses a smuggled
option after `--url-handler`, creates a hub database in an empty directory,
mints an invite, fetches `/healthz` over loopback and reloads the configuration
of the running hub.

Some tests are POSIX-only and are not built on Windows: the loopback hub
integration tests (`test_hub`, `test_part8`–`test_part16`). The code they
cover is built and smoke-tested on Windows.

Pushing a `v*` tag also builds the release artifacts, installs each one on a
clean machine and, if all of them work, collects them in a **draft** GitHub
release (see [`release_checklist.md`](release_checklist.md)):

| Artifact | Script |
| --- | --- |
| `Clack-<v>-macos-arm64.dmg` (app bundle, libraries bundled with `dylibbundler`) | `tools/package/macos.sh` |
| `clack_<v>_<arch>.deb` (client + server, Debian trixie dependencies) and `Clack-<v>-<arch>.AppImage` (client) | `tools/package/linux.sh` |
| `Clack-<v>-windows-x86_64.zip` (portable) and `-setup.exe` (Inno Setup, per user, registers `clack://`) | `tools/package/windows.sh`, `tools/package/clack.iss` |
| `Clack-<v>-windows-x86_64.msi`, `clack-<v>-1.fc44.x86_64.rpm`, Flatpak, signing | [`packaging_and_updates.md`](packaging_and_updates.md) |

---

## Part 20 Updates: Windows ARM64, ACLs, Live Reload & Wayland Idle

- **Windows ARM64 & Optional MSVC (`CMakePresets.json`, `CMakeLists.txt`):** Added `windows-arm64-debug` and `windows-arm64-release` presets (MSYS2 `CLANGARM64`) and MSVC warning flag support (`/W4 /WX`) alongside MinGW-w64 UCRT64.
- **Windows data-folder permissions:** the first version granted access to the owner and SYSTEM only, which could lock out a hub running as a service. It was replaced by `src/platform/plat_acl_win.c` (see §7).
- **Windows live reload:** the first version used one event that only worked within a login session. It was replaced by `clack_server --reload` (see §7).
- **Portable Unit Tests on Windows:** Ported `test_unfurl`, `test_reminders`, `test_segment_log`, and `test_server_config` away from POSIX-only headers/APIs and enabled them on Windows CI.
- **Wayland `ext-idle-notify-v1`:** Added a first fallback that always reported 0 ms. It was replaced by `src/platform/plat_idle_wayland.c` (see §6).
- **Automated Desktop Smoke Checks:** Added `tools/ci/smoke_desktop.sh` covering CLI/hub smoke, sign-in/E2EE, calls/huddles, VS Code theme import, attachments, notifications, and HiDPI text caching.
