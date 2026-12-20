# `src/ui/model/settings/` Notes

Settings saved on this device: preferences, workspaces and the account file.

## `account_file.c`
- `static bool account_ipv6_is_valid(StrSlice host) {` — An IPv6 literal (without brackets): hex digits, ':' and at most one "::" shape is left to getaddrinfo; we only bound the alphabet and length. An embedded IPv4 tail ("::ffff:1.2.3.4") is allowed. No zone ids ('%').
- `static bool account_host_is_valid(StrSlice host) {` — Hostnames and IPv4 literals (letters, digits, '.' and '-'), or an IPv6 literal. Neither can contain '/' or form a path.
- `static bool account_port_parse(StrSlice text, uint16_t *out_port) {` — 1-65535, digits only (no sign, no spaces, at most 5 digits).
- `const char *close = memchr(text.ptr, ']', text.len);` — "[v6]:port": the brackets are mandatory around an IPv6 literal.
- `return false;` — "[name]:port" is not an IPv6 literal.
- `return false;` — A bare IPv6 literal is ambiguous: use brackets.
- `static StrSlice account_next_line(StrSlice *rest) {` — The next line of `*rest` (without its '\n'), advancing past it.
- `return false;` — Anything after the second line: not our file.
- `memcpy(ref.user_name, name.ptr, name.len);` — proto_user_name_is_valid bounds it.
- `return ERR_INVALID_ARG;` — Checked before reading: never load a huge file.
- `char host[NET_MAX_HOST_BYTES + 1];` — One cache per (account, server): ids from different hubs must never mix. Behind the "clack-" prefix, the validated parts cannot form "..". IPv6 colons become '_' (':' is not allowed in Windows file names).

## `account_file.h`
- `#define ACCOUNT_FILE_NAME      "last-account"` — Which account Clack opens when it starts: the last one that signed in. The file ("last-account" in the user data directory) holds two lines,
- `#define ACCOUNT_FILE_NAME      "last-account"` — alice chat.example.org:7200
- `#define ACCOUNT_FILE_NAME      "last-account"` — and nothing else. A user name and a server address are not secrets (both show in the app to everyone on that server); the session token stays in the OS keychain. The file is treated as untrusted input on load: every field is validated exactly like the command line's --name and --server.
- `bool account_endpoint_parse(StrSlice text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *out_p...` — "host:port" (a hostname or IPv4 literal: letters, digits, '.', '-') or "[v6]:port" (an IPv6 literal in brackets), with a port 1-65535. Whitespace around it is ignored. The host is stored without brackets. False leaves outputs alone.
- `#define ACCOUNT_ENDPOINT_MAX_BYTES (NET_MAX_HOST_BYTES + 9u)` — The canonical text of an endpoint: "host:port" or "[v6]:port".
- `bool account_file_parse(StrSlice contents, AccountRef *out_ref);` — The file's contents. Parse is strict: exactly two valid lines (a final newline is optional). Format writes the canonical form.
- `ErrCode account_file_load(const char *path, AccountRef *out_ref);` — ERR_NOT_FOUND when there is no file; ERR_INVALID_ARG when it is not valid.
- `ErrCode account_file_save(const char *path, const AccountRef *ref);` — Writes a temporary file, then renames it over `path`: a crash never leaves a half-written file.
- `ErrCode account_db_path(const char *data_dir, const AccountRef *ref, char *out, size_t cap);` — The local history file of an account on a server, inside data_dir (which ends with a path separator, as SDL_GetPrefPath returns it). Name and host are validated, so neither can contain '/' or form "..".

## `prefs.c`
- `static bool prefs_parse_notify_key(StrSlice k, StrSlice json, size_t *pos, UiPrefs *prefs, bo...` — Part 15 keys. *out_handled is false for a key this does not know.
- `} else if (str_equals(k, str_from_cstr("theme"))) {` — Parsed above.
- `char safe_keywords[UI_NOTIFY_KEYWORDS_MAX];` — Keywords are free text: quotes, backslashes and control characters are dropped rather than escaped (the parser never needs them back).
- `char contents[PREFS_MAX_BYTES];` — Sized for the longest possible file (URL and keywords at their caps).

## `prefs.h`
- `#define UI_ZOOM_MIN_PCT       75u` — Local user preferences (Part 11): selected VS Code theme, font zoom, message density, and reduced-motion accessibility setting. Stored as a small bounded JSON file (`prefs.json`) in `--data-dir`.
- `#define UI_NOTIFY_KEYWORDS_MAX 400u` — Comma-separated (ui/model/personal/notify_rules.h caps the list).
- `bool link_unfurling;` — Opt-in client-side OpenGraph previews (Part 12; off by default).
- `bool read_receipts;` — Part 14A: send our read cursor to channel members and show theirs ("Seen by"). Off by default: without it the hub only relays our cursor to our own devices.
- `bool translate_enabled;` — Part 14B: strictly opt-in message-level translation (off by default).
- `bool notify_desktop;` — Part 15: notifications (all local).
- `bool notify_desktop;` — OS banners.
- `bool notify_badge;` — Dock / taskbar badge and the tray count.
- `bool notify_previews;` — Message text inside banners (off: "New message").
- `uint16_t quiet_start_min;` — Minute of the day (local time).
- `uint32_t dnd_until_s;` — Manual snooze, Unix seconds; 0 = none.
- `uint32_t idle_minutes;` — Away after this long without input; 0 = never.
- `char default_mic[UI_DEVICE_NAME_MAX];` — Part 19: Audio/Video defaults, background blur, opt-in local captions & calendar.
- `bool update_checks;` — Part 22: opt-in update checks (they reveal this IP to the update host), an optional self-hosted mirror for the signed manifest, and the UI language ("" follows the system locale).

## `workspace.c`
- `static StrSlice ws_next_line(StrSlice *rest) {` — Small parsers
- `static StrSlice ws_next_token(StrSlice *rest) {` — The next space-separated token (exactly one space between tokens).
- `value = value * 10u + (uint64_t)(text.ptr[i] - '0');` — 19 digits cannot overflow.
- `bool workspace_entry_is_valid(const WorkspaceEntry *e) {` — Entries
- `StrSlice name = rest;` — The remainder: workspace names may hold spaces.
- `return false;` — Every field is present: "-" or the full identity.
- `int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const...` — List
- `return -1;` — Not known yet: nothing to compare.
- `return false;` — Invalid, duplicate, or too many.
- `return ERR_INVALID_ARG;` — Checked before reading.
- `static char buf[WORKSPACE_FILE_MAX_BYTES];` — UI thread only.
- `static char contents[WORKSPACE_FILE_MAX_BYTES];` — UI thread only.
- `bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDEN...` — Identity and tiles
- `static size_t ws_take_initials(const char *text, char out[8]) {` — Up to two initials: the first alphanumeric of each of the first two words.
- `at_word_start = true;` — Any separator (or a non-ASCII letter) starts a word.
- `bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite) {` — Invite links
- `is_ok = str_equals(query, str_from_cstr("tls=1")) || str_equals(query, str_from_cstr("tls=0"));` — The only option: tls=1 (or tls=0). Anything else is not our link.

## `workspace.h`
- `#define WORKSPACE_MAX              9u` — Part 13: the workspaces a client window keeps open (pure logic: no SDL window, no network). Persisted as "workspaces" in the user data directory:
- `#define WORKSPACE_MAX              9u` — clack-workspaces v1 alice chat.example.org:7200 1 42 0123abcd...(32 hex) Acme Corp alice [::1]:7300 0 0 -
- `#define WORKSPACE_MAX              9u` — i.e. user, endpoint, TLS flag, user id (0 = not signed in yet), the hub's identity fingerprint (32 hex, '-' = not seen yet) and the workspace name. No password, token, key or invite code is ever written here: secrets stay in the OS keychain under each account's own namespace.
- `#define WORKSPACE_MAX              9u` — Partitioning: one workspace is one (hub identity, user id). Two entries may never name the same pair, so no two sessions can share a database, keychain item, media cache or search index.
- `uint64_t user_id;` — 0 until the first WELCOME.
- `char identity_hex[WORKSPACE_IDENTITY_HEX + 1];` — "" until the hub is pinned.
- `char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];` — From WORKSPACE_INFO; may be "".
- `typedef struct {` — A clack://invite/<host:port | [v6]:port>/<CODE>[?tls=1] link. The code is SECRET until used: callers wipe this struct when done.
- `char code[RESET_CODE_CHARS + 1];` — Canonical (normalized) form.
- `bool workspace_list_parse(StrSlice contents, WorkspaceList *out_list);` — --- File ------------------------------------------------------------------- Strict: the magic line, then 0..WORKSPACE_MAX valid entries (each checked like command-line input), no duplicates.
- `ErrCode workspace_list_load(const char *path, WorkspaceList *out_list);` — ERR_NOT_FOUND when there is no file. Never reads more than the cap.
- `ErrCode workspace_list_save(const char *path, const WorkspaceList *list);` — Temporary file + rename.
- `int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const...` — --- Membership --------------------------------------------------------------- Index of the entry for (user, host, port), or -1.
- `int32_t workspace_list_find_identity(const WorkspaceList *list, const char *identity_hex, uin...` — Index of the entry signed in as user_id on the hub with this identity, or -1.
- `ErrCode workspace_list_upsert(WorkspaceList *list, const WorkspaceEntry *entry, uint32_t *out...` — Adds or updates `entry` (matched by endpoint and user). ERR_ALREADY_EXISTS when another entry already is this (identity, user id): the same account reached through a second address. ERR_LIMIT_REACHED when full.
- `bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDEN...` — "ab12 cd34 ..." (auth_identity_fingerprint) -> 32 lowercase hex digits.
- `void workspace_initials(const char *name, const char *fallback, char out[8]);` — One or two capital letters for a tile: initials of the first two words of `name` (ASCII letters/digits), else of `fallback` (a host). Never empty.
- `bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite);` — --- Invite links ------------------------------------------------------------
