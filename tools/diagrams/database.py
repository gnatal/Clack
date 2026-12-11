import sys
from svglib import Svg

# (column, type, kind, target) kind: "pk", "fk", "pkfk", "logic", "pklogic", "" ; target "table.col"
T = {}


def table(name, group, cols, note=None):
    T[name] = {"group": group, "cols": cols, "note": note}


U, C, B = "users.id", "channels.id", "blobs.sha"
table("users", "acct", [
    ("id", "INTEGER", "pk", None), ("name", "TEXT unique", "", None), ("password_hash", "TEXT (Argon2id)", "", None),
    ("token_hash", "BLOB", "", None), ("display_name", "TEXT", "", None), ("status", "TEXT", "", None),
    ("bio", "TEXT", "", None), ("profile_rev", "INTEGER", "", None), ("profile_extras", "BLOB", "", None),
    ("avatar_small_sha", "BLOB", "fk", B), ("avatar_large_sha", "BLOB", "fk", B),
    ("avatar_*_size", "INTEGER ×2", "", None),
    ("e2ee_ed25519_pk", "BLOB", "", None), ("e2ee_x25519_pk", "BLOB", "", None), ("e2ee_bundle_sig", "BLOB", "", None),
    ("guest_kind", "INTEGER", "", None), ("remote_global_id", "INTEGER", "", None),
    ("deactivated_at_ms", "INTEGER", "", None), ("created_at_ms", "INTEGER", "", None)])
table("sessions", "acct", [("id", "INTEGER", "pk", None), ("user_id", "INTEGER", "fk", U),
                           ("secret_hash", "BLOB", "", None), ("created_at_ms", "INTEGER", "", None),
                           ("expires_at_ms", "INTEGER", "", None)])
table("password_resets", "acct", [("user_id", "INTEGER", "pkfk", U), ("code_hash", "BLOB", "", None),
                                  ("created_at_ms", "INTEGER", "", None), ("expires_at_ms", "INTEGER", "", None)])
table("user_totp", "acct", [("user_id", "INTEGER", "pkfk", U), ("secret", "BLOB(20)", "", None),
                            ("is_enabled", "INTEGER", "", None), ("last_step", "INTEGER", "", None),
                            ("fail_count", "INTEGER", "", None), ("fail_window_ms", "INTEGER", "", None)])
table("totp_recovery_codes", "acct", [("user_id", "INTEGER", "pkfk", U), ("code_hash", "BLOB", "pk", None)])
table("key_backups", "acct", [("user_id", "INTEGER", "pkfk", U), ("blob", "BLOB (encrypted)", "", None),
                              ("updated_at_ms", "INTEGER", "", None)])
table("user_bookmarks", "sync", [("user_id", "INTEGER", "pkfk", U), ("blob", "BLOB (encrypted)", "", None),
                                 ("version", "INTEGER", "", None), ("updated_at_ms", "INTEGER", "", None)])
table("user_sidebar", "sync", [("user_id", "INTEGER", "pkfk", U), ("blob", "BLOB (encrypted)", "", None),
                               ("version", "INTEGER", "", None), ("updated_at_ms", "INTEGER", "", None)])
table("user_groups", "sync", [("id", "INTEGER", "pk", None), ("name", "TEXT unique", "", None),
                              ("creator_id", "INTEGER", "fk", U), ("members", "BLOB (user ids)", "", None),
                              ("created_at_ms", "INTEGER", "", None)])
table("invites", "acct", [("id", "INTEGER", "pk", None), ("code_hash", "BLOB unique", "", None),
                          ("creator_id", "INTEGER", "logic", U), ("expires_at_ms", "INTEGER", "", None),
                          ("max_uses", "INTEGER", "", None), ("uses_count", "INTEGER", "", None),
                          ("revoked", "INTEGER", "", None), ("guest_kind", "INTEGER", "", None),
                          ("guest_channels", "BLOB", "", None), ("created_at_ms", "INTEGER", "", None)])
table("invite_redemptions", "acct", [("invite_id", "INTEGER", "fk", "invites.id"), ("user_id", "INTEGER", "fk", U),
                                     ("redeemed_at_ms", "INTEGER", "", None)])
table("hub_meta", "acct", [("key", "TEXT", "pk", None), ("value", "BLOB", "", None)],
      note="hub identity key, schema version")

table("channels", "chan", [
    ("id", "INTEGER", "pk", None), ("name", "TEXT unique", "", None), ("kind", "INTEGER", "", None),
    ("visibility", "INTEGER", "", None), ("topic", "TEXT", "", None), ("description", "TEXT", "", None),
    ("created_by", "INTEGER", "fk", U), ("dm_user_lo", "INTEGER", "fk", U), ("dm_user_hi", "INTEGER", "fk", U),
    ("member_epoch", "INTEGER", "", None), ("archived_at_ms", "INTEGER", "", None),
    ("deleted_at_ms", "INTEGER", "", None), ("created_at_ms", "INTEGER", "", None)])
table("channel_members", "chan", [("channel_id", "INTEGER", "pkfk", C), ("user_id", "INTEGER", "pkfk", U),
                                  ("joined_at_ms", "INTEGER", "", None)])
table("read_cursors", "chan", [("channel_id", "INTEGER", "pklogic", C), ("user_id", "INTEGER", "pklogic", U),
                               ("last_read_id", "INTEGER", "", None), ("read_at_ms", "INTEGER", "", None),
                               ("shared", "INTEGER", "", None)])
table("sender_key_dist", "chan", [("id", "INTEGER", "pk", None), ("channel_id", "INTEGER", "fk", C),
                                  ("sender_id", "INTEGER", "fk", U), ("recipient_id", "INTEGER", "fk", U),
                                  ("epoch", "INTEGER", "", None), ("ciphertext", "BLOB ≤ 512 B", "", None),
                                  ("created_at_ms", "INTEGER", "", None)])
table("scheduled_messages", "msg", [("id", "INTEGER", "pk", None), ("user_id", "INTEGER", "fk", U),
                                    ("channel_id", "INTEGER", "fk", C), ("deliver_at_ms", "INTEGER", "", None),
                                    ("parent_id", "INTEGER", "", None), ("blob_sha", "BLOB", "logic", B),
                                    ("ciphertext", "BLOB ≤ 16 KiB", "", None), ("…", "5 more", "", None)])
table("message_meta", "msg", [
    ("message_id", "INTEGER", "pk", None), ("channel_id", "INTEGER", "fk", C), ("author_id", "INTEGER", "fk", U),
    ("msg_kind", "INTEGER", "", None), ("parent_id", "INTEGER", "", None), ("target_message_id", "INTEGER", "", None),
    ("broadcast_to_channel", "INTEGER", "", None), ("reply_count", "INTEGER", "", None),
    ("last_reply_at_ms", "INTEGER", "", None), ("edited_at_ms", "INTEGER", "", None), ("deleted", "INTEGER", "", None)])
table("reactions", "msg", [("message_id", "INTEGER", "pklogic", "message_meta.message_id"),
                           ("user_id", "INTEGER", "pkfk", U), ("name", "TEXT", "pk", None),
                           ("channel_id", "INTEGER", "fk", C), ("is_active", "INTEGER", "", None),
                           ("seq", "INTEGER unique", "", None)])
table("pins", "msg", [("channel_id", "INTEGER", "pklogic", C), ("message_id", "INTEGER", "pklogic", "message_meta.message_id"),
                      ("pinned_by", "INTEGER", "logic", U), ("pinned_at_ms", "INTEGER", "", None)])
table("messages", "legacy", [("id", "INTEGER", "pk", None), ("channel_id", "INTEGER", "fk", C),
                             ("author_id", "INTEGER", "fk", U), ("body", "TEXT", "", None),
                             ("att_*", "7 columns", "", None), ("sent_at_ms", "INTEGER", "", None)],
      note="legacy: copied into the segment logs at startup")
table("docs", "docs", [("channel_id", "INTEGER", "pkfk", C), ("doc_id", "INTEGER", "pk", None),
                       ("doc_kind", "canvas / list / bookmarks", "", None), ("creator_id", "INTEGER", "fk", U),
                       ("op_count", "INTEGER", "", None), ("created_at_ms", "INTEGER", "", None)])
table("doc_ops", "docs", [("id", "INTEGER", "pk", None), ("channel_id", "INTEGER", "fk", C),
                          ("doc_id", "INTEGER", "logic", "docs.doc_id"), ("seq", "INTEGER", "", None),
                          ("author_id", "INTEGER", "fk", U), ("key_id", "INTEGER", "", None),
                          ("member_epoch", "INTEGER", "", None), ("ciphertext", "BLOB ≤ 16 KiB", "", None),
                          ("…", "4 more", "", None)])
table("blobs", "file", [("sha", "BLOB(32)", "pk", None), ("size", "INTEGER", "", None),
                        ("created_at_ms", "INTEGER", "", None)])
table("blob_owners", "file", [("sha", "BLOB", "pkfk", B), ("user_id", "INTEGER", "pkfk", U)])
table("channel_blobs", "file", [("channel_id", "INTEGER", "pkfk", C), ("sha", "BLOB", "pkfk", B)])
table("emotes", "file", [("id", "INTEGER", "pk", None), ("name", "TEXT unique", "", None),
                         ("sha", "BLOB", "fk", B), ("creator_id", "INTEGER", "fk", U),
                         ("size", "INTEGER", "", None), ("created_at_ms", "INTEGER", "", None)])

GROUPS = {
    "acct": ("Accounts & security", "#2563eb", "#dbeafe"),
    "sync": ("Per-user synced settings", "#0891b2", "#cffafe"),
    "chan": ("Channels & membership", "#059669", "#d1fae5"),
    "msg": ("Messages", "#d97706", "#fef3c7"),
    "docs": ("Canvases, Lists, Bookmarks", "#db2777", "#fce7f3"),
    "file": ("Files & emotes", "#7c3aed", "#ede9fe"),
    "legacy": ("Legacy", "#64748b", "#e2e8f0"),
}
TARGET_COLOR = {"users": "#2563eb", "channels": "#059669", "blobs": "#7c3aed"}

COLS = [
    ["sessions", "password_resets", "user_totp", "totp_recovery_codes", "key_backups", "hub_meta"],
    ["users", "user_bookmarks", "user_sidebar", "user_groups"],
    ["channel_members", "sender_key_dist", "read_cursors", "invites", "invite_redemptions"],
    ["channels", "scheduled_messages", "docs", "doc_ops"],
    ["message_meta", "reactions", "pins", "messages"],
    ["blobs", "blob_owners", "channel_blobs", "emotes"],
]
TW, GAP, X0, Y0 = 262, 74, 30, 150
RH, HH = 19, 30
W = X0 * 2 + len(COLS) * TW + (len(COLS) - 1) * GAP + 70  # room for same-column links

pos = {}
heights = []
for ci, names in enumerate(COLS):
    y = Y0
    for n in names:
        h = HH + RH * len(T[n]["cols"]) + 8 + (18 if T[n]["note"] else 0)
        pos[n] = (X0 + ci * (TW + GAP), y, h)
        y += h + 30
    heights.append(y)
FILES_Y = heights[4] + 10
H = max(max(heights), FILES_Y + 150) + 80

s = Svg(W, H, bg="#f8fafc")
for k, c in TARGET_COLOR.items():
    s.marker("m-" + k, c)
s.marker("m-other", "#64748b")


def row_y(name, col):
    x, y, h = pos[name]
    for i, c in enumerate(T[name]["cols"]):
        if c[0] == col:
            return y + HH + RH * i + RH / 2 + 4
    raise KeyError((name, col))


# ------------------------------------------------------------------ relationships (drawn under the tables)
def link(src, col, target, logical):
    tname, tcol = target.split(".")
    sx, sy0, _ = pos[src]
    tx, ty0, _ = pos[tname]
    y1, y2 = row_y(src, col), row_y(tname, tcol)
    color = TARGET_COLOR.get(tname, "#64748b")
    mid = "m-" + (tname if tname in TARGET_COLOR else "other")
    if tx > sx:
        x1, x2 = sx + TW, tx
        d = f"M{x1},{y1} C{x1 + 60},{y1} {x2 - 60},{y2} {x2 - 2},{y2}"
    elif tx < sx:
        x1, x2 = sx, tx + TW
        d = f"M{x1},{y1} C{x1 - 60},{y1} {x2 + 60},{y2} {x2 + 2},{y2}"
    else:  # same column: loop out on the right side
        x1 = x2 = sx + TW
        bulge = 46 + abs(y2 - y1) * 0.08
        d = f"M{x1},{y1} C{x1 + bulge},{y1} {x2 + bulge},{y2} {x2 + 2},{y2}"
    s.path(d, color, sw=1.5, opacity=0.6, dash="5 4" if logical else None, mid=mid)


for name, t in T.items():
    for c in t["cols"]:
        if c[3]:
            link(name, c[0], c[3], "logic" in c[2])

# ------------------------------------------------------------------ tables
for name, t in T.items():
    x, y, h = pos[name]
    label, stroke, fill = GROUPS[t["group"]]
    s.rect(x, y, TW, h, "#ffffff", stroke, rx=8, sw=1.6)
    s.rect(x, y, TW, HH, fill, "none", rx=8)
    s.rect(x, y + HH - 8, TW, 8, fill, "none", rx=0)
    s.line([(x, y + HH), (x + TW, y + HH)], stroke, sw=1, end=False)
    s.text(x + 10, y + 20, name, 14, 800, "#0f172a", family="Menlo, Consolas, monospace")
    for i, (col, typ, kind, target) in enumerate(t["cols"]):
        ry = y + HH + RH * i + 17
        if i % 2 == 1:
            s.rect(x + 1, ry - 13.5, TW - 2, RH, "#f8fafc", "none", rx=0)
        badge = ""
        if "pk" in kind:
            badge = "PK"
        if kind in ("fk", "pkfk"):
            badge = "PK FK" if kind == "pkfk" else "FK"
        if kind in ("logic", "pklogic"):
            badge = "PK →" if kind == "pklogic" else "→"
        weight = 700 if "pk" in kind else 500
        s.text(x + 10, ry, col, 12, weight, "#0f172a", family="Menlo, Consolas, monospace")
        if badge:
            bcol = TARGET_COLOR.get((target or "").split(".")[0], "#b45309") if "fk" in kind or "logic" in kind else "#b45309"
            s.text(x + TW - 10, ry, badge, 10, 800, bcol, anchor="end")
            s.text(x + TW - 14 - len(badge) * 7, ry, typ, 11, 400, "#64748b", anchor="end")
        else:
            s.text(x + TW - 10, ry, typ, 11, 400, "#64748b", anchor="end")
    if t["note"]:
        s.text(x + 10, y + h - 9, t["note"], 10.5, 500, "#64748b", italic=True)

# ------------------------------------------------------------------ files on disk (not SQLite)
fx = pos["message_meta"][0]
s.rect(fx, FILES_Y, TW * 2 + GAP, 120, "#fffbeb", "#d97706", rx=10, sw=1.6, dash="6 4")
s.text(fx + 14, FILES_Y + 26, "Outside SQLite: plain files next to clack-server.db", 14, 800, "#92400e")
s.text(fx + 14, FILES_Y + 50, "clack-server-segments/   one append-only log per channel", 12, 600, "#78350f",
       family="Menlo, Consolas, monospace")
s.text(fx + 14, FILES_Y + 68, "message_meta.message_id = record id in the channel's log", 11.5, 500, "#78350f")
s.text(fx + 14, FILES_Y + 92, "clack-server-blobs/   encrypted file bytes", 12, 600, "#78350f",
       family="Menlo, Consolas, monospace")
s.text(fx + 14, FILES_Y + 110, "blobs.sha = the file's name (SHA-256 hex)", 11.5, 500, "#78350f")

# ------------------------------------------------------------------ header and legend
s.text(30, 42, "clack_server database: clack-server.db (SQLite)", 26, 800, "#0f172a")
s.text(30, 68, "27 tables from server/server_db.c, including the columns added by later migrations. "
       "Everything private is stored encrypted or as a hash: the hub cannot read messages, files, "
       "sidebar/bookmark blobs or key backups.", 13.5, 400, "#475569")
lx, ly = 30, 100
for key in ["acct", "sync", "chan", "msg", "docs", "file", "legacy"]:
    label, stroke, fill = GROUPS[key]
    s.rect(lx, ly, 16, 16, fill, stroke, rx=4, sw=1.4)
    s.text(lx + 22, ly + 13, label, 12.5, 600, "#334155")
    lx += 40 + len(label) * 7.6
ly2 = H - 60
s.text(30, ly2, "Lines:", 12.5, 800, "#334155")
items = [("#2563eb", None, "→ users.id"), ("#059669", None, "→ channels.id"), ("#7c3aed", None, "→ blobs.sha"),
         ("#64748b", None, "→ other table"), ("#64748b", "5 4", "logical link (no FOREIGN KEY constraint)")]
lx = 80
for color, dash, label in items:
    s.line([(lx, ly2 - 4), (lx + 34, ly2 - 4)], color, sw=2, dash=dash, end=False)
    s.text(lx + 40, ly2, label, 12.5, 500, "#334155")
    lx += 60 + len(label) * 7
s.text(30, ly2 + 26, "PK = primary key (two PK rows = composite key).  FK = declared foreign key.  "
       "*_ms columns are Unix times in milliseconds. Codes and tokens are stored only as BLAKE2b hashes; passwords use Argon2id.",
       12.5, 500, "#475569")

sys.stdout.write(s.render("clack_server SQLite schema: tables and relationships"))
print(W, H, file=sys.stderr)
