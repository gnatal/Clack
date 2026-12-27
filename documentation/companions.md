# Companion Clients: `libclack_client`, Mobile Push and Web (Part 22)

The desktop client is not the only way people reach a hub. This page describes the stable C ABI for other front ends, the zero-knowledge wake-up push for mobile apps, and the planned web path.

## 1. `libclack_client`

`libclack_client` is a shared library (`libclack_client.dylib` / `.so.1` / `.dll`), built by the `clack_client` CMake target. Its header, [`include/clack/clack_client.h`](../include/clack/clack_client.h), is self-contained and includes only `<stddef.h>` and `<stdint.h>`. That makes it straightforward to bind from Swift, Kotlin (JNI), Dart FFI, Python `ctypes` or Rust `bindgen`.

The library runs the desktop client's own `net/`, `crypto/` and `core/` code:

- TLS 1.3 against the system roots.
- Hub identity pinning.
- Frame caps and UTF-8 validation.

Only the `clack_*` functions are exported: an exported-symbols list on macOS and a version script on Linux hide everything else. The ABI version starts at `CLACK_ABI_VERSION 1`.

```c
ClackClient *c = NULL;
clack_client_create(&c);
ClackConnectOptions o = {
    .struct_size = sizeof(o), .host = "chat.example.org", .port = 7200, .use_tls = 1,
    .user_name = "alice", .password = password,
    .pinned_identity = saved_identity,   /* NULL on first contact, then the SECURED event's identity */
};
clack_client_connect(c, &o);
for (;;) {
    clack_client_wait(c, -1);            /* blocks; the only call that does */
    ClackEvent e;
    while (clack_client_poll(c, &e) == 1) {
        if (e.type == CLACK_EVENT_MESSAGE) printf("%s\n", e.text);
    }
}
```

- **Events:**

  | Event | Carries |
  | :--- | :--- |
  | `SECURED` | The hub's identity key and fingerprint |
  | `SIGNED_IN` | — |
  | `CHANNEL` | — |
  | `USER` | — |
  | `MESSAGE` | Text, valid until the next poll |
  | `SYNC_DONE` | Paging with `has_more` |
  | `DISCONNECTED` | — |
  | `ERROR` | — |
  | `INTERACTION` | Bots only: a slash command or a card press; read it with `clack_client_interaction()` |
  | `EPHEMERAL` | A bot's answer that only this user sees |

  Every announced channel is synced right away, which also subscribes it to live messages.
- **Secrets:** the password and token are copied and wiped. `clack_client_session_token()` hands a fresh session token out **once** (store it in the OS keychain). Then reconnect with `.session_token`.
- **Scope of ABI v1:**
  - Included: connecting with TLS and hub-key pinning, bots posting text/cards (`clack_client_send_text` / `clack_client_send_card`), slash commands and card interactions, and paging unencrypted (bot) history.
  - Not included yet: end-to-end encrypted channels (they need the client's local key store, `db/`), files, calls and reactions. Because hubs refuse unencrypted messages from people, `clack_client_send_text()` succeeds only for bot accounts until E2EE is added to `libclack_client`. Events for unmapped features are dropped rather than passed through half-mapped.
- **Bots:** `clack_client_connect_bot()` signs in with a bot token. `register_command`, `interaction`, `respond` and `send_card` (all prefixed `clack_client_`) handle commands and cards. The library verifies the signature of every interaction and drops old or repeated ones. A bot asks for messages itself with `clack_client_request_history()`; passing `CLACK_HISTORY_NONE` starts at new ones. These functions were added without changing ABI version 1. See [`bots.md`](bots.md) and [`tools/bots/`](../tools/bots/README.md).
- **Compatibility:** structs passed in start with `struct_size`, so later versions can add fields. A caller checks `clack_abi_version() == CLACK_ABI_VERSION` once at load.

`tests/integration/test_client_abi.c` exercises the public header against an in-process hub. It covers:

- Registration.
- Refusal of invalid UTF-8 and hub refusal (`FORBIDDEN`) when a person attempts to send unencrypted text.
- A bot message delivered to a companion client (emoji included).
- Resuming with the session token and the pinned identity.
- Refusing a hub whose identity does not match.

## 2. Zero-knowledge mobile push

Apple's APNs and Google's FCM see every push payload. A preview such as "Bob: the launch is moved to Friday" would leak a message from an end-to-end encrypted channel to them. `src/net/push_payload.c` therefore builds a **wake-up** only:

```json
{"aps":{"content-available":1,"mutable-content":1,"alert":{"loc-key":"CLACK_NEW_MESSAGE"}},"w":"<16-byte workspace id hex>","c":"<channel id>","m":"<message id>"}
```

- `push_payload_build()` has no text parameter, so a caller cannot pass a preview by mistake.
- Every payload is padded to exactly 255 bytes, so its size reveals nothing (an ID of 1 digit and an ID of 20 digits look the same).
- The workspace ID is a random 16-byte value, not the hub's name or host.
- On the device, the Notification Service Extension (iOS) or the FCM data handler (Android) parses it with `push_payload_parse()`. Anything that is not exactly this shape is refused. The app then fetches message `m` over its own TLS link with `libclack_client`, decrypts it locally, and only then replaces the `CLACK_NEW_MESSAGE` placeholder with a real banner.

`test_push_payload` checks the round trip for both providers, the constant size, that no `body`, `title` or FCM `notification` field is present, and that malformed input is refused.

**Not built yet:** the relay service itself, meaning device-token registration on the hub, a push credential vault and the outbound APNs/FCM HTTP/2 client. It needs a protocol bump (a `REGISTER_PUSH` packet carrying a per-device token sealed to the relay) and belongs with the first mobile app.

## 3. Web companion (planned)

Some environments do not allow desktop installs. For those, two paths are open, and both are opt-in per self-hosted hub:

1. **WebSocket bridge in `clack_server`:** an extra listener that carries the same binary frames inside WebSocket binary messages, behind the hub's TLS. The browser client would be the existing C core compiled with Emscripten, with libsodium's WASM build for E2EE. This keeps the protocol, the frame caps and the crypto in one code base.
2. **Pure WASM client** against a small TCP-over-WebSocket proxy (for example `websockify`), with no change to the hub.

Neither is built in Part 22. Path 1 is preferred, because it keeps the hub as the only component that talks to clients.
