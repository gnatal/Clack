import sys
from svglib import Svg, wrap

W = 1600
TAGS = {"client": ("#dbeafe", "#1d4ed8"), "server": ("#d1fae5", "#047857"), "both": ("#ede9fe", "#6d28d9"),
        "dev": ("#f1f5f9", "#475569"), "ops": ("#fef3c7", "#92400e")}

CARDS = [
    ("Language & build", "#334155", [
        ("C11", "both", "All first-party code: client, hub and tools. No C++, no scripting runtime."),
        ("CMake + Ninja", "dev", "Build system with presets for macOS, Linux and Windows, client-only and server-only."),
        ("pkg-config", "dev", "Finds the system libraries on every OS."),
        ("Clang, GCC, MinGW-w64", "dev", "Apple clang on macOS, GCC on Linux, GCC from MSYS2 on Windows."),
    ]),
    ("Desktop UI", "#2563eb", [
        ("SDL3", "client", "Window, input, GPU-accelerated 2D rendering (Metal, Direct3D, Vulkan, OpenGL), audio, "
                           "camera, tray, file dialogs."),
        ("SDL3_ttf", "client", "Loads system fonts and draws text."),
        ("Clay 0.14", "client", "Layout engine; one vendored header in third_party/."),
        ("System fonts", "client", "SF / Segoe UI / Noto and the OS color emoji font; nothing bundled."),
    ]),
    ("Storage", "#7c3aed", [
        ("SQLite", "both", "Client: local cache with every page encrypted, FTS5 search. Hub: accounts, channels, "
                           "members, reactions, invites (one file, WAL mode)."),
        ("Segment logs (own code)", "server", "Append-only files per channel holding every message; mmap reads, "
                                             "CRC-32 crash recovery."),
        ("Plain files by SHA-256", "both", "Hub blob store for attachments; client media cache."),
    ]),
    ("Security & crypto", "#b91c1c", [
        ("libsodium", "both", "X25519, Ed25519, XChaCha20-Poly1305, Argon2id, BLAKE2b: the connection, end-to-end "
                              "encryption and password hashing."),
        ("OpenSSL", "both", "Optional TLS 1.3 on the chat link; HTTPS for opt-in link previews."),
        ("OS keychains", "client", "macOS Keychain, Windows Credential Manager, Linux Secret Service (libsecret)."),
    ]),
    ("Media & calls", "#d97706", [
        ("FFmpeg", "both", "Decodes images, audio and video; VP8 video calls through libvpx. The hub uses it for "
                           "avatars."),
        ("Opus", "client", "Voice in calls."),
        ("Own DSP code", "client", "Echo cancellation, noise suppression, jitter buffer."),
    ]),
    ("Networking", "#0891b2", [
        ("Own binary protocol", "both", "Over TCP: 24-byte frame headers, encrypted frames. Not HTTP, not a REST API."),
        ("UDP call relay", "server", "Forwards encrypted call packets between participants."),
        ("poll() / WSAPoll", "both", "One event loop per program; POSIX sockets and Winsock2."),
        ("Tiny HTTP endpoint", "server", "Only /healthz and /metrics, on a separate admin port."),
    ]),
    ("Desktop integration", "#4f46e5", [
        ("Notifications", "client", "osascript (macOS), notify-send (Linux), Shell_NotifyIconW (Windows), "
                                    "always without a shell."),
        ("Idle detection", "client", "CoreGraphics, GetLastInputInfo, D-Bus (GIO) or X11."),
        ("clack:// links", "client", "Info.plist, .desktop file + xdg-mime, Windows registry."),
    ]),
    ("Quality & testing", "#0f766e", [
        ("CTest", "dev", "71 unit and integration tests, including a real hub on loopback."),
        ("ASan + UBSan", "dev", "Every Debug build and test run on macOS and Linux."),
        ("libFuzzer", "dev", "Fuzz targets for the protocol, media and theme parsers."),
        ("-Werror warnings", "dev", "-Wall -Wextra -Wshadow -Wconversion on every target."),
    ]),
    ("Delivery & operations", "#92400e", [
        ("GitHub Actions", "ops", "Builds and tests on macOS, Linux (x86_64, arm64) and Windows."),
        ("Docker, Caddy, systemd", "ops", "Self-hosting: Compose file, automatic TLS via Caddy, hardened unit."),
        ("Prometheus", "ops", "Scrapes the hub's /metrics."),
        ("Packagers", "ops", "dylibbundler (.dmg), linuxdeploy (AppImage), dpkg-deb (.deb), Inno Setup (.exe)."),
        ("ngrok (optional)", "ops", "A TCP tunnel to reach a hub on your own machine."),
    ]),
]

COLS, MARGIN, GAP = 3, 30, 22
CW = (W - 2 * MARGIN - (COLS - 1) * GAP) / COLS
DESC = 12.5


def card_height(items):
    h = 46
    for name, tag, desc in items:
        h += 22 + len(wrap(desc, CW - 36, DESC)) * (DESC + 4.5) + 10
    return h + 4


rows = [CARDS[i:i + COLS] for i in range(0, len(CARDS), COLS)]
row_h = [max(card_height(c[2]) for c in r) for r in rows]
TOP = 250
H = int(TOP + sum(row_h) + GAP * (len(rows) - 1) + 80)
s = Svg(W, H, bg="#f8fafc")

s.text(MARGIN, 44, "What Clack is built with", 28, 800, "#0f172a")
s.text(MARGIN, 72, "One C11 code base and a handful of native libraries. Each library is linked into the program; "
       "nothing runs as a separate service.", 14, 400, "#475569")

# "Not used" banner
s.rect(MARGIN, 92, W - 2 * MARGIN, 86, "#fff1f2", "#fda4af", rx=12, sw=1.5)
s.text(MARGIN + 18, 118, "Not used", 15, 800, "#9f1239")
s.text(MARGIN + 18, 140, "Data lives in SQLite and plain files on the machine that runs each program, so there is no "
       "database server to install or operate.", 12.5, 500, "#881337")
x = MARGIN + 18
for name in ["MongoDB", "PostgreSQL", "MySQL", "Redis", "Electron / Node.js", "React / web UI",
             "REST or GraphQL API", "Cloud services"]:
    w = len(name) * 7.6 + 26
    s.rect(x, 150, w, 22, "#ffffff", "#fda4af", rx=11, sw=1.2)
    s.text(x + w / 2, 165, name, 12, 700, "#be123c", anchor="middle")
    s.line([(x + 10, 161), (x + w - 10, 161)], "#be123c", sw=1.3, end=False)
    x += w + 10

# tag legend
lx = MARGIN
s.text(lx, 214, "Used by:", 13, 800, "#334155")
lx += 70
for tag, label in [("client", "client (clack)"), ("server", "hub (clack_server)"), ("both", "both programs"),
                   ("dev", "development"), ("ops", "release & hosting")]:
    fill, col = TAGS[tag]
    w = len(label) * 7.2 + 22
    s.rect(lx, 200, w, 21, fill, "none", rx=10.5)
    s.text(lx + w / 2, 215, label, 12, 700, col, anchor="middle")
    lx += w + 12

y = TOP
for r, rh in zip(rows, row_h):
    for ci, (title, color, items) in enumerate(r):
        x = MARGIN + ci * (CW + GAP)
        s.rect(x, y, CW, rh, "#ffffff", "#e2e8f0", rx=12, sw=1.4)
        s.rect(x, y, 6, rh, color, "none", rx=3)
        s.text(x + 20, y + 30, title, 17, 800, color)
        iy = y + 46
        for name, tag, desc in items:
            fill, tcol = TAGS[tag]
            s.text(x + 20, iy + 15, name, 14.5, 700, "#0f172a")
            tw = len(tag) * 7.4 + 18
            s.rect(x + CW - 18 - tw, iy + 1, tw, 19, fill, "none", rx=9.5)
            s.text(x + CW - 18 - tw / 2, iy + 15, tag, 11.5, 700, tcol, anchor="middle")
            iy += 22
            for ln in wrap(desc, CW - 36, DESC):
                iy += DESC + 4.5
                s.text(x + 20, iy, ln, DESC, 400, "#475569")
            iy += 10
    y += rh + GAP

s.text(MARGIN, H - 30, "Versions and exact package names per OS: documentation/building_cross_platform.md", 12.5, 500,
       "#64748b")
sys.stdout.write(s.render("Clack technology stack"))
print(W, H, file=sys.stderr)
