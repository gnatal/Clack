# Diagrams

One idea per diagram. Each one is a plain SVG file: edit it directly.

Colours mean the same thing in every diagram: blue is a person's device, green is the hub, purple is
something stored, a key, or end-to-end encrypted, orange is the network, red is a refusal, and grey is a note.

The GitHub Pages site shows every diagram as a PNG in `docs/assets/diagrams/`, rendered at twice its size
and reduced to 256 colours. After changing a diagram, export its PNG again (macOS, with Chrome and ImageMagick):

```sh
cd documentation/diagrams
name=e2ee-keys  # the diagram you changed
size=$(sed -n 's/.*<svg[^>]* width="\([0-9]*\)" height="\([0-9]*\)".*/\1,\2/p' "$name.svg" | head -1)
png="$PWD/../../docs/assets/diagrams/$name.png"
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless=new --disable-gpu --hide-scrollbars \
  --force-device-scale-factor=2 --window-size="$size" --screenshot="$png" "file://$PWD/$name.svg"
magick "$png" -strip +dither -colors 256 -define png:compression-level=9 "PNG8:$png"
```

A new diagram also needs a tile in the `#architecture` section of `docs/index.html`.

## Overview

- [architecture.svg](architecture.svg): the client's threads, the hub's single loop, and how they talk.
- [stack.svg](stack.svg): the libraries and tools Clack is built with.
- [database.svg](database.svg): the hub's SQLite tables.
- [message.svg](message.svg): one end-to-end encrypted message, from handshake to fan-out.

## Protocol

- [protocol-layers.svg](protocol-layers.svg): one packet on the wire, and who can read each layer.
- [protocol-connection.svg](protocol-connection.svg): from a TCP connection to live messages.
- [protocol-versions.svg](protocol-versions.svg): how the protocol grew, v1 to v19.
- [protocol-files.svg](protocol-files.svg): sending and fetching an encrypted file.
- [protocol-calls.svg](protocol-calls.svg): calls and huddles, signalling and media.
- [protocol-federation.svg](protocol-federation.svg): channels shared between two hubs.

## End-to-end encryption

- [e2ee-keys.svg](e2ee-keys.svg): every key and what it protects.
- [e2ee-sender-keys.svg](e2ee-sender-keys.svg): Sender Key chains, joins and departures.

## People and channels

- [auth-sign-in.svg](auth-sign-in.svg): signing in with a token, a password or SSO.
- [workspace-invites.svg](workspace-invites.svg): invite codes, links and sign-up modes.
- [channel-kinds.svg](channel-kinds.svg): public, private, DM, group DM, shared and archived channels.
- [channel-create.svg](channel-create.svg): creating a channel.
- [channel-add-people.svg](channel-add-people.svg): invites, joins from the browser, and guest links.
- [notifications.svg](notifications.svg): how a device decides to notify.

## Administration

- [admin-surfaces.svg](admin-surfaces.svg): the Admin Console, the admin HTTP listener, the config file and the command line.
- [admin-console.svg](admin-console.svg): the Admin Console's eight tabs and their requests.
- [admin-roles.svg](admin-roles.svg): what each role may do.
- [admin-moderation.svg](admin-moderation.svg): reports and the five moderation actions.
- [admin-audit-log.svg](admin-audit-log.svg): the hash-chained audit log.
- [admin-retention.svg](admin-retention.svg): retention rules and cleanup runs.

## Storage, backup and export

- [storage-segment-log.svg](storage-segment-log.svg): the hub's append-only message store.
- [storage-client.svg](storage-client.svg): the device's encrypted local cache and keychain.
- [backup-server.svg](backup-server.svg): `clack_server --backup`, verifying and restoring.
- [backup-keys.svg](backup-keys.svg): your identity on a new device, by recovery key or device linking.
- [backup-export.svg](backup-export.svg): the Slack-shaped workspace export.
