# Self-Hosting a Clack Workspace

One `clack_server` process is one workspace. It is a single binary with a SQLite database and two data directories. It needs no other services. This guide covers configuration, TLS, invites, backups, monitoring and the three shipped deployment recipes in [`deploy/`](../deploy).

The hub is **zero-knowledge**: messages, attachments, sender keys and profile secrets reach it already end-to-end encrypted. A full server compromise exposes metadata (who is in which channel, sizes, timestamps), never message content. TLS protects that metadata in transit.

---

## Deploy on a VPS in 5 minutes

You need a small Linux VPS (1 vCPU and 512 MB of RAM are enough; x86_64 or arm64) with root access, and a domain name. The installer downloads the newest [release](https://github.com/gnatal/Clack/releases), so it works from the first published release on.

1. **Point DNS at the server.** Create an `A` record for a name such as `chat.example.com` with the server's IPv4 address, and an `AAAA` record if it has IPv6.
2. **Open the ports**, here with `ufw`, and in your provider's firewall if it has one:

   ```sh
   ufw allow 7200/tcp    # chat
   ufw allow 7200/udp    # calls
   ufw allow 80/tcp      # Let's Encrypt
   ufw allow 443/tcp     # Caddy (Docker only)
   ```

3. **Install and start:**

   ```sh
   curl -fsSLO https://github.com/gnatal/Clack/releases/latest/download/install-vps.sh
   sudo bash install-vps.sh
   ```

   It asks for Docker + Caddy (recommended) or systemd + the prebuilt binary, then for the domain and the workspace name. It obtains the certificate, starts the server, turns on daily backups and waits for `/healthz`. `--help` lists options that answer the questions for scripts.
4. **Join.** The installer ends with a one-time `clack://invite/…` link. Paste it into the server field of the desktop app to create the first account.
5. **Upgrade** later. The server restarts, so clients drop for a few seconds and reconnect by themselves:

   ```sh
   cd /opt/clack && docker compose pull && docker compose up -d   # Docker
   sudo bash install-vps.sh                                       # systemd, or a new Compose file
   ```

   Running the installer again keeps the configuration and the data. It replaces the unit and Compose files (the previous ones stay as `*.bak`), so put your own changes in a systemd drop-in or in `docker-compose.override.yml`.

---

## 1. Quick start

| Recipe | Command | Notes |
| --- | --- | --- |
| Installer | see [above](#deploy-on-a-vps-in-5-minutes) | Sets up either of the next two, with TLS and backups. |
| Package | `apt install ./clack-server_<ver>_<arch>.deb` or `dnf install ./clack-server-<ver>-1.<arch>.rpm` | Static binary and units for any Debian or RPM system. Edit `/etc/clack/clack-server.toml`, then `systemctl enable --now clack-server clack-backup.timer`. Cannot be installed next to the desktop `clack` package, which already contains the server. |
| systemd | see [§8](#8-systemd) | Hardened unit, `DynamicUser`, state in `/var/lib/clack`. |
| Docker Compose | `cd deploy && cp .env.example .env && docker compose up -d` | Pulls `ghcr.io/gnatal/clack-server`. Add `--profile caddy` for an automatic Let's Encrypt certificate, or `-f docker-compose.yml -f docker-compose.build.yml` to build the image from the checkout. |
| By hand | `clack_server --config deploy/clack-server.toml.example` | Fine for a LAN or a test. |

On the **first start with an empty database** the server prints a one-time **bootstrap invite** to stdout (`journalctl -u clack-server` or `docker compose logs clack`). It is valid for one account and 7 days. Use it to create the first account. It is never printed again.

---

## 2. Configuration

Every setting can come from four places. Higher rows win:

1. command-line flags (`--port 7300`);
2. `CLACK_*` environment variables (`CLACK_PORT=7300`); an **empty** value counts as unset;
3. the TOML file given by `--config <file>` or `CLACK_CONFIG`;
4. built-in defaults.

`clack_server --help` lists every setting with its three spellings. [`deploy/clack-server.toml.example`](../deploy/clack-server.toml.example) documents all of them, and a unit test checks that it parses and stays invite-only.

The TOML reader is a deliberately strict subset:

- strings, integers, booleans and string arrays only;
- unknown sections or keys and duplicate keys are errors;
- the file is capped at 64 KiB and each line at 1024 bytes;
- error messages name the key and line, never the value.

**No secret ever goes in the file.** TLS keys are referenced by path, and passwords and tokens are never configured.

| Section | Keys |
| --- | --- |
| `[server]` | `bind` (default `::`, dual-stack), `port` (7200) |
| `[workspace]` | `name`, `registration` (`open` \| `invite_only` \| `closed`, default **invite_only**), `member_invites`, `handle_suffixes` |
| `[admin]` | `enabled`, `bind` (127.0.0.1), `port` (9200) |
| `[webhooks]` | `enabled` (false), `bind` (127.0.0.1), `port` (9300), `public_url` |
| `[sso]`, `[saml]`, `[scim]` | see [enterprise_self_hosting.md](enterprise_self_hosting.md#8-single-sign-on-openid-connect-or-saml-20) |
| `[tls]` | `cert`, `key` (both or neither) |
| `[storage]` | `db`, `blob_dir`, `segment_dir`, `max_segment_bytes` |
| `[limits]` | `user_byte_quota`, `rate_burst`, `rate_per_sec`, `register_burst`, `register_per_sec` |
| `[log]` | `level` (`debug` \| `info` \| `warn` \| `error`) |

### Live reload

`systemctl reload clack-server`, `docker compose kill -s HUP clack`, `kill -HUP <pid>` or, on Windows, `clack_server --config <file> --reload` re-reads every source. These settings change without dropping a connection:

- `registration`, `member_invites`, `handle_suffixes`;
- the TLS certificate and key;
- the rate limits and the log level.

A file with an error is rejected as a whole and the running settings stay. The bind address, ports, workspace name, storage paths and quota need a restart.

---

## 3. TLS 1.3

Set `[tls] cert` (PEM chain) and `key`. Every connection on the chat port must then use TLS 1.3, with no fallback. The Clack handshake with its pinned identity still runs inside it. The server notices when the certificate file changes (renewal) and reloads it, and SIGHUP does the same.

Clients connect with `tls://chat.example.com:7200` in the server field (or `--tls`). They verify the certificate against the system trust store and the host name. For a self-signed test hub use `--tls-ca ca.pem`.

**Getting a certificate:**

- **Caddy profile** (`docker compose --profile caddy up -d`): Caddy obtains and renews the certificate and only serves a small page on 80/443. Set `CLACK_DOMAIN`, `CLACK_TLS_CERT` and `CLACK_TLS_KEY` in `.env` (the paths are in `.env.example`). Caddy runs as the same unprivileged uid as `clack_server`, so the key stays mode 0600. The `clack` container restarts until the first certificate exists.
- **certbot**: point `cert`/`key` at `fullchain.pem`/`privkey.pem`. With the systemd unit, pass them in with `LoadCredential=` (see the unit file) and restart after renewal.
- **nginx `stream` / HAProxy TCP passthrough**: also fine. Clack is not HTTP, so do not use an HTTP reverse proxy. Terminating TLS at a proxy and forwarding plain TCP works, but then the server sees the proxy's address for rate limiting.

---

## 4. Invites and registration

| Mode | Who can create an account |
| --- | --- |
| `invite_only` (default) | Holders of a valid invite code. |
| `open` | Anyone who can reach the port (rate-limited). Avoid on the public internet. |
| `closed` | Nobody; existing accounts still sign in. |

Operator commands run against the same database. They are safe while the server runs:

```sh
clack_server --config /etc/clack/clack-server.toml --create-invite --expires 7d --max-uses 1
clack_server --config … --list-invites            # never shows codes
clack_server --config … --revoke-invite ABCD-EFGH-…
clack_server --config … --reset-code alice        # one-time password reset (1 hour)
```

`--expires` takes `30m`, `24h`, `7d` or `never`. `--max-uses` takes `1..100000` or `unlimited`. The code is shown **once**, because the database keeps only a keyed hash, together with a link in the form `clack://invite/<host>:7200/<CODE>`. Fill in your public host name and share it. Pasting the link into the app's server field fills in everything.

With `member_invites = true`, members can make links in the app (*Settings → Account → Copy a new invite link*, 7 days, 10 uses). Each member sees and revokes only their own. Redemption is atomic with account creation, so an invite can never be spent more often than allowed.

---

## 5. Backups

```sh
clack_server --config … --backup /srv/backups/clack-2026-12-09
clack_server --verify-backup /srv/backups/clack-2026-12-09
```

`--backup` writes a consistent copy while the server runs:

- the database, through the SQLite online-backup API;
- every attachment blob, checked against its SHA-256 name;
- the message segment logs;
- a `MANIFEST` of SHA-256 hashes and sizes.

The target must be a new or empty directory. Files are created exclusively without following symlinks and are fsync'd, and the backup is verified before the command reports success. `--verify-backup` re-hashes everything and runs SQLite's integrity check, so restore drills and off-site copies can be checked anywhere. To restore, stop the server and copy the database and the two directories back to the configured paths.

### Daily backups

`deploy/clack-backup.timer` runs `clack-backup.service` every night at about 03:30: it takes a backup, verifies it, and only then deletes the oldest ones beyond the newest 14. The installer and the server packages include it.

```sh
systemctl enable --now clack-backup.timer
systemctl start clack-backup && journalctl -u clack-backup    # try it now
echo CLACK_BACKUP_KEEP=30 > /etc/default/clack-backup          # keep 30 instead
```

With systemd the backups are in `/var/lib/clack-backups`. With Docker they are in the `clack_clack_backups` volume; take one by hand with `docker compose exec -T clack clack-backup`, and set `CLACK_BACKUP_KEEP` in `.env`. Copy them to another machine as well: a backup on the same disk is lost with the disk.

Backups contain only what the server holds, and that is ciphertext. Users' identity keys live on their devices and in their OS keychains.

---

## 6. Monitoring

With `[admin] enabled = true`, a small plain-HTTP listener (default `127.0.0.1:9200`) serves two endpoints:

- `GET /healthz`: `200` with a small JSON status when the database and segment log are healthy, otherwise `503`;
- `GET /metrics`: Prometheus text format, including `clack_up`, `clack_connections_active`, `clack_users_online`, `clack_users_total`, `clack_messages_total`, `clack_blob_bytes`, `clack_tls_enabled`, `clack_registrations_total`, `clack_invites_redeemed_total`, `clack_auth_refusals_total`, `clack_tls_handshake_failures_total`, `clack_config_reloads_total` and a `clack_fanout_latency_seconds` histogram.

The monitoring endpoints accept only `GET` with a small request (anything else gets 405 or 431), and the listener has a short timeout. With `[scim] token_hash` set it also serves SCIM 2.0 under `/scim/v2/` (bearer token required; see [enterprise_self_hosting.md](enterprise_self_hosting.md)). It exposes no secrets or user names, but keep it on loopback or a private network anyway. In Docker it stays on the container's loopback, which is where the image's `HEALTHCHECK` calls it. Set `CLACK_ADMIN_BIND` to a private address to let Prometheus scrape it.

---

## 7. Networking

- **IPv6:** the default bind `::` is dual-stack (IPv4-mapped addresses are accepted). It falls back to `0.0.0.0` on hosts without IPv6. Clients write IPv6 literals in brackets: `[2001:db8::5]:7200`.
- **Ports:** 7200/tcp for chat and data, and 7200/udp for the call relay (it uses the TCP port number when free, otherwise an OS-chosen port that clients learn in-band).
- **Calls over IPv6:** the relay answers on IPv4 and IPv6, so calls work on an IPv6-only host, and a caller on one can talk to a callee on the other. Direct (peer-to-peer) media works over both too, using the address each caller connects to the server from. A call that cannot be direct goes through the relay.

### Incoming webhooks

Off by default. When on, `POST /hooks/<secret>` lets other services post through a bot; admins create the URLs in the app ([`bots.md`](bots.md)). It is a separate plain-HTTP listener, so put an HTTPS proxy in front of it and keep it off the public network:

```toml
[webhooks]
enabled = true
public_url = "https://chat.example.com"   # what the URLs shown to admins start with
```

- **Docker with the Caddy profile:** set `CLACK_WEBHOOKS_ENABLED=true` and `CLACK_WEBHOOKS_PUBLIC_URL=https://<CLACK_DOMAIN>` in `.env`. The supplied Caddyfile already forwards `/hooks/*`.
- **Caddy or nginx on the host:** forward only `/hooks/*` to `127.0.0.1:9300`.
- **Logs:** the secret is part of the path. Turn off access logging for `/hooks/`, or treat those logs as secrets. `clack_server` never logs it.
- **Limits:** requests are capped at 32 KiB and time out quickly, and each bot's rate limit applies.

These settings need a restart. Without `public_url` the app shows `http://127.0.0.1:9300/...`, which works only on the server itself.

### Federation: channels shared with another hub (Parts 16 and 20)

Two operators can share up to 8 channels between their hubs. Messages stay end-to-end encrypted. The hubs only relay signed envelopes; see [`protocol_v15.md`](protocol_v15.md) §7 and [`protocol_v18.md`](protocol_v18.md) §1.

1. Each operator starts their server once and copies the `hub identity key (for federation peers): <64 hex>` line from the log. This key is public.
2. The operators exchange keys over a channel they already trust, and compare them by voice or in person.
3. Each operator adds the other to `[federation]`:

   ```toml
   [federation]
   label = "acme"   # how the other hub names us; remote people show as "name@acme"
   # label,host,port,identity-hex,chan1|chan2|...[,tls]  (up to 4 peers, separated by ";")
   peers = "globex,chat.globex.example,7200,<globex's key>,shared-eng|shared-ops,tls"
   ```

   - **Host and port:** an IPv4 or IPv6 address, or a DNS name. Leave both empty to wait for the other hub to dial: `"acme,,,<acme's key>,shared-eng|shared-ops"`. Both hubs may fill them in; if they dial each other at the same time, they keep one link. The pinned key, not DNS, decides who the peer is, so a wrong DNS answer can break the link but cannot take it over.
   - **Channels:** list the same channels on both hubs, with the same one first, or the link is refused or keeps dropping.
   - **`tls`:** dial over TLS 1.3. Add it exactly when the other hub runs TLS (`[tls]` cert and key), because a hub with TLS expects it on every connection. The other hub's certificate must be valid for the host you wrote and trusted by this machine's system roots.

   Restart to apply: SIGHUP does not reload this section.
4. The listed channels appear on both hubs, marked shared; a hub creates any channel it does not have yet as a public one. Members join from the channel browser.

If a peer presents a different key, the hub refuses the link and logs it. The link is retried every 3 s.

Posts, thread replies, edits, deletes, reactions, file posts, documents (canvases, lists, the bookmarks bar) and key rotations cross the link. Limits:
- a file post crosses, but the file stays on the hub it was uploaded to, so people on the other hub cannot download it;
- nothing is queued: what is posted while the link is down never reaches the other hub;
- calls, huddles, pins, typing and read receipts stay on each hub;
- guests never see remote people unless they share the channel with them;
- remote people cannot be added to group DMs or sign in.

---

## 8. systemd

```sh
install -Dm755 clack_server /usr/local/bin/clack_server    # from clack-server-<ver>-linux-<arch>.tar.gz
install -Dm644 deploy/clack-server.toml.example /etc/clack/clack-server.toml
install -Dm644 deploy/clack-server.service /etc/systemd/system/clack-server.service
systemctl daemon-reload && systemctl enable --now clack-server
journalctl -u clack-server | grep -A2 -i invite    # bootstrap invite
```

The unit runs as a `DynamicUser` with these restrictions:

- `ProtectSystem=strict`, `ProtectHome`, `PrivateTmp`, `PrivateDevices` and `NoNewPrivileges`;
- an empty capability set and a `@system-service` syscall filter;
- `MemoryDenyWriteExecute` and `RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX`;
- `UMask=0077`.

Its only writable path is `/var/lib/clack`. `ExecReload` sends SIGHUP.

---

## 9. Building the server

| Target | Command |
| --- | --- |
| Server only, any Unix (no SDL) | `cmake -B build/server -DCLACK_SERVER_ONLY=ON -DCMAKE_BUILD_TYPE=Release && cmake --build build/server` |
| Docker image (Alpine) | `docker build -f deploy/Dockerfile -t clack-server .` (uses the `linux-server` preset and runs the server tests) |
| Static musl binary | `cmake --preset linux-musl-static && cmake --build --preset linux-musl-static` on Alpine |
| macOS release (arm64) | `cmake --preset release-macos && cmake --build --preset release-macos` |

The static musl preset builds on stock Alpine after `sh tools/ci/install-deps-alpine-static.sh`. The result (about 7 MB, stripped) has no shared-library dependencies and runs on any Linux of the same architecture; `tools/package/server.sh` turns it into the release tarball, `.deb` and `.rpm`. The server does not use FFmpeg: it re-encodes avatars with libpng, and accepts only PNG uploads, which is what every Clack client sends.

A static binary finds the system's CA certificates in `/etc/ssl`. Only federation links with `tls` need them. Where the distribution keeps them elsewhere, set `SSL_CERT_FILE` in a drop-in.

---

## 10. Hardening checklist

- [ ] `registration = "invite_only"` (or `closed`) and the bootstrap invite used or revoked.
- [ ] TLS configured, and clients use `tls://`.
- [ ] Admin listener on loopback or a private network.
- [ ] `/var/lib/clack` mode 0700, and the TLS key readable only by the server.
- [ ] `clack-backup.timer` enabled, and copies kept (and checked with `--verify-backup`) on another machine.
- [ ] Firewall allows only 7200/tcp, 7200/udp (and 80/443 for Caddy).
