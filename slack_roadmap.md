# Slack Feature Gap Roadmap

What Slack offers that Clack does not yet have, based on a pass over the
codebase as of Part 10 (protocol v10). Each item is marked:

- **Missing**: nothing exists yet.
- **Partial**: a basic version exists; the note says what is lacking.

Items already planned in [`roadmap.md`](roadmap.md) (Parts 11–13) are tagged
**[planned: Part N]**.

## What Clack already covers (for reference)

Accounts with passwords, profiles (display name, status text, bio, avatar),
named channels (create, invite, leave, kick by creator), DMs and self-DM,
online/offline presence, unread counts, offline backfill, image/audio/video/file
attachments with inline playback and a full-screen viewer, Unicode emoji,
custom emotes, emoji picker, `:shortcode:` autocomplete, reactions, 1:1
voice/video calls, local full-text search (Cmd/Ctrl+F), E2EE for DMs and group
channels, an encrypted local cache, a DM quick-open (Cmd/Ctrl+K), and text
selection/copy.

---

## 1. Messaging core

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Threads (reply in thread, thread side panel, "also send to channel") | Missing | No `parent_id` in the message model or protocol. |
| Threads view (all threads you follow) | Missing | Depends on threads. |
| Edit message (with "edited" marker) | Missing | No edit opcode; needs an E2EE-aware edit frame. |
| Delete message | Missing | No delete opcode or tombstone. |
| Multi-line composer (Shift+Enter for a newline) | Partial | The input is single-line; pasted newlines become spaces. |
| Rich text formatting (bold, italic, strike, inline code, code blocks, blockquotes, lists) | Missing | `RichRunKind` has only text, emoji, emote and space runs. |
| Formatting toolbar in the composer | Missing | |
| Clickable links in messages | Missing | No link run kind; `THEME_LINK` is used only on the welcome screen. |
| Link unfurling / previews (OpenGraph, images, videos) | Missing | Must be designed carefully: fetching on the client leaks IPs, and fetching on the hub breaks the zero-knowledge model. |
| Message drafts (per-channel, survive restart) | Missing | |
| Scheduled messages ("Send later") | Missing | |
| Forward / share a message to another channel | Missing | |
| Copy link to message (permalink) | Missing | Search can already jump to a message; there is no shareable deep link. |
| Quote / reply-to a message inline | Missing | |
| Pinned messages per channel | Missing | |
| Saved items / bookmarks ("Later") | Missing | |
| Reminders ("Remind me about this", `/remind`) | Missing | |
| Mark as unread | Missing | |
| "New messages" divider and jump to first unread | Missing | Unread counts exist; no in-feed marker. |
| Typing indicators | Missing | |
| Read receipts / "seen by" (Slack shows this only in some contexts) | Missing | |
| Snippets / long text posts with syntax highlighting | Missing | |
| Message-level translation | Missing | |

## 2. Mentions & notifications

| Feature | Status | Notes |
| :--- | :--- | :--- |
| `@user` mentions with autocomplete | Missing | |
| `@here`, `@channel`, `@everyone` | Missing | |
| User groups (`@backend-team`) | Missing | |
| `#channel` links in text | Missing | |
| Mention highlighting and a mention badge separate from the unread count | Missing | |
| Activity / Mentions & Reactions feed | Missing | |
| Native OS desktop notifications | Missing | No notification API calls anywhere. |
| Dock/taskbar unread badge, window flash | Missing | |
| System tray / menu bar icon | Missing | |
| Notification sounds | Missing | |
| Per-channel notification prefs (all / mentions / nothing) | Missing | |
| Mute channel | Missing | |
| Do Not Disturb, notification schedule, snooze | Missing | |
| Keyword notifications ("notify me when someone says X") | Missing | |
| Mobile push | Missing | Out of scope until mobile clients exist. |

## 3. Channels & workspace structure

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Public vs private channels | Missing | Every channel is invite-only; there is no visibility flag. |
| Channel browser / directory and self-join | Missing | You can only join a channel by being invited. |
| Channel topic and description | Missing | |
| Rename channel | Missing | |
| Archive / delete channel | Missing | Known limitation in README. |
| Group DMs (multi-person DMs) | Missing | `OPEN_DM` is 1:1 only. |
| Convert a group DM to a private channel | Missing | Depends on group DMs. |
| Sidebar sections, custom ordering, starred channels | Missing | |
| Sidebar filters (unreads only, sort by activity) | Missing | |
| Channel bookmarks bar / tabs | Missing | |
| Canvases / channel docs | Missing | |
| Lists (Slack's lightweight project tables) | Missing | |
| Multiple workspaces in one client (workspace switcher) | Missing | One account and server per database; you switch by restarting. |
| Slack Connect (shared channels across organizations / federation) | Missing | Would need hub-to-hub federation. |
| Guest accounts (single- and multi-channel guests) | Missing | |

## 4. Users, presence & profiles

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Online / offline presence | Done | |
| Away (auto-idle), manual Active/Away toggle | Missing | |
| Status with emoji and an expiry ("in a meeting, clear in 1 h") | Partial | Status is plain text with no emoji or expiry. |
| Pronouns, title, time zone, local time on profile | Missing | |
| Custom profile fields (admin-defined) | Missing | |
| Clickable profile card from a name or avatar in the feed | Missing | |
| Free-form avatar crop | Partial | Crops are always centered (README known limitation). |
| Change password | Missing | Only an operator-issued reset code exists. |
| Delete account / deactivate user | Missing | |
| Two-factor authentication | Missing | |
| SSO (SAML / OIDC), SCIM provisioning | Missing | |
| Multiple devices per account with E2EE key sync | Missing | The identity is per device; there is no linked-device or key-backup flow. |

## 5. Search

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Full-text message search | Done | Local FTS5, Cmd/Ctrl+F. |
| Search modifiers (`from:`, `in:`, `before:`, `after:`, `has:link`, `has:file`) | Missing | Listed in `project.md` but not implemented. |
| Search files, channels and people | Missing | |
| Search results grouped and sorted (relevance vs recent) | Missing | |
| Search over history not cached locally | Missing | By design: the hub is blind. Would need a "fetch and index all history" option. |

## 6. Files & media

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Attach image, audio, video, files | Done | 25 MB cap. |
| Multiple files per message, with a caption | Missing | |
| Paste an image from the clipboard | Missing | Paste is text-only. |
| Files browser (all files in a channel or workspace) | Missing | |
| Voice clips (record and send audio in the composer) | Missing | Mic capture exists for calls. |
| Video clips (record a camera/screen clip) | Missing | |
| PDF / document previews | Missing | |
| GIF search (Giphy-style integration) | Missing | |
| Resumable uploads | Missing | Transfers restart from zero (README known limitation). |
| Storage quotas and retention / garbage collection | Missing | No hub quota or GC and no client cache eviction (README known limitation). |
| Playing more than one media file at once | Partial | One file plays at a time. |

## 7. Calls (Huddles)

| Feature | Status | Notes |
| :--- | :--- | :--- |
| 1:1 voice and video calls | Done | |
| Group calls / huddles in a channel (3+ participants) | Missing | The signaling and crypto are two-party; needs an SFU-style hub relay and group media keys. |
| Drop-in, always-joinable huddle in a channel | Missing | |
| Screen sharing (with drawing/annotation) | Missing | Listed in `project.md`. |
| Huddle chat thread and shared links | Missing | |
| Live captions / transcription | Missing | |
| Call recording | Missing | |
| Background blur / virtual backgrounds | Missing | |
| Audio/video device picker | Partial | You can pick the mic, speaker and camera during a call; there is no default-device setting outside a call. |
| Calendar integration (Zoom/Meet/Calendar) | Missing | |

## 8. Navigation & keyboard

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Quick switcher for channels, DMs and people (Cmd/Ctrl+K) | Partial | Cmd/Ctrl+K only opens the new-DM picker. **[planned: Part 11]** |
| Jump to unread (Alt+Shift+↑/↓), All Unreads view | Missing | Alt+↑/↓ cycles every channel. |
| Back / forward history navigation | Missing | |
| Keyboard shortcut cheat sheet (Cmd/Ctrl+/) | Missing | |
| Edit last message with ↑ | Missing | Depends on editing. |
| Multi-window / pop-out conversations | Missing | |

## 9. Integrations, bots & automation

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Incoming webhooks (Slack-compatible JSON) | Missing | **[planned: Part 11]** |
| Slack export importer | Missing | **[planned: Part 11]** (`clack-import`) |
| Bot users and a bot API (send, read, react) | Missing | `tools/loadgen.c` exists for load testing only. |
| Real-time events API (Socket Mode / Events API equivalent) | Missing | |
| Slash commands (built-in: `/invite`, `/leave`, `/topic`, `/remind`, `/status`, `/shrug`; custom ones served by apps) | Missing | |
| Interactive messages (buttons, menus: Block Kit equivalent) | Missing | |
| Workflow Builder (no-code automations, forms) | Missing | |
| App directory / third-party integrations (GitHub, Jira, Google Drive, …) | Missing | |
| Polls | Missing | |
| Outgoing webhooks | Missing | |
| Message shortcuts / global shortcuts for apps | Missing | |
| AI features (channel recaps, thread summaries, AI search answers) | Missing | Any on-device approach must respect E2EE. |

## 10. Administration, moderation & compliance

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Roles: workspace owner, admin, member, guest | Missing | Only the channel creator has power, and only to kick. |
| Channel managers / posting permissions (announcement-only channels) | Missing | |
| Ban / deactivate a user hub-wide | Missing | |
| Admin console (users, channels, settings, invites) | Missing | Admin is CLI flags on `clack_server` today. |
| Workspace invite links / email invites / domain-restricted sign-up | Missing | Anyone who can reach the hub can register. |
| Message and file retention policies | Missing | |
| Audit logs | Missing | |
| Data export (workspace and per-user) | Missing | |
| Legal hold / eDiscovery | Missing | Conflicts with E2EE; would need a documented opt-in design. |
| Custom emoji management (delete, rename, restrict who can add) | Partial | Anyone can add emotes; they cannot be removed. |
| Report message / content moderation tools | Missing | |
| Information barriers, enterprise key management | Missing | |
| IPv6 | Missing | IPv4 only (README known limitation). |

## 11. Client platform & polish

| Feature | Status | Notes |
| :--- | :--- | :--- |
| Light theme, theme picker, custom sidebar colors | Missing | `theme.h` is a single hard-coded dark palette. |
| Font size / zoom (Cmd +/−) | Missing | |
| Compact vs comfortable message density | Missing | |
| Preferences / settings screen | Missing | Profile modal only. |
| Localization (UI languages) | Missing | |
| Accessibility: screen readers, high contrast, reduced motion | Missing | Listed in `project.md`. |
| Color emoji in user and channel names | Partial | Monochrome or a box (README known limitation). |
| Full bidi text layout | Partial | Bidi is word-level. |
| OS keychain on Windows and Linux | Partial | macOS only; other platforms ask for the password at every start. |
| Signed installers and auto-update | Missing | Listed in `project.md`. |
| Windows and Linux builds shipped and tested | Partial | Code paths exist; packaging and CI do not. **[planned: Part 11 (static binaries), Part 13 (per-OS benchmarks)]** |
| Mobile apps (iOS / Android) | Missing | |
| Web client | Missing | Conflicts with the native-only goal; list for completeness. |
| Offline compose queue (send when reconnected) | Missing | Optimistic send exists while connected. |
| Deep links (`clack://channel/...`) and OS URL handler | Missing | |

---

## Suggested ordering

The features with the most day-to-day impact on a team switching from Slack,
roughly in order:

1. **Threads, edit/delete, multi-line composer, basic markdown, clickable links.**
   Without these, Clack can't be used in place of Slack every day.
2. **Mentions + native notifications + dock badge + mute.** People miss
   messages without them.
3. **Public channels with a browser, topics, rename/archive, group DMs.**
4. **Full Cmd+K switcher, search filters, jump to unread.** (Part 11 covers
   part of this.)
5. **Webhooks, Slack importer, bot API, slash commands.** (Part 11 covers the
   first two.)
6. **Roles/admin, invite links, change password, retention.**
7. **Group huddles and screen sharing.**
8. **Themes, settings, accessibility, installers and auto-update.**

Every item in groups 1–3 touches the wire protocol and the E2EE envelope
(edits, deletes and thread replies must be encrypted and authenticated like
messages), so each needs a `protocol_vN.md` and a security review in the
same style as earlier Parts.
