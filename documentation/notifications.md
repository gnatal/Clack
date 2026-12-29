# Notifications, Mentions & Presence (Part 15)

How Clack decides who is told about a new message, and how it tells them:
- banners, Dock badge, tray, sounds;
- the Activity view;
- Do Not Disturb, keyword alerts and automatic away.

The wire side (presence, @groups, profile extras) is in `protocol_v14.md`.

## 1. Zero-knowledge rule

**The hub never decides who gets notified.** In an encrypted channel it cannot read the text, so it cannot know who is mentioned, and Clack adds no "mention hint" that would tell it.

Every client receives every message of the channels it is in. It decrypts the message and runs the same pure function to decide:
- whether this person should be told;
- how (banner, sound, badge, Activity entry).

Keywords, quiet hours and per-channel levels stay on the device: keywords and quiet hours in `prefs.json`, channel levels in the local SQLite. None of them is sent anywhere.

The cost: a device that is offline learns about mentions only when it syncs. That is the same moment it could first show them.

## 2. Pipeline

```
NET_EVT_MESSAGE / NET_EVT_E2EE_MESSAGE (decrypted POST)
  └─ app_notify_on_message (src/ui/app/personal/app_notify.c)
       ├─ mention_hits_self      (ui/model/text/mentions.c)       @me, @my-group, @here/@channel/@everyone
       ├─ keyword_list_matches   (ui/model/personal/notify_rules.c)   whole-word, case-insensitive
       ├─ notify_decide          (ui/model/personal/notify_rules.c)   pure: level, mute, DND, focus, freshness
       ├─ Activity entry + red mention badge           (persisted in client DB v12)
       └─ os_notify_banner_for / _attention / _sound       (ui/platform/os_notify.c)
```

`notify_decide` takes a `NotifyInput` and returns three booleans:

| Output | Meaning |
| --- | --- |
| `counts_as_mention` | Red badge on the channel, and an Activity entry. |
| `should_alert` | OS banner, plus a Dock bounce or taskbar flash. |
| `should_sound` | The alert chime. |

**Personal** means a DM, `@you`, an @group you belong to, or one of your keywords.

The rules, in order:
1. Your own messages never notify.
2. The effective level is the channel's setting. *Default* means **All** for DMs and **Mentions** for channels.
3. A personal message always **counts**, even when the channel is muted or set to *Nothing*.
4. `@channel`, `@everyone` and `@here` count unless the channel is muted or set to *Nothing*. `@here` reaches you only while you are online.
5. Whether it **alerts**:
   - *Nothing* never alerts.
   - In a muted channel, only personal mentions alert; a muted DM stays quiet.
   - Otherwise, anything that counts alerts, and so does any message under *All*.
6. An alert is shown only when **all** of these hold:
   - the message is fresh (sent in the last 2 minutes, so a sync of old history stays silent);
   - desktop notifications are on;
   - Do Not Disturb is off;
   - you are not already looking at that channel in a focused window.

## 3. Mentions

`mention_scan` finds:
- `@name` and `#channel` tokens that start at a word boundary (so `ana@example.com` is not a mention);
- name characters `[A-Za-z0-9._-]`, at most 32 per name.

It ignores:
- anything inside `` `code` ``;
- trailing `.` and `-` (as in "ping @ana.").

**Autocomplete** (`mention_query_at`, `app_mention_suggestions`) runs when you type `@` or `#`. It suggests, fuzzy-ranked:
- people;
- @groups;
- `@here`, `@channel` and `@everyone`;
- channels.

Ranking order: exact match, then prefix, then word-start subsequence, then any subsequence; shorter names win ties. `Tab` or `Enter` accepts the suggestion and `Esc` dismisses it.

**@groups** are directory data, like channel names: anyone can see a group's members (`USER_GROUP`). A group mention reaches you when you are one of its members.

## 4. Activity view

- Each mention, keyword hit, thread reply to your message and reaction to your message becomes an Activity entry, in a ring of the 200 most recent. Replies and reactions in muted channels are left out. Each entry holds:
  - the message, channel and author ids;
  - the kind;
  - a 200-byte preview.
- Entries are stored in the client database (`activity` table, schema v12). The database is encrypted at rest like the rest of it.
- Opening an entry jumps to the message. Opening a channel marks its entries read and clears its mention badge.
- The sidebar's **Activity** row shows the unread count. The window's Dock badge is the sum, across workspaces, of unread mentions plus unread direct messages.

## 5. Per-channel settings, mute and keywords

- **Per channel** (bell button in the channel header):
  - level: *Default*, *Every message*, *Mentions only* or *Nothing*;
  - **Mute**: no unread badge, no sound; personal mentions still count and alert.
  - Stored in `channel_prefs(channel_id, notify_level, is_muted)`.
- **Keywords** (Settings → Notifications): comma-separated, at most 16 of up to 32 bytes each. Matching is case-insensitive (ASCII) on word boundaries, so `deploy` does not match `redeployed`.

## 6. Do Not Disturb and presence

DND is active when either of these holds:
- **Snooze** is on: 30 min, 1 h, 2 h or 8 h from the status dialog, or 1 h from the tray menu;
- **Quiet hours** are on, and the local time is inside the window. A window may span midnight (22:00–08:00); an empty window (start = end) is never quiet.

It is stored as `dnd_until_s`, `quiet_hours`, `quiet_start_min` and `quiet_end_min` in `prefs.json`, and evaluated by `dnd_is_active` in local time.

While DND is active:
- notifications still **count**: badge and Activity entries keep working;
- nothing makes a sound or shows a banner.

**Presence:**
- **Choosing a status:** the status dialog sets *Active*, *Away* or *Do not disturb*. With several devices, the hub shows DND if any device is DND, and Away only if every device is away.
- **Automatic away:** after the idle timeout (5, 10, 15, 30 or 60 minutes, or never; default 10) without input, the client sends AWAY. The timeout uses the **system-wide** idle time (sources in §7), so typing in another app counts as activity. Where the desktop does not report it, only input to the Clack window counts. Any input sets you back to your chosen presence.
- **Emoji status:** a shortcode plus text, with a "clear after" choice (30 min, 1 h, 4 h, today, this week, never). The hub stores the expiry and clears the status itself, so it disappears even when every device is offline.

## 7. OS integration (`src/ui/platform/os_notify.c`)

One `OsNotify` per window, owned by `workspaces.c` and lent to every workspace. Everything is best effort: a missing helper or tray does nothing and never fails the app.

| Feature | macOS | Linux | Windows |
| --- | --- | --- | --- |
| Banner | `osascript` (`display notification`) | `notify-send` | native toast (`Windows.UI.Notifications`, `src/platform/plat_toast_win.c`) |
| Dock / taskbar badge | `NSApp.dockTile.badgeLabel` via the Objective-C runtime | tray tooltip | red dot on the taskbar button (`ITaskbarList3::SetOverlayIcon`), count in its description and in the tray tooltip |
| Banner click | no callback | no callback | opens the message in the clicked toast (`plat_toast` → `OS_NOTIFY_ACTION_OPEN_TARGET` → `app_jump_to_message`) |
| Attention | Dock bounce (`SDL_FlashWindow`) | taskbar urgency hint | taskbar flash |
| Tray / menu bar | SDL3 tray: Show Clack, Do Not Disturb (1 h), Quit | same | same |
| Sound | synthesized two-note chime through SDL3 audio (no files) | same | same |
| Idle (auto Away) | `CGEventSourceSecondsSinceLastEventType` | Wayland `ext-idle-notify-v1` (Sway, Hyprland and others), then Mutter IdleMonitor or `org.freedesktop.ScreenSaver` over D-Bus, then X11 XScreenSaver (X11 sessions only) | `GetLastInputInfo` |

The SDL3 tray is a StatusNotifierItem on Linux (it needs a desktop with an SNI host, such as KDE or GNOME with the AppIndicator extension) and a notification-area icon on Windows.

**Windows toasts.** They are plain C over the WinRT COM interfaces, with no C++/WinRT and no helper process.
- **Identity:** Windows needs an app ID to show a toast. At startup Clack writes `HKCU\Software\Classes\AppUserModelId\Clack.Client` with its name and the path of `clack.png` next to `clack.exe`. The portable `.zip` therefore works without a Start-menu shortcut. The installers remove the key on uninstall.
- **Clicks:** each toast remembers its own message. Windows reports the click on another thread, which only posts a window message; the main thread then opens the target. A minimized window is restored first.
- **Notification center:** a toast that was not clicked stays there and still opens its message. Clack removes its toasts when it quits, because a click could no longer reach it.
- **Failure:** if Windows has no notification service, Clack logs one warning and shows no banners. The badge, the taskbar flash and the sound still work.

**Security of the banner helper.** Message text is attacker-controlled, so the helpers are run without a shell:
- `posix_spawnp` with an argv array (`plat_spawn`): no shell, no string building. Windows uses no helper process at all.
- The AppleScript is a fixed `on run argv … end run`. Title and body arrive as `argv` items, never as script source.
- `notify-send` gets `--` before its positional arguments.
- On Windows, title and body are escaped before they go into the toast's XML (`plat_toast_xml`), so a message cannot add images, buttons or links to it.
- Text is cleaned first (`notify_clean_banner_text`): invalid UTF-8 gives an empty banner, bidi controls and combining-mark floods are removed (`unicode_sanitize`), C0/C1 control characters are dropped and the length is capped. A leading `-` becomes `‐` (U+2010), so it can never be read as an option.
- Banners are rate-limited to one per second. Finished helper processes are reaped every frame.
- With **Show message previews** off, the banner says only "New message".

Tray callbacks run on the main thread and only record an action. They wake the event loop, and `workspaces_tick` applies the action, so no state is touched from a callback.

## 8. Settings (Settings → Notifications)

| Setting | Default |
| --- | --- |
| Desktop notifications | on |
| Sounds | on |
| Dock badge | on |
| Message previews in banners | on |
| Quiet hours | off (22:00–08:00) |
| Away after idle | 10 min |
| Keywords | none |
| @groups | create, edit and delete the groups you own |

## 9. Tests

| Test | What it checks |
| --- | --- |
| `tests/unit/test_mentions.c` | The scanner, autocomplete queries, ranking, and who a message reaches. |
| `tests/unit/test_dnd_schedule.c` | Quiet hours across midnight, snooze, `HH:MM` parsing, keywords, and every branch of `notify_decide`. |
| `tests/unit/test_os_notify.c` | Banner text cleaning, helper arguments, and the escaping and size limits of the toast XML. |
| `tests/integration/test_toast_win.c` | Windows only: a click on another thread reaches the main thread with the right message, and showing toasts through the real API where the session has a notification service. |
| `tests/integration/test_part15.c` | Presence aggregation across two devices of one account, @groups, and mention routing to both of a user's devices through a live hub. |

## 10. Known limits

- Replies and reactions create an Activity entry only when your original message is in the loaded part of the channel or in the open thread.
- Clicking a banner opens the message on Windows only. The macOS and Linux helpers (`osascript`, `notify-send`) report no clicks.
- On Windows, a click opens the message in the workspace that is active at that moment. With several workspaces, that can be the wrong one.
- Windows toasts have not been checked by eye on a Windows desktop yet. If Clack crashes, its toasts stay in the notification center and clicking them does nothing.
- The Windows taskbar badge is a dot, without the number. Linux has no taskbar badge; the count is in the tray tooltip.
