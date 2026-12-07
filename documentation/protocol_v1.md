# Clack Wire Protocol v1 (superseded)

> **Superseded by [`protocol_v2.md`](protocol_v2.md)** (Part 2: client ↔ hub).
> Kept for reference: it describes the Part 1 peer-to-peer protocol. Its
> framing and handshake sections still apply to v2.

Direct peer-to-peer chat over one TCP connection. Every byte received from the
network is treated as hostile; every check below happens **before** the data is
used or buffered further. Implementation: `src/net/protocol.c` (pure encoding
and decoding) and `src/net/transport.c` (sockets and state machine).

All integers are **unsigned big-endian** unless stated otherwise.

## 1. Framing

Every message on the wire, including the handshake, is a frame:

| Offset | Size | Field     | Rules                                         |
| -----: | ---: | --------- | --------------------------------------------- |
|      0 |    4 | `length`  | `1 ≤ length ≤ 65536` (`PROTO_MAX_FRAME_BYTES`) |
|      4 |  `length` | `payload` | Meaning depends on the connection state |

* The length is validated as soon as its 4 bytes arrive. `0` gives
  `ERR_FRAME_EMPTY`; anything above 65536 gives `ERR_FRAME_TOO_LARGE`. Either
  way the connection is dropped without reading the body.
* The receive buffer has a fixed size of `4 + 65536` bytes, so a peer cannot
  make the client allocate memory by lying about lengths.

## 2. Connection state machine

```
  dialer (client)                               listener (server)
  ───────────────                               ─────────────────
  TCP connect  ───────────────────────────────▶ accept (1 peer max; extras closed)
  send HELLO   ───────── frame: HELLO ────────▶
               ◀──────── frame: HELLO ───────── send HELLO
  derive keys                                   derive keys
  send HEADER  ───────── frame: HEADER ───────▶
               ◀──────── frame: HEADER ──────── send HEADER
  ═══════════════════ SECURE: encrypted packets only ═══════════════════
  send IDENT   ───────── frame: E(IDENT) ─────▶
               ◀──────── frame: E(IDENT) ────── send IDENT
               ◀───────▶ frame: E(TEXT) …
```

Both sides send their frames without waiting for each other. The handshake
(HELLO → HEADER) must finish within **10 seconds** or the link is dropped with
`ERR_TIMEOUT`, so a silent connection can't hold the single peer slot forever.

### 2.1 HELLO (plaintext, exactly 37 bytes)

| Offset | Size | Field        | Rules                                     |
| -----: | ---: | ------------ | ----------------------------------------- |
|      0 |    4 | `magic`      | ASCII `CLK1`; otherwise `ERR_MALFORMED_PACKET` |
|      4 |    1 | `version`    | `1`; otherwise `ERR_UNSUPPORTED_VERSION`  |
|      5 |   32 | `public_key` | Ephemeral X25519 key (`crypto_kx`)        |

Any other payload length is `ERR_MALFORMED_PACKET`. A low-order (weak) public
key makes key derivation fail with `ERR_CRYPTO`.

### 2.2 HEADER (plaintext, exactly 24 bytes)

The `crypto_secretstream_xchacha20poly1305` header for the sender's outbound
stream. Any other length is `ERR_MALFORMED_PACKET`.

### 2.3 Key schedule

* Each connection generates fresh `crypto_kx` key pairs, so past traffic stays
  safe if a later key leaks (forward secrecy).
* The dialer uses `crypto_kx_client_session_keys` and the listener uses
  `crypto_kx_server_session_keys`. Each side ends up with separate `rx` and `tx`
  keys.
* Each direction is a separate `secretstream`, which authenticates every
  message and rejects tampering, reordering, replay, and truncation. Any
  decryption failure drops the link with `ERR_CRYPTO`.

### 2.4 Safety code (MITM detection)

The keys are not authenticated, so an active man-in-the-middle could sit
between the peers. To detect one, both clients show a **safety code**:

```
BLAKE2b-96( "clack-safety-v1" || client_public_key || server_public_key )
→ 6 groups of 4 decimal digits, e.g. "2505 1343 7189 6086 4627 7506"
```

Users compare it out of band, for example by voice. A mismatch means the
connection is being intercepted. Long-term identity keys arrive with accounts
in Part 5.

## 3. Encrypted packets (SECURE state)

After the handshake, each frame payload is one secretstream message:
`ciphertext = plaintext + 17 bytes` of authentication overhead. The decrypted
plaintext is a **packet**:

| Offset | Size | Field  |
| -----: | ---: | ------ |
|      0 |    1 | `type` |
|      1 |  …   | body   |

Unknown types are rejected. The body must be consumed **exactly**: trailing
bytes give `ERR_MALFORMED_PACKET`.

### 3.1 `IDENT` (type 1): the sender's display name

| Offset | Size       | Field      | Rules                                           |
| -----: | ---------: | ---------- | ----------------------------------------------- |
|      1 |          1 | `name_len` | `1 ≤ name_len ≤ 32`                             |
|      2 | `name_len` | `name`     | Valid UTF-8 and no ASCII control characters     |

### 3.2 `TEXT` (type 2): one chat message

| Offset | Size       | Field        | Rules                                                  |
| -----: | ---------: | ------------ | ------------------------------------------------------ |
|      1 |          8 | `msg_id`     | Sender-local counter (informational)                   |
|      9 |          8 | `sent_at_ms` | Signed Unix time in ms, from the sender's clock (untrusted) |
|     17 |          2 | `text_len`   | `1 ≤ text_len ≤ 8192` (`PROTO_MAX_TEXT_BYTES`)         |
|     19 | `text_len` | `text`       | Strict UTF-8; only `\n` and `\t` allowed as controls   |

Text is never NUL-terminated on the wire. The decoder returns a
length-tracked slice and copies it into a NUL-terminated heap buffer only after
validation.

## 4. Error codes

The UI shows these as the reason for a disconnect.

| `ErrCode`                 | Cause                                                        |
| ------------------------- | ------------------------------------------------------------ |
| `ERR_FRAME_EMPTY`         | Length prefix of 0                                           |
| `ERR_FRAME_TOO_LARGE`     | Length prefix above 65536                                    |
| `ERR_MALFORMED_PACKET`    | Bad magic, wrong fixed length, bad field length, unknown type, trailing bytes, control characters |
| `ERR_UNSUPPORTED_VERSION` | HELLO `version` ≠ 1                                          |
| `ERR_INVALID_UTF8`        | Name or text isn't well-formed UTF-8 (overlong, surrogate, > U+10FFFF, truncated) |
| `ERR_CRYPTO`              | Weak key, forged, altered, or replayed ciphertext            |
| `ERR_TIMEOUT`             | Handshake not finished within 10 s                           |
| `ERR_PEER_CLOSED`         | Peer closed the TCP connection                               |
| `ERR_NET`                 | Socket error                                                 |

Every protocol violation closes the connection. There are no error replies,
so an attacker learns nothing about which check failed.
