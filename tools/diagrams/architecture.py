import sys
from svglib import Svg, wrap

W, H = 1640, 1070
s = Svg(W, H, bg="#f8fafc")

# Palette
CLIENT = ("#eff6ff", "#2563eb", "#1e3a8a")     # fill, stroke, title text
SERVER = ("#ecfdf5", "#059669", "#064e3b")
STORE = ("#faf5ff", "#7c3aed", "#4c1d95")
NET = "#b45309"
GREY = "#475569"

for mid, col in [("a-grey", GREY), ("a-net", NET), ("a-blue", "#2563eb"), ("a-green", "#059669"),
                 ("a-purple", "#7c3aed")]:
    s.marker(mid, col)


def card(x, y, w, h, title, lines, pal, size=12.5, icon=None):
    fill, stroke, tcol = pal
    s.rect(x, y, w, h, "#ffffff", stroke, rx=10, sw=1.6)
    s.rect(x, y, w, 30, fill, "none", rx=10)
    s.rect(x, y + 20, w, 10, fill, "none", rx=0)
    s.line([(x, y + 30), (x + w, y + 30)], stroke, sw=1, end=False)
    s.text(x + 12, y + 20, title, 14, 700, tcol)
    ty = y + 50
    for ln in lines:
        for i, part in enumerate(wrap(ln, w - 32, size)):
            if i == 0:
                s.circle(x + 15, ty - 4, 2.2, stroke)
            s.text(x + 24, ty, part, size, 400, "#334155")
            ty += size + 5
        ty += 2


def store_card(x, y, w, h, title, lines):
    """Storage drawn as a cylinder-topped card."""
    fill, stroke, tcol = STORE
    s.rect(x, y + 8, w, h - 8, fill, stroke, rx=6, sw=1.6)
    s.add(f'<ellipse cx="{x + w / 2}" cy="{y + 8}" rx="{w / 2}" ry="8" fill="#ede9fe" stroke="{stroke}" stroke-width="1.6"/>')
    s.text(x + 12, y + 36, title, 14, 700, tcol)
    ty = y + 56
    for ln in lines:
        for part in wrap(ln, w - 24, 12.5):
            s.text(x + 12, ty, part, 12.5, 400, "#4c1d95")
            ty += 17


# ---------------------------------------------------------------- header
s.text(30, 42, "Clack architecture: how the desktop client talks to the hub", 26, 800, "#0f172a")
s.text(30, 68, "Two separate programs. The client (clack) and the hub (clack_server) only share a network protocol; "
       "either can run on macOS, Linux or Windows.", 14, 400, "#475569")

# ---------------------------------------------------------------- client group
CX, CW = 20, 680
s.rect(CX, 90, CW, 745, "#eff6ff", "#93c5fd", rx=16, sw=2, opacity=0.6)
s.text(CX + 20, 118, "clack  (desktop client, UI)", 18, 800, CLIENT[2])
s.text(CX + CW - 20, 118, "src/", 13, 600, "#3b82f6", anchor="end", family="Menlo, monospace")

col = [CX + 20, CX + 240, CX + 460]
cw = 200

card(CX + 20, 135, 640, 130, "Main thread  (UI + state, never blocks on I/O)", [
    "SDL3 events (keys, mouse, drops) → app_apply_event reducer → AppState, its only owner",
    "Clay lays out the frame → SDL3 renderer draws it (Metal, Direct3D, Vulkan or OpenGL)",
    "Seals and opens end-to-end encrypted payloads (DM envelopes, Sender Keys)",
], CLIENT)

ROW_A = 305
HA = 170
card(col[0], ROW_A, cw, HA, "Store thread", [
    "Owns the local SQLite DB", "Batches writes", "Serves message pages", "FTS5 search (~1 ms)"], CLIENT)
card(col[1], ROW_A, cw, HA, "Media workers (2) + player", [
    "FFmpeg decoding", "SHA-256 check of downloads", "Thumbnails off the UI thread"], CLIENT)
card(col[2], ROW_A, cw, HA, "Network thread", [
    "poll() loop", "Chat link: frames, crypto", "Data link: file bytes", "Sign-in, reconnect"], CLIENT)

# queue arrows main -> row A
for i, label in enumerate(["StoreCommand / StorePage", "media jobs / results", "NetCommand / NetEvent"]):
    x = col[i] + cw / 2
    s.line([(x - 6, 265), (x - 6, ROW_A)], "#2563eb", sw=1.6, mid="a-blue")
    s.line([(x + 6, ROW_A), (x + 6, 265)], "#2563eb", sw=1.6, mid="a-blue")
    s.rect(x + 14, 274, 150 if i != 1 else 134, 20, "#ffffff", "#bfdbfe", rx=5, sw=1)
    s.text(x + 20, 288, label, 11, 600, "#1d4ed8", family="Menlo, monospace")

ROW_B = 515
HB = 135
store_card(col[0], ROW_B, cw, HB, "Local cache DB", ["SQLite, every page encrypted", "Messages, drafts, settings"])
store_card(col[1], ROW_B, cw, HB, "Media cache", ["Files named by SHA-256, never by the sender's file name"])
card(col[2], ROW_B, cw, HB, "Call engine thread", [
    "Opus voice, VP8 video", "Echo cancel, jitter buffer", "Encrypted, over UDP"], CLIENT)
s.line([(col[0] + cw / 2, ROW_A + HA), (col[0] + cw / 2, ROW_B)], "#7c3aed", sw=1.6, mid="a-purple")
s.line([(col[1] + cw / 2, ROW_A + HA), (col[1] + cw / 2, ROW_B)], "#7c3aed", sw=1.6, mid="a-purple")

ROW_C = 680
HC = 135
card(col[0], ROW_C, cw, HC, "OS integration", [
    "Banners, tray, sounds", "Idle time for auto-Away", "clack:// link handler"], CLIENT)
store_card(col[1], ROW_C, cw, HC, "OS keychain", ["Session token, cache key", "Keychain / Credential Manager / Secret Service"])
card(col[2], ROW_C, cw, HC, "Unfurl / translate", [
    "Opt-in link previews", "Opt-in translation", "HTTPS via OpenSSL"], CLIENT)

# ---------------------------------------------------------------- server group
SX, SW = 940, 680
s.rect(SX, 90, SW, 745, "#ecfdf5", "#6ee7b7", rx=16, sw=2, opacity=0.6)
s.text(SX + 20, 118, "clack_server  (the hub)", 18, 800, SERVER[2])
s.text(SX + SW - 20, 118, "server/", 13, 600, "#059669", anchor="end", family="Menlo, monospace")
scol = [SX + 20, SX + 240, SX + 460]

card(SX + 20, 135, 640, 130, "Hub thread  (one thread, one poll() loop, no locks)", [
    "Listener + wake pipe + up to 1,000 client connections, optional TLS 1.3",
    "Read frame → hub_on_packet → check rights and limits → store → fan out the same bytes to every member",
    "Zero-knowledge: relays and stores ciphertext, never sees message text or files",
], SERVER)

store_card(scol[0], ROW_A, cw, HA, "clack-server.db (SQLite)", [
    "Users, sessions, channels, members, reactions, invites, documents (see the tables diagram)"])
store_card(scol[1], ROW_A, cw, HA, "Segment logs", [
    "Every message, append-only per channel", "mmap reads, CRC-32 crash recovery"])
store_card(scol[2], ROW_A, cw, HA, "Blob store", [
    "Encrypted attachments and avatars", "File name = SHA-256", "Served only to members"])
for x in scol:
    s.line([(x + cw / 2, 265), (x + cw / 2, ROW_A)], "#7c3aed", sw=1.6, mid="a-purple")

card(scol[0], ROW_B, cw, HB, "UDP call relay", [
    "Same port number, UDP", "Forwards encrypted packets", "Relay-only hides IPs"], SERVER)
card(scol[1], ROW_B, cw, HB, "Hub workers (2)", [
    "Argon2id password hashing", "Avatar decoding", "Results via wake pipe"], SERVER)
card(scol[2], ROW_B, cw, HB, "Admin HTTP (optional)", [
    "127.0.0.1:9200 by default", "GET /healthz", "GET /metrics"], SERVER)
card(scol[0], ROW_C, 420, HC, "Federation (optional)", [
    "Hub-to-hub links to pinned peer hubs", "Ed25519-signed envelopes for shared channels",
    "Only ciphertext crosses between hubs"], SERVER)
card(scol[2], ROW_C, cw, HC, "Configuration", [
    "TOML, env vars or flags", "SIGHUP reload (macOS/Linux)", "Invites, backups"], SERVER)

# ---------------------------------------------------------------- the wire (middle column)
MX0, MX1 = CX + CW, SX
s.text((MX0 + MX1) / 2, 118, "Internet / LAN", 14, 800, NET, anchor="middle")
s.text((MX0 + MX1) / 2, 136, "(or an ngrok tcp tunnel)", 11.5, 500, NET, anchor="middle")

# TCP link: network thread -> hub thread
ny = ROW_A + 70
s.line([(MX0, ny), (820, ny), (820, 200), (MX1, 200)], NET, sw=3, mid="a-net", start=True)
s.rect(MX0 + 8, 214, 224, 52, "#fffbeb", "#f59e0b", rx=8, sw=1.2)
s.text(MX0 + 120, 236, "TCP · port 7200", 14, 800, "#92400e", anchor="middle")
s.text(MX0 + 120, 254, "chat link + data link", 11.5, 600, "#92400e", anchor="middle")

box_y = ROW_A + 100
s.rect(MX0 + 8, box_y, 224, 160, "#ffffff", "#f59e0b", rx=8, sw=1.2)
wire = [
    "Every connection:",
    "• fresh X25519 key exchange",
    "• hub signs it with its Ed25519",
    "  key; client pins that key",
    "• every frame: XChaCha20-",
    "  Poly1305 (libsodium)",
    "• 24-byte frame header,",
    "  sizes capped before alloc",
    "• optional TLS 1.3 around it",
]
for i, t in enumerate(wire):
    s.text(MX0 + 18, box_y + 20 + i * 16.5, t, 11.5, 700 if i == 0 else 500, "#78350f")

# UDP: call engine -> relay
uy = ROW_B + 80
s.line([(MX0, uy + 18), (MX1, uy + 18)], NET, sw=2.2, dash="7 5", mid="a-net", start=True)
s.text((MX0 + MX1) / 2, uy + 10, "UDP · call media", 12.5, 800, "#92400e", anchor="middle")
s.text((MX0 + MX1) / 2, uy + 40, "end-to-end encrypted", 11, 500, "#92400e", anchor="middle")

# HTTPS out to the web from unfurl
s.line([(col[2] + cw, ROW_C + 70), (MX0 + 90, ROW_C + 70)], "#94a3b8", sw=1.6, dash="4 4", mid="a-grey")
s.text(MX0 + 96, ROW_C + 66, "HTTPS to", 11.5, 600, GREY)
s.text(MX0 + 96, ROW_C + 81, "websites", 11.5, 600, GREY)

# ---------------------------------------------------------------- message flow strip
FY = 875
s.text(30, FY, "Sending one message, step by step", 18, 800, "#0f172a")
steps = [
    ("1", "You press Enter", "main thread"),
    ("2", "Encrypt the text", "Sender Keys, on your device"),
    ("3", "NetCommand queue", "hand-off to the network thread"),
    ("4", "Encrypt the frame", "send over the TCP chat link"),
    ("5", "Hub stores ciphertext", "segment log assigns the id"),
    ("6", "Fan-out", "same bytes to each member"),
    ("7", "Recipient decrypts", "NetEvent → reducer → screen"),
]
bw, gap, x = 212, 16, 30
for i, (n, t1, t2) in enumerate(steps):
    is_hub = i in (4, 5)
    fill, stroke = ("#ecfdf5", "#059669") if is_hub else ("#eff6ff", "#2563eb")
    s.rect(x, FY + 18, bw, 74, fill, stroke, rx=10, sw=1.5)
    s.circle(x + 22, FY + 44, 13, stroke)
    s.text(x + 22, FY + 49, n, 13, 800, "#ffffff", anchor="middle")
    s.text(x + 42, FY + 49, t1, 13.5, 700, "#0f172a")
    s.text(x + 14, FY + 76, t2, 12, 500, "#475569")
    if i < len(steps) - 1:
        s.line([(x + bw + 1, FY + 55), (x + bw + gap - 1, FY + 55)], GREY, sw=1.6, mid="a-grey")
    x += bw + gap
s.text(30, FY + 120, "Blue: runs on a user's computer.  Green: runs on the hub.  Purple: stored on disk.  "
       "Orange: crosses the network.  The hub never holds the keys to read a message.", 12.5, 500, "#475569")
s.text(30, FY + 142, "A second copy of each message also goes to the store thread, so it is in the local cache "
       "and searchable offline.", 12.5, 500, "#475569")

sys.stdout.write(s.render("Clack architecture: desktop client, network protocol and hub server"))
