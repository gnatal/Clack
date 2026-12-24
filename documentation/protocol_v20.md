# Wire Protocol v20 (Bots, Slash Commands, Cards and Webhooks)

Protocol v20 (`PROTO_VERSION = 20`) adds bot accounts, slash commands, card actions, ephemeral answers and the admin packets that manage them. Framing (24-byte header, big-endian bodies) and end-to-end encryption are unchanged. What these features do for users and admins is in [`bots.md`](bots.md).

Encoders and decoders are in `src/net/protocol_v20.c`, and the client-side mapping is in `src/net/transport_v20.c`. `text16` is a `u16` length plus UTF-8. `short_text` is a `u8` length plus one line of UTF-8.

## 1. Bot accounts

`PACKET_USER` carries an `is_bot` flag. A bot signs in with `AUTH` method `TOKEN`. Its token is an ordinary session token, valid for ten years, written as `clackbot-` and unpadded base64url. The server refuses a bot any packet its scopes do not cover:

| Scope | Bit | Packets |
| :--- | :--- | :--- |
| `messages:write` | `0x01` | `SEND_TEXT`, `TYPING`, public `BOT_RESPOND` |
| `messages:read` | `0x02` | `SYNC`, `BACKFILL_ALL`, `READ_CURSOR`, `BLOB_GET`, and live `MESSAGE` |
| `reactions:write` | `0x04` | `REACT` |
| `files:upload` | `0x08` | `SEND_ATTACHMENT`, `BLOB_PUT`, `BLOB_CHUNK` |
| `commands:handle` | `0x10` | `COMMAND_REGISTER`, `BOT_RESPOND` |

Everything else gets `ERROR FORBIDDEN`. People get the same answer for the two bot-only packets.

## 2. Packets

| Packet | Direction | Body |
| :--- | :--- | :--- |
| `COMMAND_REGISTER` `0x3D` | to server | `u8 is_delete`, `name`, `short_text usage` (80), `short_text description` (128) |
| `COMMAND_INVOKE` `0x3E` | to server | `u64 channel_id`, `name`, `text16 args` (1024) |
| `CARD_ACTION` `0x3F` | to server | `u64 channel_id`, `u64 message_id`, `u8 action_index`, `u8 option_index` |
| `BOT_RESPOND` `0x40` | to server | `u64 interaction_id`, `u8 is_public`, `text16 text` |
| `COMMAND` `0x6C` | to client | `u64 command_id`, `u64 bot_id`, `u8 is_deleted`, `name`, `usage`, `description` |
| `EPHEMERAL` `0x6D` | to client | `u64 channel_id`, `u64 bot_id`, `u64 sent_at_ms`, `text16 text` |
| `BOT_EVENT` `0x6E` | to client | see below |
| `ADMIN_BOT` `0x6F` | to client | `u64 user_id`, `u32 scopes`, `u8 is_online`, `u8 is_revoked`, `u32 channels`, `u32 commands`, `u64 created_at_ms`, `name` |
| `ADMIN_WEBHOOK` `0x70` | to client | `u64 webhook_id`, `u64 bot_id`, `u64 channel_id`, `u64 created_at_ms`, `u64 last_used_ms`, `u32 delivered`, `u32 failed`, `short_text label` |
| `ADMIN_DELIVERY` `0x71` | to client | `u64 at_ms`, `u8 kind`, `u64 bot_id`, `u64 channel_id`, `short_text detail` |

Command names match `[a-z0-9_][a-z0-9_-]{0,31}`. After sign-in the server announces the commands of every bot the user can see.

New errors: `APP_OFFLINE` (25) when the bot is not connected, and `NO_SUCH_COMMAND` (26).

### `BOT_EVENT` and its signature

```
u8 kind (1 command, 2 card action)   u64 interaction_id   u64 user_id   u64 channel_id
u64 message_id (0 for a command)     u64 issued_at_ms
short_text name     short_text user_name     text16 value     u8 signature[32]
```

The signature is HMAC-SHA256 (libsodium) over `"clack-bot-event-v1"`, the bot's `u64` user id and every field before the signature. The key is HMAC-SHA256 of `"clack-bot-callback-v1"` under the session secret's hash, which the server stores and the bot can compute from its token. A receiver must check the signature, refuse events more than 15 minutes from its clock, and refuse an `interaction_id` it has seen.

An interaction id is random, belongs to one bot, and allows 5 answers in 15 minutes.

## 3. Cards on the wire

A card is not a new packet. It is part of the text of a normal `MESSAGE`:

```
<plain text>\n[clack-card:v1]<card JSON>
```

The server normalizes cards only for bot authors. Clients draw one only when the author has `is_bot`. For anyone else they show the plain text.

## 4. Admin operations (`PACKET_ADMIN`)

All need the `RBAC_MANAGE_APPS` permission (admins and owners).

| Operation | Value | Arguments | Result |
| :--- | :--- | :--- | :--- |
| `BOT_CREATE` | 25 | `text` name, `value` scopes | `text` token, `target` bot |
| `BOT_LIST` | 26 | `target` cursor | `ADMIN_BOT`..., `ADMIN_LIST_DONE` |
| `BOT_SCOPES` | 27 | `target` bot, `value` scopes | Disconnects the bot |
| `BOT_ROTATE` | 28 | `target` bot | `text` new token |
| `BOT_REVOKE` | 29 | `target` bot | |
| `BOT_CHANNEL` | 30 | `target` bot, `target2` channel, `value` 1 adds, 0 removes | |
| `WEBHOOK_CREATE` | 31 | `target` bot, `target2` channel, `text` label | `text` URL, `value` webhook |
| `WEBHOOK_LIST` | 32 | | `ADMIN_WEBHOOK`..., `ADMIN_LIST_DONE` |
| `WEBHOOK_REVOKE` | 33 | `target` webhook | |
| `DELIVERY_LIST` | 34 | | `ADMIN_DELIVERY`... newest first, `ADMIN_LIST_DONE` |

Tokens and webhook URLs appear only in those results. Both sides wipe them after use.

## 5. Storage

Server schema 17 adds `users.is_bot` and `users.bot_scopes`, and the `bot_commands` and `webhooks` tables. A webhook stores the hash of its secret. Interactions and delivery errors are kept in memory only.
