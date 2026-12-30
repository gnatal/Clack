# Enterprise Self-Hosting (Part 21)

This guide covers the administration features added in Part 21: roles, the in-app Admin Console, moderation, retention, export, the audit log, single sign-on, SCIM provisioning, information barriers and compliance mode. The basics of running a hub are covered in [self_hosting.md](self_hosting.md). The wire format is in [protocol_v19.md](protocol_v19.md).

## 1. Roles and the first owner

Every workspace has at least one **Owner**. On a new hub, the first local, non-guest account becomes the owner. On a hub upgraded from an earlier version, the oldest such account does. The audit log records the choice as `owner_bootstrap`.

If you provision users through SCIM, create your own account first. Otherwise the first provisioned person becomes the owner.

| Role | Can do |
| :--- | :--- |
| Owner | Everything, including granting or removing Owner, whole-workspace export and information barriers. The last owner cannot be demoted. |
| Admin | Users (deactivate, reactivate, reset codes, sign everyone out, quotas), member/admin roles, channels, emotes, retention and GC, the moderation queue, the audit log, storage, one person's export. **Never** acts on an owner. |
| Member | No admin operations. A member named a *channel manager* may post in that channel when it is restricted, and may change its posting policy. |
| Guest | No admin operations (Part 16 guests). |

Roles can also be changed from the command line while the hub is stopped or running. The hub reads the actor's role from its database on every admin request.

```sh
clack_server --config /etc/clack/clack-server.toml --set-role alice --role owner
```

## 2. The Admin Console

Owners and admins see **Admin Console** at the bottom of the sidebar. It has these tabs:

- **Users:** search, role, deactivate/reactivate, one-time password reset code (copied to the clipboard, never shown twice), sign out every device, per-user quota, export one person's data.
- **Channels:** every public, private and archived channel. Here admins set the posting policy (Everyone / Managers only / Managers only with threads open), add or remove managers, archive or delete a channel, and set its retention.
- **Invites:** create invite links. Sign-up mode stays in the config file (see Deferred).
- **Emotes:** rename or delete custom emotes, and choose who may add them.
- **Storage:** database, segment and blob sizes, the default quota, the workspace retention rule, "Run cleanup now", and "Export workspace" (owners only).
- **Moderation:** reported messages. Each report can be dismissed, or the admin can delete the message, warn the author, remove the author from the channel, or deactivate the author.
- **Audit:** the newest audit entries, with "Older" to page back.
- **Compliance:** the current compliance mode and information barriers.

Every request the hub refuses is written to the audit log as `authorization_denied`.

## 3. Deactivating someone

Deactivation (Users tab, or *Deactivate* from the moderation queue) takes effect immediately:

1. Every session token of that person is deleted and every connection closed, on every device.
2. They are removed from every channel. Remaining members see them leave, and the channel's member epoch moves forward, so every client rotates its Sender Key: the person cannot read anything sent afterwards.
3. Sign-in is refused with "A workspace admin deactivated this account."

Reactivating restores sign-in and #general. The person must be re-invited to other channels.

## 4. Reported messages

Any member can report a message from its context menu. Channels are end-to-end encrypted, so the hub cannot read the message. The reporter's client decrypts it and seals a copy to the public keys of every owner and admin. Only those people can open the copy in the moderation queue. A message removed by an admin is deleted on every member's device and dropped from exports, unless the workspace is under legal hold.

Warning the author sends a moderation notice with the admin's optional note. If the author is offline, the hub queues the warning and delivers it on their next sign-in. The client shows a dismissible warning banner above the workspace (with a link to jump to the reported message when available), sends a desktop notification if the window is unfocused, and keeps undismissed warnings in the local encrypted database across restarts until dismissed.

## 5. Retention and storage cleanup

Admins set a workspace rule (keep forever, or N days) and optional per-channel overrides (follow the workspace rule, N days, or never expire). The hub runs cleanup every 6 hours, and "Run cleanup now" runs it immediately. A run does three things:

1. **Expired messages:** segments whose records are all expired are deleted. Segments with both old and new records are rewritten with only the survivors (atomic rename, CRC-checked on the next start).
2. **Attachment references:** a channel's attachment references that no surviving message mentions are removed.
3. **Orphaned blobs:** blobs that nothing references (no message in any channel, emote, avatar or scheduled message) are deleted. Blobs uploaded within the last 24 hours are kept so that an upload in progress is never lost.

Freed bytes are credited back to their owners' quotas. Under legal hold, cleanup never runs.

## 6. Export

An export is a Slack-compatible ZIP: `users.json`, `channels.json`, `groups.json`, `dms.json`, `mpims.json`, and one `<channel>/<YYYY-MM-DD>.json` per channel per day. Each message also has a `clack` object with the raw encrypted record, because the hub cannot decrypt E2EE messages. `manifest.json` lists every file with its size, message count and SHA-256.

- **From the Admin Console:** *Storage → Export workspace* (owners), or *Users → Export* for one person (admins). The archive is written to `[storage] export_dir` (default `<db>-exports/`) under a generated name. Remote file names are never used.
- **From the command line, with the hub stopped.** Opening the segment log trims the files a running hub writes to, so use the Admin Console on a live hub:

```sh
clack_server --config clack-server.toml --export /backup/workspace.zip
clack_server --config clack-server.toml --export /backup/dana.zip --export-user dana
clack_export --db /var/lib/clack/clack-server.db --seg-dir /var/lib/clack/segments out.zip
clack_export --verify out.zip   # or: clack_server --verify-export out.zip
```

Verification reads the whole archive. It checks every CRC, every local header against the central directory, every file against its manifest hash, and the message counts. Archives use the stored method only (no compression) and are capped at 4 GiB.

## 7. The audit log and SIEM

Every admin action, every refusal, SSO sign-in and SCIM change, exports and retention runs are recorded in `audit_logs`. Each entry is hash-chained to the previous one (SHA-256), and the newest entry is anchored in `hub_meta`. Editing, inserting or deleting an entry, or cutting entries off the end, breaks the chain. The table also refuses `UPDATE` and `DELETE` through SQLite triggers. Details are short operator-readable text and never contain codes, tokens or message content.

```sh
clack_server --config clack-server.toml --verify-audit
clack_server --config clack-server.toml --audit-jsonl /var/log/clack/audit.jsonl   # or "-" for stdout
```

The JSON Lines output (`id, at_ms, actor_id, action, target, target_id, detail, prev_hash, hash`) can be ingested directly by Splunk, Elastic or Loki. Ship it periodically and keep the last `hash` you shipped: a later export must continue from it.

## 8. Single sign-on (OpenID Connect or SAML 2.0)

```toml
[sso]
enabled = true
issuer = "https://idp.example.com"           # must equal the token's "iss" exactly
client_id = "clack"
authorize_url = "https://idp.example.com/oauth2/v1/authorize"
token_url = "https://idp.example.com/oauth2/v1/token"
jwks_file = "/etc/clack/idp-jwks.json"       # the provider's JWKS, saved by you
allowed_domains = "example.com"              # optional; requires a verified email
auto_provision = true                        # first sign-in creates the account
disable_passwords = false                    # true: SSO only
```

Register Clack with the provider as a **native / public client** using **PKCE**, with the redirect URI `http://127.0.0.1/callback` (loopback, any port, per RFC 8252). Clack never needs a client secret.

The hub never fetches keys over the network, which closes SSRF and DNS-rebinding risks. Save the provider's JWKS document to `jwks_file`, and refresh it when the provider rotates keys (a cron job with `curl` is enough).

Accepted algorithms are RS256 (RSA ≥ 2048 bits), ES256 (P-256) and EdDSA (Ed25519). `none` and HMAC tokens are always refused. Accounts are bound to the provider's `(issuer, sub)` pair, so a person renamed at the provider keeps their Clack account.

### Signing in from the desktop client

On the welcome screen, people choose **Use single sign-on**, type the server and their user name, and press **Continue in browser**. Clack opens the provider's page in the system browser and finishes on its own when the person has signed in there. After that, a normal session token keeps them signed in.

- **User name.** With `auto_provision`, the first sign-in creates the account under the name the person typed. Later sign-ins, and accounts made through SCIM, must use the name the account already has. Otherwise the hub refuses, and Clack says that the account has another user name.
- **SSO only.** With `disable_passwords = true`, a password sign-in is refused and Clack switches to the single sign-on form. Try one SSO sign-in before you turn this on.
- **Hub version.** The client learns the provider's addresses from the hub when it asks to sign in. A hub from before this feature does not send them, so Clack says that the server does not offer single sign-on.
- **What the provider must accept.** A public client without a secret, the scopes `openid email profile`, `S256` code challenges and an `http://127.0.0.1` redirect on any port. The ID token must be at most 4096 bytes, so avoid adding long group lists to it.

What the client does, step by step:

1. It connects to the hub and checks the hub's pinned identity key. It then sends a sign-in request without a real token. The hub refuses it, but first sends the provider's addresses and client id.
2. It listens on a random port of `127.0.0.1` and opens the authorize URL with a fresh `state`, `nonce` and PKCE challenge.
3. It accepts only a callback with the right `state`, for at most 5 minutes. Other requests get a 404 and do not end the sign-in.
4. It exchanges the code for an ID token directly at `token_url`, over `https` with the system's trusted certificates (`http` only for loopback addresses). Private network addresses are allowed, because many identity providers are internal.
5. It sends the ID token and the nonce to the hub, which does all the checks above.

The client does not check the ID token's signature: the hub is what decides. Codes, tokens and the PKCE verifier are never written to disk or logged.

### SAML 2.0

When the identity provider speaks SAML and not OpenID Connect, the hub can be the SAML service provider itself. People sign in the same way (**Use single sign-on**, then **Continue in browser**), and clients that already support single sign-on need no update.

```toml
[sso]
enabled = true
protocol = "saml"
issuer = "https://idp.example.com/entity"        # the provider's entity ID, exactly
client_id = "https://chat.example.com/saml"      # this hub's own entity ID: any URL you choose
allowed_domains = "example.com"                  # optional, see below
auto_provision = true
disable_passwords = false

[saml]
idp_url = "https://idp.example.com/saml/sso"     # the provider's HTTP-Redirect sign-in URL
certificate_file = "/etc/clack/idp-saml.pem"     # the provider's signing certificate(s), PEM
public_url = "https://chat.example.com"          # where browsers reach this hub over HTTPS
bind = "127.0.0.1"                               # default
port = 9400                                      # default
```

`authorize_url`, `token_url` and `jwks_file` are not used with SAML.

**1. Forward `/saml/*` to the hub.** The SAML port speaks plain HTTP and serves nothing but sign-in, so put your TLS proxy in front of it and forward only that path:

```
chat.example.com {
    handle /saml/* {
        reverse_proxy 127.0.0.1:9400
    }
}
```

The Caddyfile for Docker Compose already does this. There, also set `CLACK_SAML_BIND=0.0.0.0` so that the Caddy container reaches the port, and mount the certificate file. Limit the request rate of `/saml/login` in the proxy if the hub is on the open internet: the hub remembers at most 512 sign-ins in progress and drops the oldest first.

**2. Register the hub with the provider.** Import `https://chat.example.com/saml/metadata`, or type:

| Setting | Value |
| :--- | :--- |
| Entity ID / Audience | the `client_id` above |
| ACS / Reply URL (HTTP-POST) | `https://chat.example.com/saml/acs` |
| Name ID format | **persistent**, or another value that never changes for a person. `transient` is refused. |
| Signature | sign the assertion, the response or both, with SHA-256 or stronger |
| Assertion encryption | off |
| Signed requests | not required: the hub does not sign its requests |
| Attribute `email` | needed only with `allowed_domains` |

**3. Save the provider's signing certificate** to `certificate_file`. The hub reads the file again when it changes. When the provider rotates its key, put the old and the new certificate in the file (up to 8) until the change is done.

If a sign-in is refused, the hub's log gives the reason, for example `saml: sign-in refused: the assertion was issued for another service (Audience)`.

What to know:

- **The Name ID is the account.** Changing its format at the provider later gives everyone a new identity. With SCIM, `externalId` (or `userName` when there is none) must equal the Name ID.
- **Email.** SAML cannot say whether an address was verified, so `allowed_domains` trusts the address that the provider sends. Do not let people edit that attribute themselves. The hub reads the attributes `email`, `mail`, `emailAddress` and their usual `urn:oid` and `schemas.xmlsoap.org` names, or the Name ID when its format is `emailAddress`.
- **Certificates are pinned.** Only the keys in your file count. The expiry date and the issuer of a certificate are not checked, and a certificate inside the message is ignored.
- **Not supported:** sign-in started at the provider's portal, single logout, encrypted assertions, signed requests, and SHA-1 signatures.
- **Restart.** Except for the certificate file, these settings need a restart.

What the hub does, step by step:

1. `/saml/login` takes the client's normal PKCE request. The only accepted redirect is `http://127.0.0.1:<port>/callback`. The hub remembers the sign-in for 5 minutes and sends the browser to the provider with a new request ID.
2. `/saml/acs` receives the provider's answer. It must belong to a remembered request, and each request is answered once, so a stolen answer cannot be replayed.
3. The XML must be plain UTF-8, at most 64 KiB, without comments, CDATA, processing instructions or a DOCTYPE. libxml2 parses it with network access off.
4. Every signature must sit directly on the response or on its only assertion, refer to that element, and verify with a configured key (RSA of 2048 bits or more, or ECDSA P-256, over exclusive canonical XML). At least one is required.
5. Issuer, audience, recipient, destination, request ID, status and validity times must all match, with 60 seconds of tolerance for clocks.
6. The browser takes a one-time code back to Clack. Clack exchanges it with its PKCE verifier at `/saml/token` for a one-time ticket, and signs in with that ticket and its nonce. Both expire after 60 seconds.

This was tested against Keycloak 26 up to the ticket, and end to end (client, hub and a simulated provider) in `tests/integration/test_sso_sign_in.c`. It has not been tested with Okta, Entra ID, Google or AD FS.

The hub needs libxml2 and OpenSSL for this. A build without them refuses to start with `protocol = "saml"`.

## 9. SCIM 2.0 provisioning

SCIM is served on the `[admin]` HTTP listener. It is loopback by default, so put it behind your TLS reverse proxy when the identity provider is not on the same host.

```sh
clack_server --scim-token
# prints a token (give it to the IdP once) and the line to put in the config:
#   [scim]
#   token_hash = "<64 hex digits>"
```

The hub stores only the hash. Endpoints:

| Method | Path | |
| :--- | :--- | :--- |
| GET | `/scim/v2/ServiceProviderConfig` | capabilities |
| GET | `/scim/v2/Users?filter=userName eq "x"&startIndex=&count=` | at most 50 per page |
| GET | `/scim/v2/Users/<id>` | |
| POST | `/scim/v2/Users` | `userName` (the handle is its part before `@`, lower-cased), `externalId` (bound for SSO), `active` |
| PUT / PATCH | `/scim/v2/Users/<id>` | `active: false` deactivates (section 3), `true` reactivates |
| DELETE | `/scim/v2/Users/<id>` | deactivates (messages are kept) |

Owners are never changed by provisioning (403). Bad tokens are answered with 401 and audited, at most once a minute. Requests are capped at 8 KiB.

## 10. Information barriers

An owner can separate two user groups (Part 14 groups). People on opposite sides cannot start DMs or group DMs, join each other's private conversations, or invite each other. The hub refuses with `PROTO_ERR_INFO_BARRIER` ("an information barrier prevents this"). Named channels that both groups already share stay as they are, so audit them when you set a barrier.

## 11. Compliance mode: legal hold and key escrow

```toml
[compliance]
legal_hold = true    # eDiscovery: nothing expires, removed messages stay in exports
ekm = false          # announce organization-held key escrow
```

Either flag is part of the hub's signed workspace policy. The hub signs the flags with its identity key, and clients verify the signature against the key they pinned on first connection. Whenever the flags are non-zero, or a policy fails verification, every channel header shows a permanent shield badge ("Legal hold", "Org key escrow" or "Unverified policy"). The badge cannot be hidden, so people always know when their organization can recover their messages.

## 12. Hardening checklist

- Keep `[admin]` bound to `127.0.0.1`. Expose `/scim/v2` only through a TLS proxy that restricts source addresses to your identity provider.
- With SAML, forward only `/saml/*` to the SAML port, over HTTPS.
- Ship `--audit-jsonl` off the host, and alert on `authorization_denied` bursts.
- Run `--verify-audit` and `--verify-export` from monitoring.
- Have at least two owners, so losing one account never locks the workspace.

## Deferred

- **SAML extras:** single logout, sign-in started at the provider, encrypted assertions and signed requests.
- **SCIM Groups** (mapping IdP groups to Clack user groups) and **SMTP invite emails / sign-up domain allowlists.** Invites are links, and sign-up mode is set in the config file.
- **Org-held key escrow (EKM).** The flag is announced and badged, but clients do not yet escrow keys to an organization KMS.
- **Exports** run synchronously on the hub thread and list attachments by hash instead of embedding them.
