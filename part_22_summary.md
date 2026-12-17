# Part 22 Summary: Performance, Signed Installers, Accessibility, i18n & Companions

Part 22 is implemented and documented, with the gaps listed below. All 94 tests pass in the debug build (AddressSanitizer + UndefinedBehaviorSanitizer, macOS), and the release build compiles cleanly.

## Performance

Measured on an Apple M3 Pro, release build, 2026-12-17 (3 runs each):

| Measure | Target | Result |
| :--- | :--- | :--- |
| Cold start, signed in to a 50,000-message workspace | < 150 ms | 130–143 ms (met) |
| Cold start, welcome screen | < 150 ms | 146–162 ms (borderline) |
| App heap at the first frame | < 10 MB | 15–18 MB (**missed**) |
| App heap after a full 50,000-message sync | < 10 MB | 29.6 MB (**missed**) |
| Idle CPU | 0.0% | Not re-measured |

An earlier session measured ~122 ms and ~9.9 MB at the first frame and ~18 MB after the sync. Those figures did not reproduce on 2026-12-17: the machine itself was slower that day, and the pre-Part 22 build was slower than its own documented figures too.

Compared with the last pre-Part 22 build (`f105f31`), run back to back on the welcome screen:

| Measure | Before Part 22 | Part 22 |
| :--- | :--- | :--- |
| Cold start | 165–198 ms | **146–152 ms** |
| RSS | 105–108 MB | **100–102 MB** |
| `malloc` bytes allocated | 61.6–63.4 MB | **48–54 MB** |
| Physical footprint | **79–95 MB** | 85–103 MB |

Part 22 starts 20–50 ms faster and allocates ~11 MB less. Its footprint is ~6 MB higher; that is GPU-backed memory, most likely the extra 4 MB glyph-atlas texture used for batched uploads (not yet confirmed).

- **What made the gains:** shared fonts, growable tables, a reaction pool and loading FFmpeg only on first use.
- **Why the heap misses:** it is mostly SDL/AppKit internals, Clack's fixed arenas (~10 MB, including the 6.2 MB Clay layout arena) and font shaping caches. A live allocation profile shows nothing large from the accessibility tree, the language catalogs or the updater.
- **Reproduce:** `tools/bench/workspace_50k.sh build/release`. Method and full results are in [`benchmarks.md`](benchmarks.md).

## What's built

- **Installers:** a notarized `.dmg`, signed Windows `.exe`/`.msi`, `.AppImage`, `.deb`, `.rpm` and a Flatpak manifest, plus a CI job that produces the update manifest.
- **Auto-updater:** checks are off by default. Before anything touches disk it:
  - verifies the Ed25519 signature against keys built into the app;
  - refuses replayed old releases and expired manifests;
  - caps downloads at the signed size and keeps them only if the SHA-256 matches.

  A self-hosted mirror is one setting in `prefs.json`. The `clack_release` tool creates keys and signs manifests; the secret key stays offline. See [`packaging_and_updates.md`](packaging_and_updates.md).
- **Accessibility:** an accessibility tree built from each frame, exposed to VoiceOver on macOS. `F6` moves between panes and `Tab` between controls, with a focus ring.
- **Languages:** catalogs in `locales/*.json`, with right-to-left mirroring and a language picker in Settings → About & Language. Five ship with 77 strings each: English, Portuguese (Brazil), Spanish, German and Arabic. See [`accessibility_and_i18n.md`](accessibility_and_i18n.md).
- **`libclack_client`:** a shared library that exports exactly 10 `clack_*` functions, with a self-contained header in `include/clack/clack_client.h`. Its test uses only that header against a real in-process hub. See [`companions.md`](companions.md).
- **Mobile push:** a wake-up payload that has no text parameter at all and is padded to a fixed size, carrying only IDs.
- **From the Part 21 backlog:** the segment directory is now locked, so an offline `--export` against a running hub fails with "busy" instead of reading half-written data.

## Not done

These are listed as deferred in [`roadmap.md`](../roadmap.md):

- Screen-reader support on Windows (UI Automation) and Linux (AT-SPI2): only placeholders exist.
- Keyboard focus does not scroll off-screen controls into view.
- The `< 10 MB` heap target, and the ~6 MB footprint increase on the welcome screen.
- The push relay service and the web companion: designed and documented, not built.
- End-to-end encrypted channels, files and calls in `libclack_client`.
- The other Part 21 items:
  - browser SSO sign-in;
  - native SAML;
  - SCIM Groups;
  - email invites and sign-up domain allowlists;
  - org-KMS escrow;
  - asynchronous exports with attachments.

## Never run

- The full macOS packaging script (the `dylibbundler` tool was not installed).
- The Flatpak, `.rpm` and MSI builds.
- Signing with real certificates.
- Keyboard focus and VoiceOver by hand. The Arabic layout was checked by screenshot.

## Before the first signed release

A build without `-DCLACK_RELEASE_PUBKEYS` has no update keys, so it refuses all updates by design. To set this up:

1. Run `clack_release keygen release-key.hex` on an offline machine.
2. Put the printed public key in the `CLACK_RELEASE_PUBKEYS` repository variable.
