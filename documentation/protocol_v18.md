# Wire Protocol v18 (Part 20: Deferred Features & Cross-Cutting Polish)

Protocol v18 (`PROTO_VERSION = 18`) closes all deferred items from Parts 15–19 without breaking existing client/hub framing or end-to-end encryption guarantees.

## 1. Extended Federation Envelopes (`PACKET_FED`, `src/net/fed.h`)

Every federation frame remains signed by the sending hub's pinned Ed25519 key (`auth_fed_sign`), addressed to the receiving hub's key, strictly monotonic in `seq`, and bounded by `FED_MAX_SKEW_MS` (5 minutes).

In addition to `FED_HELLO (1)`, `FED_USER (2)`, `FED_MEMBER (3)`, `FED_MESSAGE (4)`, and `FED_SENDER_KEY (5)`, v18 adds:

| `FedType` | Value | Body Fields (Big-Endian) | Purpose |
| :--- | :--- | :--- | :--- |
| `FED_THREAD_REPLY` | `6` | `u64 crypto_id, u64 sender_global_id, u64 relay_id, u64 parent_relay_id, u16 len, bytes ct` | E2EE thread reply with cross-hub parent relay-ID mapping |
| `FED_EDIT` | `7` | `u64 crypto_id, u64 sender_global_id, u64 target_relay_id, u16 len, bytes ct` | E2EE message edit targeting a relayed or local message |
| `FED_DELETE` | `8` | `u64 crypto_id, u64 sender_global_id, u64 target_relay_id` | Tombstone deletion of a federated message |
| `FED_REACTION` | `9` | `u64 crypto_id, u64 sender_global_id, u64 target_relay_id, u8 is_add, short_text emoji` | Emoji reaction add/remove across hubs |
| `FED_ATTACHMENT` | `10` | `u64 crypto_id, u64 sender_global_id, u64 relay_id, u8[32] sha256, u64 size_bytes, u16 len, bytes ct` | Encrypted attachment reference + E2EE metadata envelope |
| `FED_DOC_OP` | `11` | `u64 crypto_id, u64 sender_global_id, u64 doc_id, u8 doc_kind, u64 seq, u16 len, bytes ct` | E2EE Canvas / List / Bookmarks Bar CRDT operation |
| `FED_KEY_ROTATE` | `12` | `u64 global_id, E2eePublicBundle e2ee_key, i64 rotated_at_ms` | Immediate propagation of a user's rotated E2EE identity bundle |
| `FED_CHANNEL_SYNC` | `13` | `u64 crypto_id, name channel_name, u8 history_scope, i64 history_since_ms` | Multi-channel negotiation (`HUB_MAX_FED_CHANNELS = 8`) & history scope (`NEW_ONLY` / `SINCE`) |

### Multi-Channel, DNS, TLS 1.3 & Symmetric Dialing
- Peer definitions accept `chan1|chan2|...` (up to 8 shared channels per peer) and an optional `,tls` suffix enabling native TLS 1.3 transport on the outbound federation dial (`tls_client_context_create` + `link_attach_tls`).
- `hub_fed_dial` supports both numeric IPv4/IPv6 addresses and RFC 1123 DNS hostnames.
- Both hubs may configure each other's host/port for symmetric/failover dialing. Simultaneous dials resolve deterministically using lexicographic comparison of the two hubs' Ed25519 public keys.

## 2. Extended Bookmarks Bar (`PACKET_DOC_OP`, `src/ui/model/navigation/bookmarks_bar.h`)

`BookmarksBar` retains backwards compatibility with v1 `BAR_REC_ITEM (1)` records and adds `BAR_REC_ITEM_V2 (2)`:
- `u8 kind`: `BAR_KIND_LINK (0)`, `BAR_KIND_FOLDER (1)`, `BAR_KIND_FILE (2)`, `BAR_KIND_CANVAS (3)`.
- `CrdtId folder_id`: zero for top-level bar items, or the parent folder's `CrdtId` (folders are strictly one level deep to prevent cycles).
- `u64 target_id`: Canvas document ID or message ID for `BAR_KIND_CANVAS` / `BAR_KIND_FILE`.

## 3. Local SQLite Persistence for Group DMs (Schema v13)

Local client SQLite (`src/db/db.c`) bumps `DB_SCHEMA_VERSION` to `13`, adding `channels.kind INTEGER NOT NULL DEFAULT 0` (`0 = NORMAL`, `1 = DM`, `2 = GROUP_DM`). Group DMs are persisted immediately on announcement via `store_upsert_group_dm` and reloaded offline on launch before hub sync completes.
