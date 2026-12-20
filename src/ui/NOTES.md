# `src/ui/` Notes

Each folder has its own `NOTES.md` with the notes for its files.

| Folder | What it holds |
|---|---|
| [app/](app/NOTES.md) | App state, startup, per-frame tick and event dispatch, plus features that span the whole window |
| [app/input/](app/input/NOTES.md) | Turns clicks, keys and text input into actions, including dialog submission |
| [app/messaging/](app/messaging/NOTES.md) | Writing, sending, forwarding and translating messages, with their media and emoji |
| [app/channels/](app/channels/NOTES.md) | Channels, group membership, shared docs and search |
| [app/account/](app/account/NOTES.md) | Sign-in, profile, account security and end-to-end encryption state |
| [app/personal/](app/personal/NOTES.md) | The user's own tools: notifications, reminders, later, scheduled messages and their sync |
| [app/calls/](app/calls/NOTES.md) | Calls and huddles |
| [app/admin/](app/admin/NOTES.md) | Admin console behaviour, roles and reports |
| [model/text/](model/text/NOTES.md) | Text editing, parsing, selection and lookup |
| [model/tables/](model/tables/NOTES.md) | In-memory tables of users, channels, messages and media |
| [model/sync/](model/sync/NOTES.md) | Conflict-free data types behind shared canvases and lists |
| [model/personal/](model/personal/NOTES.md) | Per-user message state and rules |
| [model/navigation/](model/navigation/NOTES.md) | Getting around: sidebar sections, bookmarks bar, quick switcher, links and pop-out windows |
| [model/layout/](model/layout/NOTES.md) | Caches and list maths used while laying out a frame |
| [model/settings/](model/settings/NOTES.md) | Settings saved on this device: preferences, workspaces and the account file |
| [theme/](theme/NOTES.md) | Runtime colours and the VS Code theme importer |
| [render/](render/NOTES.md) | Window layout and drawing: Clay glue, text, glyphs and GPU output |
| [platform/](platform/NOTES.md) | UI-side OS integration: notifications and accessibility |
| [components/chat/](components/chat/NOTES.md) | Message feed, composer, emoji picker and threads |
| [components/navigation/](components/navigation/NOTES.md) | Activity bar, sidebar and channel header |
| [components/panels/](components/panels/NOTES.md) | Side panels and bars shown next to or above the feed |
| [components/settings/](components/settings/NOTES.md) | Settings dialog, one file per tab, plus the account views it shares |
| [components/dialogs/](components/dialogs/NOTES.md) | Dialogs and full-window screens |
| [components/widgets/](components/widgets/NOTES.md) | Small controls reused by other components |
