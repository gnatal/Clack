# `src/ui/model/personal/` Notes

Per-user message state and rules.

## `bookmarks.c`
- `typedef struct {` — Personal Sync Binary Codec (v1)

## `bookmarks.h`
- `#define BOOKMARKS_MAX_COUNT            64u` — Pure, SDL-free Saved Items ("Later") table and personal sync binary codec (Part 14B). Packs both BookmarkTable and ReminderTable into a bounded payload that is sealed client-side before travelling via PACKET_BOOKMARK_SYNC.
- `ErrCode personal_sync_encode(const BookmarkTable *bm, const ReminderTable *rem,` — Encodes both tables into a compact big-endian binary blob for client-side AEAD sealing (PACKET_BOOKMARK_SYNC).

## `notify_rules.c`
- `return minute_of_day >= start || minute_of_day < end;` — Spans midnight.
- `size_t colon = text.len - 3u;` — "H:MM" or "HH:MM".
- `return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || notify_is_digit(c) || c == '_' ||` — Bytes >= 0x80 belong to multi-byte UTF-8 letters: treat them as word characters.
- `bool is_personal = in->is_dm || (in->mention_hits & (MENTION_HIT_DIRECT | MENTION_HIT_GROUP))...` — Personal: written to us, naming us, our group, or a word we watch. These still count (badge, Activity) through a mute and "Nothing"; they still alert through a mute, but "Nothing" means no alerts at all.
- `bool wants_alert = in->is_muted ? (is_personal && !in->is_dm)` — A muted DM stays quiet.
- `static size_t notify_utf8_len(unsigned char lead) {` — Bytes in the UTF-8 sequence that starts with `lead` (input is valid UTF-8).
- `char text[NOTIFY_CLEAN_SCRATCH_BYTES];` — Bidi controls (which can make a banner read differently from the message) and combining-mark floods go first, as in the chat view.
- `memcpy(out, "\xE2\x80\x90", 3);` — U+2010 HYPHEN
- `bool is_c1 = len == 2 && p[0] == 0xC2u && p[1] <= 0x9Fu;` — U+0080..U+009F
- `memcpy(&out[n], p, len);` — Fits: limit - start <= cap - 1 - (prefix bytes).

## `notify_rules.h`
- `typedef enum {` — Who gets told about a new message, and how (Part 15). Pure logic, unit tested in tests/unit/test_dnd_schedule.c. The client decides everything locally after decrypting: the hub never learns who was mentioned.
- `typedef enum {` — Per-channel setting. DEFAULT means ALL for direct messages and MENTIONS for channels.
- `typedef struct {` — Do Not Disturb: a manual snooze and/or daily quiet hours (local time).
- `uint16_t quiet_start_min;` — Minute of the day, 0..1439.
- `uint16_t quiet_end_min;` — Exclusive; before start = spans midnight.
- `int64_t snooze_until_ms;` — Wall clock; 0 = not snoozed.
- `bool dnd_quiet_hours_contain(uint16_t start_min, uint16_t end_min, int32_t minute_of_day);` — start == end is an empty window (never quiet), not a full day.
- `bool dnd_parse_time(StrSlice text, uint16_t *out_minute);` — Parses "HH:MM" (24 h).
- `#define NOTIFY_MAX_KEYWORDS      16u` — Keyword alerts: up to 16 words or phrases, matched case-insensitively (ASCII) on word boundaries.
- `bool keyword_list_parse(StrSlice csv, KeywordList *out);` — Comma-separated; blanks trimmed, empties skipped, duplicates dropped. False when a keyword is too long, there are too many, or it is not UTF-8.
- `uint32_t mention_hits;` — MentionHit bits (ui/model/text/mentions.h).
- `bool is_dnd;` — Presence DND, snooze or quiet hours.
- `bool is_viewing;` — The window has focus and shows this channel.
- `bool is_fresh;` — Sent moments ago (not history being synced).
- `bool counts_as_mention;` — Red badge and an Activity entry.
- `bool should_alert;` — OS notification (and Dock bounce).
- `#define NOTIFY_BANNER_TITLE_BYTES 96u` — Text for an OS notification banner (Part 15, moved here in Part 17 so it is unit tested). Message text is hostile, and on Linux and macOS it is handed to a helper program as one argv element (never through a shell): invalid UTF-8 gives an empty string; unicode_sanitize() first (bidi controls, combining-mark floods); C0/C1 control characters are dropped, newlines and tabs become spaces; at most cap-1 bytes, cut on a character boundary, always terminated; a leading '-' becomes U+2010 so the helper never reads an option.

## `pins.c`
- `table->entries[index] = table->entries[table->count - 1u];` — Order is rebuilt when listing.
- `uint32_t at = n;` — Insertion sort: at most PINS_MAX_PER_CHANNEL entries.

## `pins.h`
- `#define PINS_MAX_PER_CHANNEL 100u` — Pinned messages known to this client (Part 14A). Pure and SDL-free. Mirrors the hub: rebuilt from PIN_UPDATE packets on every bootstrap and kept current by live ones. Fixed-size: the hub caps pins per channel at PINS_MAX_PER_CHANNEL, and the table as a whole at PINS_MAX_TOTAL (extra pins beyond that are not shown until others are removed).
- `bool pins_apply(PinTable *table, const PinEntry *pin, bool is_pinned);` — Adds/updates (is_pinned) or removes a pin. True when the table changed.
- `uint32_t pins_list(const PinTable *table, uint64_t channel_id, PinEntry *out, uint32_t cap);` — The channel's pins, most recently pinned first. Returns how many were written.
- `void pins_clear_channel(PinTable *table, uint64_t channel_id);` — Forget a channel we left.

## `receipts.h`
- `#define RECEIPTS_MAX_ENTRIES 1024u` — Opt-in read receipts (Part 14A). Pure and SDL-free. Holds the read cursors other members chose to share (the hub only relays shared ones). Nothing is shown, and our own cursor is never shared, unless the "Send & show read receipts" preference is on.
- `bool receipts_apply(ReceiptTable *table, const ReceiptEntry *entry);` — Stores (or replaces) a member's cursor. True when the table changed.
- `void receipts_remove(ReceiptTable *table, uint64_t channel_id, uint64_t user_id);` — Forget one member's cursor (they left the channel).
- `uint32_t receipts_seen_by(const ReceiptTable *table, uint64_t channel_id, uint64_t message_id,` — Users other than `self_user_id` whose cursor has reached `message_id` in the channel, in table order. Returns how many were written.

## `reminders.c`
- `static bool reminder_status_is_valid(uint8_t raw) {` — Table management
- `static char rem_lower(char c) {` — Natural time parser (pure, strict overflow & bounds checks)
- `static StrSlice rem_next_token(StrSlice s, size_t *pos) {` — Reads a word/token ending at whitespace (advances *pos).
- `static bool rem_parse_clock_token(StrSlice tok, int *out_hour, int *out_min) {` — Parses H, H:MM, Ham, Hpm, H:MMam, H:MMpm.
- `size_t ampm_look = look;` — Handle optional space before am/pm like "9 am".
- `struct tm check = {0};` — Reject calendar overflows like 2026-02-30 by verifying round-trip fields.

## `reminders.h`
- `#define REMINDERS_MAX_COUNT     64u` — Pure, SDL-free reminder table and natural-time parser (Part 14B). Used by /remind commands and "Remind me about this" actions.
- `uint64_t channel_id;` — 0 if created standalone via /remind.
- `uint64_t message_id;` — 0 if created standalone via /remind.
- `int64_t fire_at_ms;` — Wall clock ms.
- `int64_t created_at_ms;` — Wall clock ms.
- `StrSlice text;` — Slice into original input buffer (trimmed, valid UTF-8).
- `uint32_t reminders_check_due(ReminderTable *table, int64_t now_wall_ms);` — Transitions any REMINDER_PENDING with fire_at_ms <= now_wall_ms to REMINDER_DUE. Returns the number of reminders that transitioned to DUE.
- `int64_t reminders_next_fire_wall_ms(const ReminderTable *table);` — Earliest fire_at_ms among REMINDER_PENDING entries, or 0 when none are pending.
- `int64_t reminder_tomorrow_9am_ms(int64_t now_wall_ms);` — Returns tomorrow at 09:00:00 local time in wall-clock milliseconds.
- `bool reminder_parse_time(StrSlice input, int64_t now_wall_ms, int64_t *out_fire_at_ms,` — Parses a natural-time prefix at the start of `input` (after trimming leading whitespace): "in <N>s|m|h|d" (or sec/min/hour/day words) "tomorrow" / "tomorrow at <H[:MM][am|pm]>" "YYYY-MM-DD HH:MM" Sets *out_fire_at_ms and *out_rest (remaining text after the time token).
- `bool reminder_is_command(StrSlice input);` — True when trimmed input begins with "/remind" followed by end or whitespace.
- `bool reminder_parse_command(StrSlice input, int64_t now_wall_ms, ReminderParsed *out);` — Parses "/remind me <time_spec> <text>" with strict UTF-8, overflow, and 1..REMINDER_MAX_TEXT_BYTES bounds checks.

## `typing.c`
- `for (uint32_t i = index + 1u; i < table->count; i++) {` — Keep arrival order (the line lists people oldest first).
- `static size_t typing_utf8_floor(const char *text, size_t len) {` — Length of `text[0..len)` without a trailing incomplete UTF-8 sequence.

## `typing.h`
- `#define TYPING_MAX_ENTRIES      32u` — Typing indicators (Part 14A). Pure and SDL-free: callers pass a monotonic clock. The table is fixed-size (no allocation) and only ever holds peers the hub said are typing; entries expire on their own, or as soon as that person's message arrives.
- `#define TYPING_MAX_ENTRIES      32u` — Idle cost: typing_next_deadline() is -1 when the table is empty, so the main loop keeps blocking with no timeout (0% CPU) unless someone types.
- `int64_t last_sent_ms;` — Our own throttle: when we last told the hub we are typing, and where.
- `void typing_on_peer(TypingTable *table, uint64_t channel_id, uint64_t user_id, int64_t now_ms);` — Someone (not us) is typing: (re)starts their TYPING_EXPIRE_MS timer. When full, the entry closest to expiry is replaced.
- `bool typing_on_message(TypingTable *table, uint64_t channel_id, uint64_t user_id);` — Their message arrived (or they left): stop showing them at once. True when an entry was removed.
- `bool typing_expire(TypingTable *table, int64_t now_ms);` — Drops expired entries. True when anything changed (redraw).
- `int64_t typing_next_deadline(const TypingTable *table);` — Earliest expiry, or -1 when nothing is shown.
- `uint32_t typing_users_in(const TypingTable *table, uint64_t channel_id, uint64_t *out_user_id...` — Who is typing in a channel, oldest first. Returns how many were written.
- `bool typing_should_send(TypingTable *table, uint64_t channel_id, int64_t now_ms);` — Our keystroke in `channel_id`: true when a TYPING packet should go out now (at most one per TYPING_SEND_INTERVAL_MS per channel). Records the send.
- `void typing_on_own_send(TypingTable *table);` — We sent our message: the next keystroke may announce typing again at once.
- `size_t typing_format_line(const char *const *names, uint32_t name_count, char *out, size_t cap);` — "Alice is typing…", "Alice and Bob are typing…", "Alice, Bob and Carol are typing…", "Several people are typing…". Empty string for zero names. Always NUL-terminates (truncating on a UTF-8 boundary). Returns the length.

## `unread.c`
- `if (window->has_older && first_id != 0 && watermark + 1u < first_id) {` — The first unread message was not loaded: a divider here would lie.
- `size_t start = (current < count) ? current : (is_forward ? count - 1u : 0u);` — Start just past the open channel; with none open, at the near end.

## `unread.h`
- `#define UNREAD_NO_DIVIDER SIZE_MAX` — Unread bookkeeping (Part 14A): the "New messages" divider, "Mark unread from here" and cycling through unread channels. Pure and SDL-free.
- `size_t unread_divider_index(const MessageWindow *window, uint64_t watermark, uint64_t self_us...` — Window row the red "New messages" divider sits above: the first confirmed message newer than `watermark` (the last read id when the channel was opened) written by someone else. UNREAD_NO_DIVIDER when there is none, or when the first unread message lies above the loaded slice (has_older and the watermark is older than the first loaded row).
- `uint64_t unread_cursor_for_mark_unread(uint64_t message_id);` — The read cursor that makes `message_id` the first unread message. Message ids are hub-global and strictly increasing, so "everything before it" is id - 1. 0 for id 0.
- `size_t unread_next_channel(const uint32_t *unread_counts, size_t count, size_t current, bool...` — Next channel (cyclic, skipping `current`) whose unread count is non-zero, walking forward or backward. `current` may be SIZE_MAX (no channel open). Returns SIZE_MAX when no other channel has unread messages.
- `bool unread_divider_is_above(size_t divider_index, size_t first_visible);` — True when the divider row is above the visible rows [first_visible, ...): the user has scrolled past it, so the "Jump to first unread" pill shows.
