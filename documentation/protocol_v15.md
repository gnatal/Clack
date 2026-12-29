# Wire Protocol v15 (`PROTO_VERSION = 15`): Channels, Group DMs, Guests, Documents & Federation

Protocol v15 is the wire half of Part 16. It adds:

- **Channel structure:**
  - public and private channels;
  - a channel browser with self-join;
  - topics and descriptions;
  - rename, archive (read-only) and delete.
- **Group DMs:** 3 to 9 people, with conversion to a private channel.
- **Guest accounts:** single-channel and multi-channel guests, who see only the people they share a channel with.
- **An encrypted personal sidebar layout:** sections, starred channels and filters, synced across your devices.
- **E2EE channel documents:** Canvases (a CRDT), Lists (typed tables) and the Bookmarks bar, all carried in one per-channel operation log.
- **Hub-to-hub federation:** a channel shared with another self-hosted hub, over signed `FED` envelopes. Messages stay end-to-end encrypted.

**The zero-knowledge invariant is unchanged.** The hub never sees:
- message, canvas, list or bookmark contents;
- sidebar layouts;
- document keys.

What a hub does learn:
- who wrote to which document of which channel;
- the visible channel metadata: name, topic, description, visibility, archived. These are plaintext, like channel names already were.

Encoding rules are as before:
- The 24-byte frame header is little-endian; bodies are big-endian.
- Every decoder rejects:
  - truncated bodies and trailing bytes;
  - zero ids where an id is required;
  - booleans other than `0`/`1`;
  - unknown enum values or flag bits.
- Encoders refuse anything their own decoder would reject.

Field types:
- `short_text` is `u8 len` followed by that many bytes.
- `text16` is `u16 len` followed by bytes.
- `name` is a `short_text` in the user/channel name alphabet.
- `ids` is `u16 count` followed by `count × u64`, strictly increasing and non-zero.

---

## 1. Changes to existing packets

| Packet | Change |
| --- | --- |
| `USER` (hub → client) | New flag bits `0x02 GUEST` and `0x04 REMOTE`. Appends `u64 global_id` (non-zero). A `REMOTE` user's name is `name@label` (§7). |
| `WELCOME` | New account flag `0x08 GUEST`: the client hides what guests cannot do. |
| `CHANNEL` (hub → client) | New kind `GROUP_DM (2)`. Appends the **v15 tail** (§1.1). |
| `CREATE_CHANNEL` (→ hub) | Appends `u8 visibility`: `PUBLIC (0)` or `PRIVATE (1)`. |
| `WORKSPACE_INFO` features | New bit `0x20 FEDERATION`: this hub shares channels with other hubs. |
| `ERROR` | New code `21 ARCHIVED`: the channel is read-only. |

### 1.1 CHANNEL tail

```
u8   visibility      PUBLIC (0) | PRIVATE (1)
u8   flags           0x01 ARCHIVED, 0x02 SHARED
u64  creator_id      0 = made by the hub (e.g. a shared channel)
short_text topic     ≤ 250 bytes, one line
text16 description   ≤ 500 bytes (newlines allowed)
u64  docs_rev        highest document-log seq (clients DOC_SYNC when it moves)
u32  member_epoch    bumped on every leave or kick
u64  crypto_id       SHARED only (else 0): the id E2EE binds (§7.3)
```

Rules:
- DMs and group DMs are always `PRIVATE`, with no flags, no topic and no description.
- `SHARED` is set exactly when `crypto_id ≠ 0`.
- The hub re-announces a channel to its members whenever any field above changes. Clients treat a repeated `CHANNEL` as an update, not as a new channel.

---

## 2. New packets

| Code | Name | Direction | Body |
| --- | --- | --- | --- |
| `0x2B` | `CHANNEL_LIST_PUBLIC` | → hub | empty |
| `0x2C` | `CHANNEL_JOIN` | → hub | `u64 channel_id` |
| `0x2D` | `CHANNEL_UPDATE` | → hub | `u64 channel_id`, `u8 op`, then the op's argument (§3) |
| `0x2E` | `OPEN_GROUP_DM` | → hub | `ids` (2 … 8 other people, not yourself) |
| `0x2F` | `CONVERT_GROUP_DM` | → hub | `u64 channel_id`, `name` |
| `0x30` | `GUEST_INVITE_CREATE` | → hub | `u64 expires_in_ms`, `u32 max_uses`, `u8 guest_kind`, `ids` (1 … 16 channels) |
| `0x31` | `DOC_SYNC` | → hub | `u64 channel_id`, `u64 after_seq` |
| `0x32` | `SIDEBAR_SYNC` | both | → hub: `u64 version`, `u16 len`, sealed blob. → client: `u64 version`, `u64 updated_at_ms`, `u16 len`, blob |
| `0x33` | `DOC_OP` | both | §5 |
| `0x34` | `FED` | hub ↔ hub | `u16 len`, signed envelope (§7). Clients reject it in both directions. |
| `0x5F` | `CHANNEL_DIRECTORY` | → client | `u64 channel_id`, `name`, `short_text topic`, `text16 description`, `u8 flags`, `u8 is_member`, `u32 member_count`, `u64 creator_id`, `u64 created_at_ms` |
| `0x60` | `CHANNEL_LIST_DONE` | → client | `u32 count` |
| `0x61` | `CHANNEL_REMOVED` | → client | `u64 channel_id`, `u64 by_user_id` |
| `0x62` | `DOC_SYNC_DONE` | → client | `u64 channel_id`, `u64 up_to_seq`, `u8 has_more` |

Frame header routing:
- The channel-scoped packets carry their channel id in `channel_id`.
- `DOC_OP` and `SIDEBAR_SYNC` set `PROTO_FLAG_E2EE`.
- `DOC_OP` carries `seq` (hub → client) or `client_nonce` (→ hub) in `message_id`.

---

## 3. Channels (hub rules)

**Browser.**
- `CHANNEL_LIST_PUBLIC` answers with one `CHANNEL_DIRECTORY` per public `#channel`, plus every private channel the asker is already in, then `CHANNEL_LIST_DONE`.
- Long answers are paced by the connection's send budget.
- Private channels are never listed to non-members.

**Self-join.**
- `CHANNEL_JOIN` succeeds only for a live, public, named channel.
- The joiner receives `CHANNEL`, and every member receives `MEMBER`.
- Existing members' clients see the new member and send them their current Sender Key, exactly as after an invite (Part 10).
- Anything else gets `ERROR(FORBIDDEN)`. A private channel looks the same as a missing one.

**Updates (`CHANNEL_UPDATE.op`).**

| Op | Argument | Who |
| --- | --- | --- |
| `RENAME (1)` | `name` | creator |
| `TOPIC (2)` | `short_text` (may be empty) | any member |
| `DESCRIPTION (3)` | `text16` (may be empty) | any member |
| `VISIBILITY (4)` | `u8 visibility` | creator |
| `ARCHIVE (5)` / `UNARCHIVE (6)` | none | creator |
| `DELETE (7)` | none | creator |

Rules:
- Guests may not update channels.
- DMs and group DMs cannot be updated.
- Taking a name another channel already has gets `ERROR(CHANNEL_EXISTS)`.

**Archive.**
- An archived channel keeps its history and its members.
- The hub refuses with `ERROR(ARCHIVED)` any new post, edit, reaction, pin or document op other than a key share.
- Readers still need document keys, so key shares are still accepted.

**Delete.**
- Membership and the channel row are marked deleted.
- Every member receives `CHANNEL_REMOVED`, and the channel's segments become unreachable.

---

## 4. Group DMs and guests

**Group DMs.**
- `OPEN_GROUP_DM` names 2 to 8 other active local users whom the opener can see. Remote (federated) people are refused.
- If a group DM with exactly that set of people already exists, the hub re-sends its `CHANNEL` to the opener. Otherwise it creates one: kind `GROUP_DM`, no name, private.
- Encryption is Part 10 Sender Keys, as in any channel.
- `CONVERT_GROUP_DM` (any member who is not a guest) gives it a name. It becomes a private named channel with the same id, members and history, and the converter becomes its creator.
- The client keeps group DMs in memory only; they come back from the hub at every sign-in.

**Guests.**
- A member creates a guest invite: it names channels they created that are not archived, and needs `member_invites` and a registration mode that is not `closed`.
- The reply is an `INVITE_LINK` carrying the code once.
- Registering with that code creates a guest account. It is granted those channels in the same transaction as the account itself. `SINGLE (1)` must name exactly one channel; `MULTI (2)` may name up to 16.
- **Visibility graph:** a guest receives `USER`, `PROFILE` and `IDENTITY_KEY` only for itself and the people it shares a live channel with. A hidden user looks exactly like a missing one.
- Members see guests, marked with the `GUEST` flag.
- Guests get `ERROR(FORBIDDEN)` for browsing, joining, creating or updating channels, converting group DMs, inviting, and user groups. They may open a group DM, but only with people they can already see.

---

## 5. Documents: Canvases, Lists, the Bookmarks bar

Each channel has one append-only **document log** on the hub. Every op gets the next `seq` (1, 2, 3, … without gaps), so a client that sees a gap knows to `DOC_SYNC`.

```
DOC_OP → hub:    u64 channel_id, u64 doc_id, u8 doc_kind, u64 client_nonce,
                 u64 recipient_id, u32 key_id, u16 len, ciphertext
DOC_OP → client: the same, then u64 seq, u64 author_id, u64 sent_at_ms, u32 member_epoch
```

| `doc_kind` | Meaning |
| --- | --- |
| `KEYS (0)` | A document key share: `doc_id = 0`. `recipient_id` must be a current member. Only the recipient can open it. |
| `CANVAS (1)` | A markdown Canvas: an RGA text CRDT of code points (`src/ui/model/sync/canvas_crdt.h`). |
| `LIST (2)` | A typed table (`src/ui/model/sync/list_table.h`): text, status, person, date, checkbox and priority columns; last writer wins per cell; row comments. |
| `BOOKMARKS (3)` | The channel's bookmarks bar (`doc_id = 1`): last writer wins per bookmark. |

Hub caps:
- 64 documents per channel and 20 000 ops per document.
- Every op counts against its author's storage quota.
- A `DOC_SYNC` page holds at most 128 ops or 96 KiB, followed by `DOC_SYNC_DONE` (`has_more` asks for the next page).

**Canvas checklists.**
- A line that starts with `- [ ]` or `- [x]` outside a code fence is a checklist item. The canvas lists its items under the editor, and clicking one rewrites the mark as an ordinary `CANVAS` op, so the wire format is unchanged.
- Two members who toggle the same item at once each insert a mark, which gives `[xx]` or `[  ]`. Clients read a run of spaces and `x` as one mark, ticked if it holds any `x`, and the next toggle writes a single mark again.

**Unsent canvas edits.**
- A client applies its own `CANVAS` op at once and keeps it until the hub's live echo returns its `client_nonce`. It sends one op per channel at a time, sends it again after 10 seconds without an echo, and sends what is left after a reconnect and `DOC_SYNC`.
- A repeated op is harmless: inserts and deletes already applied are ignored.
- Unsent edits live in memory only. Quitting before they are sent loses them.
- The editor holds 32 KiB. For a longer canvas it shows the first part and writes the hidden end back unchanged with every save.

**Crypto** (`src/crypto/doc_keys.h`, libsodium only):
- Each channel has a keyring of random 256-bit document keys, each with a random `key_id` and the `member_epoch` it was made for.
- After a member leaves (a newer `member_epoch`), the next writer makes a fresh key, so people who left never read new edits.
- A **share** is sealed for one member with a key derived from the pairwise X25519 key. Its AAD binds the channel, sender, recipient and `key_id`.
- An **op** is sealed with XChaCha20-Poly1305 under a document key and signed by its author's Ed25519 identity. The signature covers the channel, document, kind and `key_id`. A member who holds the key still cannot forge someone else's edit, and the hub cannot move an op to another document without detection.
- Op plaintexts are hostile input: bounded readers fail closed, and every op is validated before it touches a document.

**Sidebar layout.**
- `SIDEBAR_SYNC` stores one opaque blob per account. The client seals it for itself under a key derived from its identity.
- The newest `version` wins. The hub echoes the stored copy to every device of the account.
- Inside the blob (`src/ui/model/navigation/sidebar_sections.h`): custom sections with their channels, starred channel ids, the unreads-only filter, collapsed state, the sort order (alphabetical, recent activity, or custom drag order), and the custom channel order list.

---

## 6. Errors

| Situation | Answer |
| --- | --- |
| Join of a private, missing, deleted or non-named channel | `ERROR(FORBIDDEN)` |
| Update by a non-creator (creator-only ops), a non-member, or a guest | `ERROR(FORBIDDEN)` |
| Rename or convert to a taken name | `ERROR(CHANNEL_EXISTS)` |
| Post, edit, reaction, pin or document op in an archived channel | `ERROR(ARCHIVED)` |
| Group DM naming yourself, an unknown, inactive, hidden or remote user | `ERROR(NO_SUCH_USER)` |
| Guest invite for a channel you did not create, or one that is archived | `ERROR(FORBIDDEN)` |
| Too many documents, or too many ops in one | `ERROR(LIMIT_REACHED)` |

---

## 7. Federation (hub ↔ hub)

Two operators share one channel between their hubs, the equivalent of Slack Connect.

### 7.1 Configuration and the link

```toml
[federation]
label = "acme"     # how the other hub names us: [a-z0-9-], 1..15
peers = "globex,203.0.113.7,7200,<their 64-hex identity key>,shared-eng"
```

Each peer entry is `label,host,port,identity,channel`. Up to 4 peers.

**Identity.**
- The identity is the other hub's Ed25519 key. `clack_server` logs its own key at startup ("hub identity key").
- Operators exchange keys out of band and **pin** them. Nothing is trusted on first use.

**Who dials.**
- Exactly one hub of a pair dials: it has `host` and `port`. The other leaves `host` empty and accepts on its normal port.
- Hosts must be numeric IPv4 or IPv6 addresses (`AI_NUMERICHOST`), so the hub thread never blocks on DNS.
- A dropped link is redialed every 3 s.

**Handshake.**
- The link runs the usual signed handshake. The dialer acts as the client and also signs its side with the hub identity, which the dialer checks against the pinned key.
- Both sides then send `HELLO`, and everything after that is a signed envelope.
- Native TLS is not used on federation links: the handshake already authenticates and encrypts them.

**The shared channel.**
- It exists on both hubs from startup: public, created by the hub (`creator_id = 0`) if it was missing.
- It is marked `SHARED`, with the `crypto_id` from §7.3.

### 7.2 Envelopes (`src/net/fed.h`)

```
u8 version (1), u8 type, u8[32] from_hub, u8[32] to_hub, u64 seq, i64 sent_at_ms,
u16 body_len, body, u8[64] signature
```

The signature is Ed25519 by `from_hub` over BLAKE2b(`"clack-fed-v1"` ‖ everything before it).

The receiver refuses an envelope when:
- it is not from a pinned peer, or is signed by anyone else;
- it is not addressed to this hub (`to_hub`), which blocks reflection and replay to a third hub;
- its `seq` is not strictly greater than the last one seen on that link direction (senders start at their boot time × 1000, so restarts keep increasing);
- `sent_at_ms` is more than 5 minutes from the receiver's clock;
- its body is malformed.

A refused envelope closes the link.

| Type | Body |
| --- | --- |
| `HELLO (1)` | `short_text label` (the sender's), `name channel`. Must match the receiver's configuration for that peer. |
| `USER (2)` | `u64 global_id`, `name` (local part), `u8 has_key`, [E2EE public bundle]. The bundle's self-signature is verified. |
| `MEMBER (3)` | `u64 crypto_id`, `u64 global_id`, `u8 is_member` |
| `MESSAGE (4)` | `u64 crypto_id`, `u64 sender_global_id`, `u64 relay_id`, `u16 len`, E2EE ciphertext. Top-level posts only. |
| `SENDER_KEY (5)` | `u64 crypto_id`, `u64 sender_global_id`, `u64 recipient_global_id`, `u32 epoch`, `u16 len`, sealed Sender Key |

**Remote people.**
- A remote person becomes a local **shadow user** named `name@label`, holding their `global_id` and public bundle.
- A shadow user has no password and no usable token. Its name is not a valid sign-in name, so nobody can ever sign in as it.
- A name can never move to another `global_id`.
- Remote posts are stored, quota-checked and rate-limited like local ones, and are never echoed back to their origin hub.

### 7.3 End-to-end encryption across hubs

The two hubs give the channel and its people different local ids. So inside a shared channel, Sender Key distribution and group messages bind:
- the channel's **`crypto_id`**: the first 8 bytes of SHA-256(`"clack-fed-channel-v1"` ‖ the two hub keys in byte order ‖ the channel name), top bit cleared;
- every person's **`global_id`**: derived from their home hub's key and their user id, the same on both hubs.

The same ciphertext therefore verifies on both sides. The hubs only translate routing ids and relay ciphertext they cannot open. `tests/integration/test_part16.c` checks that a key bound to local ids does not open.

### 7.4 Limits (deferred)

- Only top-level posts cross the link: no thread replies, edits, reactions, attachments, documents, calls, or user profiles beyond the name.
- One shared channel per peer, and one dialer per pair.
- Sharing a channel that already has history starts a new encryption scope: old messages bound local ids.
- Identity rotations propagate at the next link-up or join.

Client-side tests:
- `tests/unit/test_protocol.c` covers v15 encoding and decoding.
- `tests/unit/test_federation_sig.c` covers the envelopes.
- `tests/unit/test_doc_keys.c`, `test_canvas_crdt.c`, `test_lists_table.c` and `test_sidebar_sections.c` cover documents and the layout.
- `tests/integration/test_canvas_sync.c` covers offline, lost and refused canvas edits, channel switches and canvases longer than the editor.
- `tests/integration/test_clicks.c` clicks canvas checklist items and opens the sealed ops they send.
- `tests/integration/test_part16.c` exercises the hub rules and a two-hub federation against live hubs.
