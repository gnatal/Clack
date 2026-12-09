# Wire Protocol v12 (`PROTO_VERSION = 12`): Workspaces, Invites & TLS

Protocol v12 is the wire half of Part 13 (the self-hosting kit and multi-workspace client). It adds:

- a **workspace description** that the hub sends once a session is secured;
- **invite codes**, which gate registration, can be created by the operator (CLI) or by members (in the app), and are redeemed in `REGISTER`;
- two **refusal errors**;
- **native TLS 1.3** beneath the existing pinned-identity handshake.

The zero-knowledge invariant is unchanged: nothing here carries message content, keys or anything derived from them. All integers are little-endian. `short_text` is a `u8` length followed by that many bytes.

---

## 1. Transport: TLS 1.3 (optional, per hub)

When the operator configures `[tls] cert` and `key`, **every** connection on the hub's port (chat and data) starts with a TLS 1.3 handshake (OpenSSL, `TLS1_3_VERSION` minimum, no fallback). The Clack handshake then runs inside TLS exactly as in v11, so a client still pins the hub's identity fingerprint. TLS adds certificate-based authentication for first contact and hides the handshake metadata from on-path observers.

| | Client behaviour |
| --- | --- |
| Server field `tls://host:port`, CLI `--tls` | TLS required; the certificate is verified against the system trust store and the host name (`X509_VERIFY_PARAM_set1_host`). |
| CLI `--tls-ca <file>` | TLS with that CA bundle instead of the system store (self-signed test deployments). |
| Plain `host:port` against a TLS hub | Handshake fails; the hub counts `clack_tls_handshake_failures_total`. |

IPv6 literals are written in brackets everywhere: `[::1]:7200`, `tls://[2001:db8::5]:7200`.

---

## 2. New packets

### Client → hub (chat session, signed in)

| Code | Name | Body | Notes |
| --- | --- | --- | --- |
| `0x19` | `INVITE_LINK_CREATE` | `u64 expires_in_ms`, `u32 max_uses` | `expires_in_ms`: `0` = never, else `1..PROTO_MAX_INVITE_TTL_MS` (366 days). `max_uses`: `0` = unlimited, else `1..100000`. Only allowed when the workspace has `PROTO_FEATURE_INVITES`. Rate-limited per user. |
| `0x1A` | `INVITE_LINK_REVOKE` | `u64 invite_id` (≠ 0) | Only the creator may revoke. The hub answers with a fresh list. |
| `0x1B` | `INVITE_LINK_LIST` | (none) | Lists the caller's own invites, at most `HUB_MAX_LISTED_INVITES`. |

### Hub → client

| Code | Name | Body |
| --- | --- | --- |
| `0x58` | `WORKSPACE_INFO` | `short_text name` (1..64 bytes UTF-8, no control characters), `u8 has_icon`, [`32 B icon_sha256`, `u64 icon_size`], `short_text server_version` (printable ASCII, no spaces), `u8 registration`, `u32 features` |
| `0x59` | `INVITE_LINK` | `u64 invite_id`, `u64 creator_id` (0 = operator), `i64 created_at_ms`, `i64 expires_at_ms` (0 = never), `u32 max_uses`, `u32 uses_count`, `u8 is_revoked`, `u8 has_code`, [`20 B code`] |
| `0x5A` | `INVITE_LINK_LIST_DONE` | `u32 count` |

`INVITE_LINK.has_code` is set **only** in the direct answer to `INVITE_LINK_CREATE`. The hub stores only a keyed BLAKE2b hash of each code (`auth_invite_code_hash`, key context `clack-invite-code-v1`), so it cannot show a code again. Listed invites never carry one.

`registration`: `0` OPEN, `1` INVITE_ONLY, `2` CLOSED. A zero-initialised library `HubConfig` is OPEN for backwards-compatible tests; the `clack_server` binary and every shipped config default to **INVITE_ONLY**.

`features` bits (unknown bits are ignored):

| Bit | Name | Meaning |
| --- | --- | --- |
| `0x01` | `PROTO_FEATURE_E2EE` | Always set (end-to-end encrypted messaging). |
| `0x02` | `PROTO_FEATURE_CALLS` | The UDP call relay is running. |
| `0x04` | `PROTO_FEATURE_TLS` | This hub speaks native TLS 1.3. |
| `0x08` | `PROTO_FEATURE_INVITES` | Members may create invite links (and registration is not CLOSED). |

---

## 3. `REGISTER` invite field

`AUTH` with method `REGISTER` gains a trailing optional field, after the legacy-token field:

```
short_text password
u8         has_legacy_token   [32 B legacy_token]
u8         has_invite         [20 B invite_code]     ← v12
```

The code uses the same 20-character alphabet as reset codes and is sent in canonical form (upper-case, no separators). It is **secret**: it is never logged and is wiped from client memory once sent.

Hub rules (`hub_check_registration`):

1. `CLOSED`, or a handle that does not match a configured suffix → `REGISTRATION_CLOSED`.
2. `INVITE_ONLY` without an invite → `INVALID_INVITE`.
3. Any invite that is given (even on an OPEN hub) must exist, be unexpired and unrevoked, and have uses left. Otherwise → `INVALID_INVITE`.
4. After password hashing, the user insert and the invite redemption (a conditional `UPDATE invites SET uses_count = uses_count + 1 WHERE …` that only matches a still-usable invite) run in **one** SQLite transaction. If the redemption loses a race, the account is rolled back and the result is `INVALID_INVITE`, so an invite can never be over-spent.

Logging in with an existing account ignores the registration policy.

---

## 4. New error codes

| Code | Name | When |
| --- | --- | --- |
| `19` | `PROTO_ERR_INVALID_INVITE` | Unknown, expired, used-up or revoked invite, or a missing one on an invite-only hub. |
| `20` | `PROTO_ERR_REGISTRATION_CLOSED` | The hub accepts no new accounts (or the handle suffix is not allowed). |

---

## 5. Ordering

```
client                         hub
  ── TLS 1.3 (if configured) ──
  ── Clack handshake (pinned identity) ──
  AUTH(REGISTER, …, invite) ─▶
                           ◀── WORKSPACE_INFO
                           ◀── WELCOME | ERROR(INVALID_INVITE | REGISTRATION_CLOSED | …)
```

`WORKSPACE_INFO` is sent **before** `WELCOME` on every accepted chat session. It is also sent before the two v12 refusals, so the sign-in screen can name the workspace ("Acme Corp is invite-only"). It is never sent on data connections.

---

## 6. Invite links

Clients exchange invites as links that hold no account data:

```
clack://invite/<host>:<port>/<CODE>[?tls=1]
clack://invite/[<ipv6>]:<port>/<CODE>[?tls=1]
```

The sign-in screen's server field accepts the whole link and fills the server, TLS and invite fields from it. `clack_server --create-invite` prints the code and a ready link. When a member creates an invite in the app, the link is copied to the clipboard and the client wipes its own copy.

---

## 7. Client partitioning (multi-workspace)

Each workspace is a separate `AppState` with its own transport, SQLite database (`clack-<user>@<host>-<port>.db`, where IPv6 `:` becomes `_`), media cache, FTS5 index, E2EE identity and sender keys. Each also has its own keychain namespace (`user@host:port`, bracketed for IPv6). Nothing is shared between workspaces, and the hub sees each one as an unrelated client. The saved workspace list (`workspaces` in the preferences directory) holds only `user`, `host`, `port`, `tls`, `user_id`, the pinned identity and the name. It never holds credentials.
