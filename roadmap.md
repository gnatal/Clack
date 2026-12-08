# Clack — Performance, End-to-End Encryption & Slack Replacement Roadmap

## Updated Baseline Architecture
- **Language:** C99 / C11 (`-Wall -Wextra -Werror`)
- **Windowing, Input, Audio & Camera:** SDL3 (Event-driven loop via `SDL_WaitEventTimeout` + GPU glyph/emote atlas)
- **UI Layout Engine:** Clay (single-header flexbox layout)
- **Wire Protocol:** Fixed-header, length-prefixed binary frames over `TCP_NODELAY` sockets
- **Storage & Indexing:** Encrypted SQLite (`FTS5` local search) + append-only `mmap` binary log segments on server
- **Cryptography:** `libsodium` / `Monocypher` (Ed25519 identity, X25519 key exchange, XChaCha20-Poly1305 AEAD, Argon2id, Sender Keys Ratchet)
- **Memory Management:** Per-frame scratch arenas on client, per-connection ring-buffer arenas on server, zero per-message heap allocations

---

## Phase 4: Zero-Bloat Performance & Sub-Millisecond Latency

### Part 7: Binary Wire Protocol & Arena Memory Pipeline

#### Goals
- Eliminate JSON/text parsing overhead and per-message heap allocations across both client and server.
- Achieve sub-millisecond channel switching and `< 15 MB` client RAM footprint even with 50,000+ cached messages.

#### Tests
- **Benchmarks:** Measure frame serialization/deserialization throughput (target: `> 1,000,000` frames/sec single-threaded) and cold-start to interactive UI time (`< 150 ms`).
- **Memory & Sanitizers:** Run 10,000 rapid channel switches and 50,000 incoming messages under AddressSanitizer (`-fsanitize=address,undefined`) with zero heap fragmentation or leaks.

#### Tasks
1. **Fixed-Header Binary Framing:** Replace any delimited/text framing with packed binary headers (`payload_len`, `opcode`, `flags`, `channel_id`, `message_id`) read directly from socket ring buffers.
2. **Arena-Backed String Slices:** Store channel message text and metadata in contiguous arena blocks referenced by `(uint32_t offset, uint32_t len)` slices instead of individual `malloc` strings.
3. **Event-Driven SDL3 Render Loop:** Replace busy-polling with `SDL_WaitEventTimeout`, waking the UI thread via `SDL_PushEvent` from the network I/O thread only when new frames arrive or input occurs.
4. **Batched GPU Glyph Atlas & `SDL_RenderGeometry`:** Pack pre-rasterized glyphs and emotes into a single GPU texture atlas and batch visible message rows into minimal draw calls.
5. **Optimistic Local Send:** Render outgoing messages immediately using a client-generated `uint64_t client_nonce`, reconciling the server ACK frame asynchronously for zero perceived send latency.

#### Knowledge Documentation
- `documentation/wire_protocol_v2.md`: Binary header byte layout, opcodes, flags (`E2EE`, `COMPRESSED`, `EPHEMERAL`), and nonce reconciliation rules.
- `documentation/memory_arenas.md`: Client scratch arena lifecycle and server ring-buffer sizing guidelines.

#### Security Risks Assessment
- **Integer Overflows in Frame Length:** Malicious `payload_len` values wrapping buffer calculations.
  - *Mitigation:* Validate `payload_len <= CLACK_MAX_FRAME_SIZE` before advancing ring-buffer read pointers.
- **Unaligned Memory Access:** Casting raw network bytes directly to structs on strict-alignment architectures.
  - *Mitigation:* Use explicit `memcpy` or endian-safe byte readers (`clack_read_u64_le`) when decoding headers.

#### Next Steps
- *Observation:* Profile idle CPU usage before and after switching to `SDL_WaitEventTimeout`—an idle Clack window should sit at `0.0%` CPU and `< 15 MB` RSS.

---

### Part 8: Append-Only `mmap` Storage & Server Fan-Out

#### Goals
- Enable the central server (`clackd`) to run as a single static binary on a minimal `$5` VPS while serving hundreds of concurrent users with deterministic ordering.
- Serve historical channel scrollback in microseconds without heavyweight database query overhead.

#### Tests
- **Load/Concurrency:** Simulate 250 concurrent clients across 20 active channels; verify `p99` message fan-out latency stays under `5 ms`.
- **Crash Recovery:** Kill `clackd` with `SIGKILL` mid-burst and verify append-only segment CRC32 checksums recover cleanly without corrupting history.

#### Tasks
1. **Socket Tuning:** Enable `TCP_NODELAY` on all client and server sockets to eliminate Nagle's algorithm buffering delays.
2. **Append-Only Segment Logs:** Persist opaque encrypted frames in append-only binary segment files paired with an in-memory sparse index (`message_id -> file_offset`) for `mmap` range reads.
3. **Zero-Copy Fan-Out:** Broadcast incoming ciphertext frames to online channel members directly from the ingress ring buffer without re-allocating per recipient.

#### Knowledge Documentation
- `documentation/storage_engine.md`: Segment file layout, sparse index rebuild on boot, and CRC32 tail recovery.

#### Security Risks Assessment
- **Disk Exhaustion (Storage DoS):** Malicious users flooding large encrypted blobs.
  - *Mitigation:* Enforce per-user byte quotas and token-bucket rate limits prior to disk append.

#### Next Steps
- *Observation:* Keep `clackd` completely agnostic to message contents—it only routes and persists authenticated ciphertext frames.

---

## Phase 5: 100% End-to-End Encryption (Zero-Knowledge Server)

### Part 9: Cryptographic Identity & 1:1 Direct Message E2EE

#### Goals
- Guarantee that the server (`clackd`) only ever sees opaque ciphertext, nonces, and routing headers—never plaintext messages, usernames in payloads, or file contents.
- Provide cryptographic sender authenticity so the server cannot spoof or tamper with messages.

#### Tests
- **Cryptographic Vectors:** Verify X25519 shared secret derivation, Argon2id key stretching, and XChaCha20-Poly1305 AEAD seal/open against official RFC/test vectors.
- **Tamper & Replay Rejection:** Flip single bits in ciphertext, nonce, or AAD (`channel_id || sender_id || timestamp`) and verify `crypto_aead_unlock` rejects 100% of tampered frames.

#### Tasks
1. **Device Identity Generation:** On first launch, generate a long-term **Ed25519** signing keypair and an **X25519** key-exchange keypair; encrypt private keys at rest using **Argon2id** (`crypto_argon2` / `crypto_pwhash`) and store in the OS keychain.
2. **Key Directory & Safety Numbers:** Publish public identity keys via `clackd` signed by the user's Ed25519 key, and render scannable/comparable Safety Number fingerprints in the DM info pane.
3. **1:1 AEAD Encryption:** Derive pairwise session keys via X25519 + Blake2b, encrypting every DM payload with **XChaCha20-Poly1305** (`192-bit` random nonces) and binding `channel_id || sender_id || message_id` as Associated Authenticated Data (AAD).
4. **Encrypted File Attachments:** Encrypt media files client-side with a random 256-bit symmetric file key before upload, sending only the file hash and decryption key inside the E2EE message payload.

#### Knowledge Documentation
- `documentation/e2ee_protocol.md`: Key hierarchy, AAD binding format, safety number verification, and encrypted attachment lifecycle.

#### Security Risks Assessment
- **Key Substitution (MITM by Compromised Server):** A malicious server swapping a recipient's public key.
  - *Mitigation:* Pin peer identity keys on first contact (TOFU) and display an unmistakable warning banner if a peer's Ed25519 identity key ever changes.
- **Nonce Reuse:** Reusing a nonce under the same symmetric key breaks stream cipher confidentiality.
  - *Mitigation:* Use 192-bit random nonces (`XChaCha20`) generated from the OS CSPRNG (`arc4random_buf` / `BCryptGenRandom` / `getrandom`), making collision probability negligible.

#### Next Steps
- *Observation:* Once 1:1 E2EE is active, inspect `clackd` database/segment files with `strings` or a hex editor to confirm zero plaintext leakage.

---

### Part 10: Group Channel E2EE (Sender Keys Ratchet) & Client-Side Search

#### Goals
- Scale E2EE to multi-user channels without `O(N)` encryption overhead per message.
- Deliver instant full-text search across all channels entirely on the client while keeping the server blind.

#### Tests
- **Forward Secrecy & Membership Revocation:** Remove a user from a private channel, post a new message, and verify the removed user's old `chain_key` cannot decrypt subsequent messages.
- **Search Speed:** Benchmark local SQLite `FTS5` search across 100,000 decrypted local messages (target: `< 15 ms` query time).

#### Tasks
1. **Sender Keys Distribution:** Have each channel member generate a 32-byte random `chain_key` and distribute it to active channel members encrypted via pairwise X25519 boxes.
2. **Symmetric Hash Ratchet:** Derive a single-use `message_key` for each message and immediately ratchet forward (`chain_key = Blake2b(chain_key)`), securely zeroing (`sodium_memzero` / `crypto_wipe`) used message keys from RAM.
3. **Automatic Key Rotation on Member Leave:** Trigger immediate Sender Key regeneration across remaining members whenever a user leaves or is kicked from a channel.
4. **Local Encrypted `FTS5` Index:** Index decrypted messages locally in a SQLCipher / encrypted SQLite `FTS5` virtual table on the client so `Ctrl+F` search is faster than Slack's cloud search without sending queries to the server.

#### Knowledge Documentation
- `documentation/sender_keys.md`: Ratchet state machine, out-of-order message key caching window, and member-eviction rotation flow.

#### Security Risks Assessment
- **Out-of-Order UDP/Reconnect Decryption:** Ratcheting past skipped messages permanently deletes old keys.
  - *Mitigation:* Maintain a bounded sliding window (e.g., last 64 skipped `message_key`s) in memory with expiration timers.
- **Plaintext Search Index Leakage on Disk:** Storing the local search index unencrypted on the user's machine.
  - *Mitigation:* Encrypt the local SQLite database file using a key derived from the OS keychain / user passphrase.

#### Next Steps
- *Observation:* Keep the key rotation protocol state machine small and deterministic; log key epoch IDs in frame headers so clients know immediately which Sender Key epoch decrypts an incoming packet.

---

## Phase 6: Slack Replacement & Developer Adoption Playbook

### Part 11: Frictionless Migration Tools (`clack-import` & Webhooks)

#### Goals
- Remove the #1 switching barrier for engineering teams: losing years of Slack workspace history and breaking existing CI/CD alert pipelines.
- Enable a team to migrate from Slack to a self-hosted Clack server in under 10 minutes.

#### Tests
- **Migration Fidelity:** Import a multi-year Slack workspace export `.zip` (users, public/private channels, threads, attachments, custom emotes) and verify 100% message and channel parity in Clack.
- **Webhook Compatibility:** Point standard GitHub, Sentry, and `curl` Slack webhook payloads at `clackd` and verify formatted messages appear in target channels.

#### Tasks
1. **One-Command Slack Export Importer (`clack-import`):** Build a standalone C CLI tool that parses Slack's standard export `.zip` (`users.json`, `channels.json`, per-day channel JSON logs), encrypts the imported history under the workspace's E2EE keys, and writes Clack segment files.
2. **Slack-Compatible Incoming Webhooks:** Add a lightweight HTTP endpoint (`POST /services/<token>`) on `clackd` accepting Slack's `{"text": "...", "username": "..."}` JSON format so teams keep existing GitHub, GitLab, Sentry, and Prometheus alerts without changing URLs or payloads.
3. **Keyboard-First Command Palette (`Ctrl+K`):** Implement fuzzy quick-switching across channels, DMs, and unread mentions so power users never need the mouse.
4. **Single-Command Docker & Static Binary Deploy:** Ship statically linked musl binaries (`clackd-linux-x86_64`, `clackd-macos-arm64`, `clack.exe`) plus a 5-line `docker-compose.yml` for instant deployment.

#### Knowledge Documentation
- `documentation/migrating_from_slack.md`: Step-by-step guide for exporting Slack data, running `clack-import`, and re-pointing webhooks.

#### Security Risks Assessment
- **Webhook Endpoint Abuse:** Unauthenticated HTTP POST requests flooding channels.
  - *Mitigation:* Require high-entropy 256-bit bearer tokens per webhook, enforce strict payload size caps (`32 KB`), and isolate webhook bot identities from E2EE user keys.

#### Next Steps
- *Observation:* Highlight the **Slack-compatible webhook endpoint** and **`clack-import`** prominently in the README—teams adopt tools that respect their existing workflows.

---

### Part 12: Positioning, Benchmarks & Go-To-Market Strategy

#### Goals
- Position Clack not as "a toy chat app in C," but as the **high-speed, zero-trust, zero-seat-tax Slack replacement** for engineering teams.
- Convert technical curiosity (Hacker News, GitHub, Reddit) into real team deployments.

#### Value Proposition Matrix (Slack vs. Clack)
| Metric | Slack (Electron + Cloud) | Clack (Native C11 + E2EE) |
| :--- | :--- | :--- |
| **Client RAM Usage** | `800 MB – 2.5 GB` | `~8 – 15 MB` |
| **Cold Startup Time** | `2 – 5 seconds` | `< 150 milliseconds` |
| **Message Privacy** | Vendor-readable + AI training opt-outs | `100% E2EE` (Zero-knowledge server) |
| **Hosting & Licensing** | `$8.75 – $15+ / user / month` | `$0` (Single static binary on any `$5` VPS) |
| **Offline & Search Speed** | Cloud-dependent | Instant local `FTS5` search, offline-first |

#### Go-To-Market Tasks
1. **Side-by-Side Demo Media:** Record a 20-second split-screen video comparing cold launch, RAM usage (`htop` / Activity Monitor), and searching 50,000 messages in Slack vs. Clack.
2. **Interactive Public Demo Server:** Host a public, ephemeral Clack instance (`demo.clack.chat`) with downloadable one-click client binaries so visitors can test sub-millisecond chat within 30 seconds of landing on GitHub.
3. **Target High-Conviction Beachhead Communities:**
   - **Systems, Game & Embedded Engineering Teams:** Teams already frustrated by Electron resource consumption during heavy local builds.
   - **Security-First Startups (Fintech, Legal, Crypto, Defense):** Organizations requiring verifiable, auditable E2EE without paying Slack Enterprise Grid pricing.
   - **Open-Source Maintainers & Self-Hosters:** Communities outgrowing Discord/Slack free-tier message history limits (`90-day` deletion).
4. **Launch Narrative ("Why We Built an Anti-Electron Chat Client in C"):** Publish a technical launch post detailing the binary wire protocol, Clay UI layout, Monocypher/libsodium E2EE, and real benchmark numbers.

#### Knowledge Documentation
- `README.md`: Hero benchmark table, 10-second quickstart (`./clackd` + `./clack`), E2EE security guarantees, and Slack migration guide.
- `SECURITY.md`: Threat model, cryptographic primitives summary, and responsible disclosure policy.

---

### Part 13: OS Memory Footprint & Cold-Start Polish

#### Goals
- Push Clack's own CPU heap (`DefaultMallocZone` / private dirty RAM) down from `~26 MB` to `< 10 MB` and trim macOS cold-start latency below `< 150 ms`.
- Document honest, reproducible per-OS memory metrics (separating OS/GPU unified-memory driver overhead from Clack's own CPU heap) across macOS (Apple Silicon), Linux (Wayland/X11), and Windows (Win32/D3D11).

#### Observed Baseline (macOS Apple Silicon — Measured Live)
| Metric | Slack (6 processes) | Clack (1 process) | Notes |
| :--- | :--- | :--- | :--- |
| **Total RSS (`ps`)** | `536.3 MB` | `101.9 MB` | `5.3×` smaller; includes shared OS frameworks |
| **Activity Monitor `MEM` (`phys_footprint`)** | `~800.3 MB` | `~293 MB` | Includes `~220–286 MB` Apple Silicon Metal + Retina `IOSurface` GPU tax on both apps |
| **Non-GPU / App CPU Heap** | `~514 MB` (Chromium + V8 + DOM) | `~26 MB` (`DefaultMallocZone`, `0%` frag) | **`~20×` smaller**; Clack `MessageWindow` arenas use `128 KiB` for 50k messages |
| **Idle CPU** | `~3.2%` | `0.0%` | Event-driven `SDL_WaitEventTimeout(-1)` |
| **Cold Start to Interactive UI** | `2 – 5 seconds` | `~180 ms` | Cocoa + Metal init floor on macOS; `< 70 ms` expected on Linux |

#### Tests
- **Memory Profiling:** Run `vmmap --summary` / `footprint` (macOS), `/proc/self/smaps_rollup` PSS/RSS (Linux), and Process Working Set / Private Bytes (Windows) after loading 50,000 messages; verify Clack's own CPU heap stays `< 10 MB` on all platforms and total RSS stays `< 15 MB` on Linux.
- **Cold-Start Benchmark:** Run `./clack --bench-startup --no-keychain` across macOS, Linux, and Windows and verify cold start stays `< 150 ms` (target `< 70 ms` on Linux).

#### Tasks
1. **Shared Font Handles (`TTF_CopyFont`):** Replace 5 separate `TTF_OpenFont` calls on the system font (e.g., `7.5 MB` `SFNS.ttf` × 5) with a single opened base font cloned via `TTF_CopyFont` for each UI size/weight.
2. **Dynamic `Directory` Tables:** Replace fixed upfront allocations (`DIR_MAX_USERS = 4096`, `DIR_MAX_MEMBERSHIPS = 32768`, `~3.5 MB` at startup) with small initial growable arrays so small workspaces consume kilobytes instead of megabytes.
3. **Compact Reaction Storage & Right-Sized Clay Caps:** Move `MsgReaction reactions[20]` out of inline `ChatMessage` structs (`~880 KB` saved per 1,000-message window) into an on-demand reaction pool, and tune `CLAY_MAX_ELEMENTS` / `CLAY_MAX_MEASURE_WORDS` to match virtualized viewport needs.
4. **Lazy FFmpeg Loading (`dlopen` / `LoadLibrary`):** Defer loading `libavformat`, `libavcodec`, `libswscale`, `libswresample`, and their ~20+ transitive codec dylibs until the user first views media or joins a call, cutting dyld launch overhead and idle RSS.
5. **Per-OS Benchmark Harness:** Extend `--bench-startup` to report both `RSS` and `phys_footprint` / private dirty CPU heap (`task_vm_info` on macOS, `smaps_rollup` on Linux, `GetProcessMemoryInfo` on Windows) for transparent README comparisons.

#### Knowledge Documentation
- `documentation/benchmarks.md`: Reproducible methodology and side-by-side macOS, Linux, and Windows measurements separating CPU heap, shared libraries, and unified GPU swapchain memory.

#### Next Steps
- *Observation:* On Apple Silicon macOS, Metal + 2× Retina `IOSurface` buffers impose an unavoidable `~220 MB` GPU `phys_footprint` floor on every GPU-accelerated window (as seen in Slack's `286 MB` GPU Helper alone). Always report **both** CPU heap / Linux RSS and macOS `phys_footprint` in public benchmarks so systems engineers can verify every number themselves.

---

### Part 13: OS Memory Footprint & Cold-Start Polish

#### Goals
- Push Clack's own CPU heap (`DefaultMallocZone` / private dirty RAM) down from `~26 MB` to `< 10 MB` and trim macOS cold-start latency below `< 150 ms`.
- Document honest, reproducible per-OS memory metrics (separating OS/GPU unified-memory driver overhead from Clack's own CPU heap) across macOS (Apple Silicon), Linux (Wayland/X11), and Windows (Win32/D3D11).

#### Observed Baseline (macOS Apple Silicon — Measured Live)
| Metric | Slack (6 processes) | Clack (1 process) | Notes |
| :--- | :--- | :--- | :--- |
| **Total RSS (`ps`)** | `536.3 MB` | `101.9 MB` | `5.3×` smaller; includes shared OS frameworks |
| **Activity Monitor `MEM` (`phys_footprint`)** | `~800.3 MB` | `~293 MB` | Includes `~220–286 MB` Apple Silicon Metal + Retina `IOSurface` GPU tax on both apps |
| **Non-GPU / App CPU Heap** | `~514 MB` (Chromium + V8 + DOM) | `~26 MB` (`DefaultMallocZone`, `0%` frag) | **`~20×` smaller**; Clack `MessageWindow` arenas use `128 KiB` for 50k messages |
| **Idle CPU** | `~3.2%` | `0.0%` | Event-driven `SDL_WaitEventTimeout(-1)` |
| **Cold Start to Interactive UI** | `2 – 5 seconds` | `~180 ms` | Cocoa + Metal init floor on macOS; `< 70 ms` expected on Linux |

#### Tests
- **Memory Profiling:** Run `vmmap --summary` / `footprint` (macOS), `/proc/self/smaps_rollup` PSS/RSS (Linux), and Process Working Set / Private Bytes (Windows) after loading 50,000 messages; verify Clack's own CPU heap stays `< 10 MB` on all platforms and total RSS stays `< 15 MB` on Linux.
- **Cold-Start Benchmark:** Run `./clack --bench-startup --no-keychain` across macOS, Linux, and Windows and verify cold start stays `< 150 ms` (target `< 70 ms` on Linux).

#### Tasks
1. **Shared Font Handles (`TTF_CopyFont`):** Replace 5 separate `TTF_OpenFont` calls on the system font (e.g., `7.5 MB` `SFNS.ttf` × 5) with a single opened base font cloned via `TTF_CopyFont` for each UI size/weight.
2. **Dynamic `Directory` Tables:** Replace fixed upfront allocations (`DIR_MAX_USERS = 4096`, `DIR_MAX_MEMBERSHIPS = 32768`, `~3.5 MB` at startup) with small initial growable arrays so small workspaces consume kilobytes instead of megabytes.
3. **Compact Reaction Storage & Right-Sized Clay Caps:** Move `MsgReaction reactions[20]` out of inline `ChatMessage` structs (`~880 KB` saved per 1,000-message window) into an on-demand reaction pool, and tune `CLAY_MAX_ELEMENTS` / `CLAY_MAX_MEASURE_WORDS` to match virtualized viewport needs.
4. **Lazy FFmpeg Loading (`dlopen` / `LoadLibrary`):** Defer loading `libavformat`, `libavcodec`, `libswscale`, `libswresample`, and their ~20+ transitive codec dylibs until the user first views media or joins a call, cutting dyld launch overhead and idle RSS.
5. **Per-OS Benchmark Harness:** Extend `--bench-startup` to report both `RSS` and `phys_footprint` / private dirty CPU heap (`task_vm_info` on macOS, `smaps_rollup` on Linux, `GetProcessMemoryInfo` on Windows) for transparent README comparisons.

#### Knowledge Documentation
- `documentation/benchmarks.md`: Reproducible methodology and side-by-side macOS, Linux, and Windows measurements separating CPU heap, shared libraries, and unified GPU swapchain memory.

#### Next Steps
- *Observation:* On Apple Silicon macOS, Metal + 2× Retina `IOSurface` buffers impose an unavoidable `~220 MB` GPU `phys_footprint` floor on every GPU-accelerated window (as seen in Slack's `286 MB` GPU Helper alone). Always report **both** CPU heap / Linux RSS and macOS `phys_footprint` in public benchmarks so systems engineers can verify every number themselves.
