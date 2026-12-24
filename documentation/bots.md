# Bots, Slash Commands, Cards and Webhooks

How automation works in Clack: what an administrator sets up, what a bot can do, and what stays private. The bots that ship with Clack and the SDK are in [`tools/bots/`](../tools/bots/README.md). The packets are in [`protocol_v20.md`](protocol_v20.md).

## 1. What is encrypted and what is not

Messages between people are end-to-end encrypted. **What a bot posts is not**, and neither is what people send it with a slash command, button or menu: the server can read all of that. The app says so where it matters:

- a `BOT` badge marks every bot in the feed and the member list;
- the channel header reads "encrypted, except apps" when a bot is a member;
- the command popup says that the app and the server can read a command.

A bot never receives encrypted messages, even with *Read messages*. Bots that hold their own end-to-end keys are not built yet. Bot messages are not relayed to federated servers.

## 2. Bots

Admins and owners manage bots in **Admin Console → Apps & Integrations**. Every change is written to the audit log.

| Permission | Lets a bot |
| :--- | :--- |
| Post messages (`messages:write`) | Post, answer publicly, and own incoming webhooks |
| Read messages (`messages:read`) | Receive and page through unencrypted messages |
| Commands & buttons (`commands:handle`) | Register commands, receive presses and answer them |
| React (`reactions:write`) | Add reactions |
| Upload files (`files:upload`) | Send attachments |

- A bot is only in the channels an admin added it to. It cannot join, invite, call or use any admin operation.
- The token is shown once, through the clipboard. The server keeps a hash. **New token** stops the old one and disconnects the bot.
- **Revoke** disables the bot for good and deletes its commands and webhooks. Its name stays taken.
- Each bot has its own rate limit, with the same values as a person's. Its webhooks count against it.
- Posting restrictions and information barriers apply to bots too.

## 3. Slash commands

A bot registers up to 32 commands (256 per server) with a usage hint and a description. Names use `a-z`, `0-9`, `-` and `_`, and belong to the first bot that registers them.

Typing `/` lists the commands of bots in that channel, plus the built-in `/remind`. <kbd>↑</kbd> <kbd>↓</kbd> choose, <kbd>Tab</kbd> or <kbd>Enter</kbd> completes, <kbd>Esc</kbd> closes. Text that starts with `/` but matches no command is sent as a normal message, so `/usr/bin` still works. `/remind` runs on your device and is never sent.

A bot can answer in two ways:

- **only to the caller:** shown above the composer as "Only visible to you" until dismissed, and never stored;
- **in the channel:** a normal message, which needs *Post messages*.

A command or press can be answered for 15 minutes, up to 5 times.

## 4. Cards

A card is a message with a title, text, fields and controls. It is JSON:

```json
{
  "status": "warning",
  "title": "Deploy to production?",
  "url": "https://ci.example.com/builds/812",
  "text": "Build **812** passed.",
  "fields": [{"name": "Branch", "value": "main"}],
  "actions": [
    {"type": "button", "id": "confirm", "label": "Deploy", "value": "812"},
    {"type": "select", "id": "region", "label": "Region", "options": [{"label": "Europe", "value": "eu"}]},
    {"type": "link", "label": "Build log", "url": "https://ci.example.com/builds/812/log"}
  ]
}
```

| Part | Limit |
| :--- | :--- |
| Whole card | 6144 bytes, no nesting beyond the above |
| `status` | `neutral`, `info`, `success`, `warning` or `danger`: the color of the bar |
| `title`, `text`, `url` | 160, 2000 and 500 bytes; `http(s)` only |
| `fields` | 10, with 60-byte names and 200-byte values |
| `actions` | 5, with 32-byte ids, 48-byte labels and 128-byte values |
| `options` | 10 per menu |

Every message with a card also carries plain text, used in notifications, search and older apps. A posted card cannot be changed.

**Security of cards**

- The server parses and rewrites each card, and clients parse it again. Anything outside the limits is refused.
- Clients draw a card only when its author is a bot, so a person cannot fake one.
- A press sends only "action 2, option 0 of message 512". The server reads the id and value from the stored card, so a client cannot invent them.
- The event sent to the bot is signed with a key derived from its token. `libclack_client` checks the signature, refuses events more than 15 minutes old and refuses repeats.
- Links open in the browser after the same checks as links in messages.

## 5. Incoming webhooks

A webhook lets another service post in one channel as one bot. The server must enable them ([self-hosting guide](self_hosting.md#incoming-webhooks)). To create one, select a bot, type the channel and choose **Create webhook URL**. The URL goes to the clipboard once, and the server keeps only a hash of its secret. **Anyone with the URL can post**, so treat it like a password.

```sh
curl -X POST -H 'Content-Type: application/json' \
  -d '{"text":"Backup finished","card":{"status":"success","title":"Backup finished"}}' \
  https://chat.example.com/hooks/<secret>
```

The body is JSON of at most 32 KiB, including the request headers. It takes `text`, a Clack `card`, or Slack's `attachments` and `blocks`:

- headers, sections, fields, buttons, static menus and attachment colors become a card;
- Slack links and `&amp;`-style escapes are converted;
- `username`, `icon_emoji`, images and other block types are ignored. The bot's own name is always shown.

| Status | Body | Meaning |
| :--- | :--- | :--- |
| 200 | `ok` | Posted |
| 400 | `invalid_payload` | Not valid JSON, or a card outside the limits |
| 403 | `action_prohibited` | The bot may not post in that channel |
| 404 | `no_service`, `channel_not_found` | Unknown or revoked URL, or deleted channel |
| 410 | `channel_is_archived` | |
| 413 | `payload_too_large` | |
| 429 | `rate_limited` | |

## 6. When something does not arrive

**Recent delivery errors** in the same tab lists the last 64 failed webhooks, commands, presses and bot answers since the server started. Each webhook also shows how many posts were delivered and failed. "That app is offline" means that the bot program is not connected.

## 7. Not built yet

- Bots with their own end-to-end keys.
- Outgoing HTTP event subscriptions: a bot connects to the server, and the server never calls out.
- Editing or updating a posted card.
