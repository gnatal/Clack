# `src/ui/model/tables/` Notes

In-memory tables of users, channels, messages and media.

## `avatar_table.c`
- `static AvatarEntry *avatar_table_victim(AvatarTable *table) {` — A free slot, else the least recently drawn one not drawn this frame. Loads in flight are recycled too: their result simply finds no entry.

## `avatar_table.h`
- `#define AVATAR_TABLE_CAPACITY 512u` — Avatar textures the UI has loaded (Part 5), keyed by the content digest of the rendition. Keying by digest is the whole cache-invalidation story: a user who changes their avatar announces a new digest, which is a new entry here (and a new file in the disk cache), while every user whose digest is unchanged keeps hitting the entry they already have. Nothing is ever downloaded twice for the same picture, and an old picture can never be shown for a new digest.
- `#define AVATAR_TABLE_CAPACITY 512u` — Pure logic: textures are opaque and released through a callback, so this is unit tested without a GPU. Capacity is fixed; when it is full, the entry drawn least recently (and not this frame) is recycled.
- `AVATAR_STATE_NONE,` — Known, nothing requested (or recycled).
- `AVATAR_STATE_LOADING,` — A worker is reading/decoding it.
- `AVATAR_STATE_FETCHING,` — Downloading from the hub.
- `AVATAR_STATE_READY,` — Texture set.
- `uint32_t px;` — Side to decode at (set by the app when it requests it).
- `AvatarEntry *items;` — AVATAR_TABLE_CAPACITY slots (heap), allocated lazily on the first `avatar_table_get`.
- `AvatarEntry *avatar_table_get(AvatarTable *table, const AvatarRef *ref);` — Finds the entry for `ref`, or creates it (state NONE), recycling the least recently drawn entry when full. NULL for an invalid ref, or when every entry was drawn this frame.
- `void avatar_table_set_texture(AvatarTable *table, AvatarEntry *entry, void *texture);` — Takes ownership of `texture` (replacing any previous one) and marks READY.
- `void avatar_table_clear(AvatarTable *table);` — Releases every texture and forgets every entry (e.g. renderer reset).

## `directory.c`
- `*dir = fresh;` — Tables are allocated by the first insert.
- `static size_t dir_user_lower_bound(const Directory *dir, uint64_t id) {` — Users (sorted by id)
- `static size_t dir_user_lower_bound(const Directory *dir, uint64_t id) {` — Index of the first user with id >= `id`.
- `memcpy(out, text.ptr, text.len);` — An empty slice may carry a NULL ptr.
- `return text.len == 0 || memcmp(held, text.ptr, text.len) == 0;` — ptr may be NULL when empty.
- `bool is_extras_fill = profile->revision == user->profile_rev && profile->extras != NULL && !u...` — The local DB keeps no extras, so the hub's copy of the same revision still fills them in once after a restart.
- `return ERR_OK;` — Stale or repeated: nothing to do.
- `int32_t dir_channel_index(const Directory *dir, uint64_t id) {` — Channels (sorted by name; at most DIR_MAX_CHANNELS so scans are cheap)
- `return ERR_INVALID_ARG;` — A DM never turns into a #channel.
- `kept = dir->channels[existing];` — Renamed: re-insert in sorted position.
- `static ErrCode dir_insert_unnamed(Directory *dir, uint64_t id, DirChannel **out_channel) {` — Empty names sort first: DMs and group DMs sit at the front, in arrival order.
- `return ERR_INVALID_ARG;` — A #channel or group DM never turns into a DM.
- `static bool dir_member_less(const DirMembership *m, uint64_t channel_id, uint64_t user_id) {` — Memberships (sorted by channel, then user)

## `directory.h`
- `#define DIR_MAX_USERS       4096u` — The client's in-memory view of users, channels and memberships. Pure logic (no SDL) so it can be unit tested. Owned by AppState on the main thread.
- `#define DIR_MAX_USERS       4096u` — Part 22: tables start empty and grow on demand (core/grow.h) up to the DIR_MAX_* caps, instead of reserving all ~9 MB at start. Pointers returned by the dir_* functions stay valid only until the next insert into the same table (inserts keep tables sorted, may shift rows and may reallocate).
- `bool is_online;` — presence != PROTO_PRESENCE_OFFLINE.
- `bool is_deactivated;` — Part 15: the account was deleted; the name stays reserved.
- `uint64_t profile_rev;` — Part 5. Revision 0: no profile known; the UI shows the @name alone.
- `bool has_extras;` — Part 15: emoji status, pronouns, title, time zone, custom fields.
- `bool has_e2ee_key;` — Part 9: peer E2EE public key bundle and TOFU pin state.
- `bool is_guest;` — Part 16 (v15).
- `bool is_remote;` — A federated user ("name@peer").
- `uint64_t global_id;` — The id E2EE binds in shared channels.
- `ProtoRole role;` — Part 21 (v19): workspace role, from USER (MEMBER until known).
- `typedef struct {` — A profile to apply (texts validated by the caller, NUL-terminated).
- `const ProfileExtrasText *extras;` — Part 15; NULL = none known (e.g. from the local DB).
- `typedef enum {` — What dir_set_profile changed, so the app only refetches what it must.
- `typedef enum {` — Backfill state of one channel on the current connection.
- `CHANNEL_SYNC_IDLE,` — Not synced on this connection (yet).
- `CHANNEL_SYNC_IN_FLIGHT,` — A SYNC request is outstanding: never send a second.
- `CHANNEL_SYNC_DONE,` — Live messages flow; ids keep increasing.
- `char name[PROTO_MAX_NAME_BYTES + 1];` — Empty for direct messages.
- `uint64_t dm_peer_id;` — Direct messages: the other person (our own id for notes to self); 0 for a #channel. Shown by the peer's current name.
- `uint64_t last_message_id;` — Dedupe watermark: ids <= this are already stored.
- `uint64_t last_reaction_seq;` — Same for reaction changes (Part 4).
- `uint8_t notify_level;` — Part 15 (local only): NotifyLevel, mute, and unread mentions (red badge).
- `bool is_group_dm;` — Part 16 (v15), from the hub's CHANNEL (not stored locally).
- `bool is_group_dm;` — 3..9 fixed members, no name (shown by member names).
- `bool is_private;` — A #channel that is invite only (the lock icon).
- `bool is_archived;` — Read-only.
- `bool is_shared;` — Bridged with a federated hub.
- `uint64_t creator_id;` — 0 = the server (#general).
- `uint64_t docs_rev;` — Highest document op seq the hub has.
- `uint32_t member_epoch;` — Bumped whenever someone leaves.
- `uint64_t crypto_id;` — Shared channels: the id E2EE binds (else 0).
- `ProtoPostingPolicy posting_policy;` — Part 21 (v19): who may post, and the channel's managers.
- `DirUser *users;` — Sorted by id.
- `DirChannel *channels;` — Sorted by name (sidebar order).
- `bool is_key_notice_dismissed;` — On the membership, so it goes away with it and a member who joins later is not covered.
- `DirMembership *members;` — Sorted by (channel_id, user_id).
- `DirUser *dir_find_user_by_name(const Directory *dir, StrSlice name);` — Part 15: by exact @name (names are unique on a hub). Linear: for typed input and mentions, never per frame per row.
- `ErrCode dir_set_profile(Directory *dir, const DirProfile *profile, uint32_t *out_change);` — Applies a profile only if its revision is newer than the one held, so a late bootstrap copy never undoes a live change. *out_change (may be NULL) is a DirProfileChange mask. ERR_NOT_FOUND for an unknown user.
- `const char *dir_user_label(const DirUser *user);` — The name to show: the display name when set, else the user name.
- `ErrCode dir_set_e2ee_key(Directory *dir, uint64_t user_id, const E2eePublicBundle *bundle,` — Part 9: applies a verified signed E2EE public bundle with TOFU pinning. First valid key is pinned automatically. A different Ed25519 key later sets user->e2ee_key_changed = true and *out_key_changed = true (never silently overwrites the pin).
- `ErrCode dir_restore_e2ee_key(Directory *dir, uint64_t user_id, bool has_key,` — Restores persisted E2EE key + TOFU pin state from local storage on startup.
- `ErrCode dir_trust_e2ee_key(Directory *dir, uint64_t user_id);` — Explicitly trusts the peer's current announced Ed25519 key (clears warning).
- `ErrCode dir_upsert_channel(Directory *dir, uint64_t id, StrSlice name, DirChannel **out_chann...` — Inserts or renames; existing counters and sync state are kept.
- `ErrCode dir_upsert_dm(Directory *dir, uint64_t id, uint64_t peer_id, DirChannel **out_channel);` — Inserts a direct-message channel (or updates its peer); counters and sync state of an existing one are kept. DMs sort before named channels.
- `ErrCode dir_upsert_group_dm(Directory *dir, uint64_t id, DirChannel **out_channel);` — Part 16: inserts a group DM (no name; it sorts with the DMs). Counters and sync state of an existing one are kept; a #channel or DM never becomes one.
- `DirChannel *dir_find_dm(const Directory *dir, uint64_t peer_id);` — The direct messages with `peer_id`, or NULL.
- `int32_t dir_channel_index(const Directory *dir, uint64_t id);` — Index in sidebar order, or -1.
- `ErrCode dir_add_member(Directory *dir, uint64_t channel_id, uint64_t user_id);` — Duplicates are ignored.
- `size_t dir_channel_members(const Directory *dir, uint64_t channel_id, size_t *out_first);` — Members of a channel are members[*out_first .. *out_first + return).
- `void dir_remove_member(Directory *dir, uint64_t channel_id, uint64_t user_id);` — Part 10: someone left or was removed. Removing a non-member is not an error.
- `void dir_remove_channel(Directory *dir, uint64_t channel_id);` — Part 10: we left or were removed: the channel and its memberships go.
- `bool e2ee_needs_resync;` — Set when a user is restored from SQLite with `e2ee_key_changed = true` or when the in-memory locked-message buffer overflows, so accepting their new key triggers a filtered channel resync to recover placeholders from prior sessions.
- `uint64_t resync_author_id;` — Active filtered resync target on `DirChannel`: lets `app_e2ee_on_message` process redelivered `id <= resync_upto_id` messages for that peer in replace-only mode without affecting other members or advancing watermarks backwards. `pending_resync_author_id` queues a resync if an initial sync is already in flight.

## `emote_table.c`
- `static size_t emote_slot_for(const EmoteTable *table, StrSlice name) {` — Slot holding `name`, or the empty slot where it would go.
- `while (table->slots[slot] != 0) {` — The table is never more than 1/4 full, so an empty slot always exists.
- `return ERR_OK;` — Bootstrap and live broadcasts may overlap.
- `static void emote_rebuild_slots(EmoteTable *table) {` — Part 21: every slot again, after a removal or rename moved names.
- `return;` — Everything left is on screen: allow going over briefly.

## `emote_table.h`
- `#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)` — The hub's custom emotes as the UI knows them (Part 4): name, content digest, load state and the decoded frames as one GPU texture strip (frames side by side, EMOTE_DISPLAY_PX square each).
- `#define EMOTE_TABLE_BUDGET_BYTES ((size_t)48u * 1024u * 1024u)` — Pure logic: textures are opaque and released through a callback, so this is unit tested without a GPU (tests/unit/test_emote_table.c). Texture memory is bounded like MediaTable: past the budget, emotes not drawn this frame are released least recently used first and reloaded from the disk cache when they scroll back into view.
- `#define EMOTE_TABLE_SLOTS 2048u` — Hash slots for name lookup (power of two, > 2x EMOTE_MAX_COUNT).
- `EMOTE_STATE_NONE,` — Known, nothing requested (or texture evicted).
- `EMOTE_STATE_LOADING,` — A worker is reading/decoding it.
- `EMOTE_STATE_FETCHING,` — Downloading from the hub.
- `EMOTE_STATE_READY,` — Texture set.
- `void *texture;` — Strip of frame_count frames.
- `uint32_t frame_px;` — Side of one frame in the strip.
- `uint32_t total_ms;` — Sum of delays (0 for still images).
- `Emote *items;` — EMOTE_MAX_COUNT slots, in registration order (heap), allocated lazily on the first `emote_table_add`.
- `uint16_t *slots;` — Name hash -> index + 1 (0 = empty).
- `ErrCode emote_table_add(EmoteTable *table, uint64_t id, StrSlice name, const uint8_t sha256[A...` — Registers an emote announced by the hub. A repeat of a known id is a no-op; a name already used by another id, an invalid name or a full table is refused.
- `bool emote_table_remove(EmoteTable *table, uint64_t id);` — Part 21: an admin removed or renamed an emote (by id). Remove releases its texture; rename refuses a name another emote holds.
- `int32_t emote_table_find(const EmoteTable *table, StrSlice name);` — Index of an emote by name, or -1.
- `void emote_table_set_texture(EmoteTable *table, Emote *emote, void *texture, uint32_t frame_px,` — Takes ownership of `texture` (a strip of frame_count frames) and the delays, then evicts other textures down to the budget.
- `void emote_table_drop_textures(EmoteTable *table);` — Releases every texture (keeps the emote list).
- `uint32_t emote_frame_at(const Emote *emote, uint64_t now_ms, uint32_t *out_wait_ms);` — Frame to show at `now_ms`, and the time until it changes (UINT32_MAX for still emotes). Animations share one clock, so copies stay in step.

## `media_table.c`
- `entry->state = MEDIA_ENTRY_NONE;` — Reload from the disk cache when shown again.
- `static size_t media_table_index(const MediaTable *table, const uint8_t sha256[ATTACH_SHA256_B...` — Index of the entry for sha256, or MEDIA_TABLE_CAPACITY when absent.
- `static MediaEntry *media_table_free_slot(MediaTable *table) {` — A free slot, else the least recently used idle entry (recycled).
- `static void media_table_enforce_budget(MediaTable *table) {` — Evicts least recently drawn textures (never this frame's) until within budget.
- `return;` — Everything left is on screen right now.
- `entry->tex_bytes = (size_t)width * (size_t)height * 4u;` — Sides <= MEDIA_MAX_THUMB_SIDE.
- `entry->last_used_frame = table->frame;` — A fresh texture counts as just used, so it is not the first evicted.

## `media_table.h`
- `#define MEDIA_TABLE_CAPACITY     512u` — What the UI knows about each attachment it has shown recently: whether the blob is cached, being fetched or decoded, and its GPU texture (the "Explicit Heap / LRU" tier of CLAUDE.md §2). Pure logic: textures are opaque pointers released through a callback, so this is unit tested without a GPU (tests/unit/test_media_table.c).
- `#define MEDIA_TABLE_CAPACITY     512u` — Texture memory is bounded: once the textures exceed the budget, the least recently drawn ones that are not on screen this frame are released (their entry goes back to MEDIA_ENTRY_NONE and is reloaded from the disk cache if scrolled back to). Textures not drawn for a while are released too, so memory returns to its baseline after scrolling through a media-heavy feed.
- `MEDIA_ENTRY_NONE,` — Nothing requested yet (or texture evicted).
- `MEDIA_ENTRY_LOADING,` — A worker is reading / verifying / decoding it.
- `MEDIA_ENTRY_FETCHING,` — Downloading from the hub.
- `MEDIA_ENTRY_READY,` — Cached locally (texture set for images/videos).
- `MEDIA_ENTRY_FAILED,` — Unavailable or undecodable; `error` says why.
- `void *texture;` — Owned through the table's free callback.
- `uint64_t transfer_done;` — Download progress while FETCHING.
- `AttachmentCrypto e2ee;` — Part 9: encrypted DM blob fetch & decryption info.
- `MediaEntry *entries;` — MEDIA_TABLE_CAPACITY slots (heap), allocated lazily on the first `media_table_get`.
- `uint64_t frame;` — Advanced by media_table_begin_frame.
- `void media_table_destroy(MediaTable *table);` — Releases every texture.
- `MediaEntry *media_table_get(MediaTable *table, const Attachment *att);` — Finds or creates the entry for an attachment. When the table is full the least recently used idle entry is recycled; NULL if every entry is busy.
- `void media_table_touch(MediaTable *table, MediaEntry *entry, uint64_t now_ms);` — Marks an entry as on screen in the current frame (protects its texture).
- `void media_table_set_texture(MediaTable *table, MediaEntry *entry, void *texture, uint32_t wi...` — Stores a decoded texture (taking ownership), then evicts down to budget.
- `void media_table_trim(MediaTable *table, uint64_t now_ms, uint64_t idle_ms);` — Releases textures not drawn during the last idle_ms milliseconds.

## `message_window.c`
- `(void)card_split_body(in->body, &fallback, &card);` — Splits once on insert, so quoting, copying, search and accessibility only ever see the plain text.
- `static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {` — Reaction pool (Part 22)
- `static void mw_release_reactions(MessageWindow *window, ChatMessage *msg) {` — Returns msg's block to the pool (no-op without one).
- `ErrCode err = grow_reserve(&items, &window->reaction_free_cap, window->reaction_free_count + 1u,` — Never more free entries than blocks handed out, which is <= MW_CAPACITY + 1.
- `}` — On failure the block is only leaked until the next mw_reset.
- `static bool mw_acquire_reactions(MessageWindow *window, ChatMessage *msg) {` — A cleared block for msg (reusing a returned one first); false when the pool cannot grow.
- `window->reaction_block_used = 0;` — Every block is free again.
- `static size_t mw_lower_bound(const MessageWindow *window, uint64_t id) {` — Index of the first item with id >= `id`.
- `for (size_t i = window->count; i > 0; i--) {` — Pending entries live at the tail, so scanning backwards is O(1) typically.
- `for (size_t i = window->count; i > 0; i--) {` — Walk back past any pending optimistic tail entries to find the last authoritative server id.
- `static void mw_trim(MessageWindow *window, MwTrimSide side) {` — Drops MW_TRIM_CHUNK messages from one end. Survivors' arena slices are compacted into the spare arena, then the old arena is reset in one O(1) call.
- `msg.author_slice = arena_push_str(new_arena, arena_slice_str(old_arena, msg.author_slice));` — Compact slices into new_arena (max_capacity guarantees fit).
- `static bool mw_input_is_valid(const ChatMessageInput *msg, bool require_id) {` — A message is text, an attachment, both, or a deletion tombstone.
- `return MW_OUT_OF_RANGE;` — It fell into the part we just dropped.
- `memmove(&window->items[pos], &window->items[pos + 1u],` — Remove from old tail slot first.
- `if (mw_find(window, message_id) >= 0) {` — If the confirmed PACKET_MESSAGE already arrived, the duplicate pending placeholder is simply dropped.
- `size_t dst = mw_lower_bound(window, message_id);` — Re-insert into sorted server-id order; arena slices stay valid in place.
- `msg->height = 0.0f;` — The reaction row disappears.
- `bool mw_replace(MessageWindow *window, const ChatMessageInput *msg) {` — Replaces an in-place locked E2EE placeholder row in the loaded window (updating body, card, attachment slot, and resetting cached height) while preserving reactions and reply counts. Refuses to overwrite deleted, edited, or different-author rows.

## `message_window.h`
- `#define MW_CAPACITY            1000u` — The loaded slice of the active channel: up to MW_CAPACITY consecutive messages, sorted by id, paged in and out of the local database as the user scrolls. Pure logic (no SDL), unit tested.
- `#define MW_CAPACITY            1000u` — Invariant: confirmed messages form a CONTIGUOUS range of channel history. Pending optimistic sends sit at the tail with synthetic ids >= MW_PENDING_ID_BASE until reconciled asynchronously by a server MESSAGE_ACK frame (Part 7).
- `#define MW_CAPACITY            1000u` — Memory (the "View / Channel arena" tier, Part 7): Message author and body strings live in contiguous growable arena blocks referenced by ArenaSlice (uint32_t offset, uint32_t len), never individual malloc() allocations or raw pointers that break on growth. Arenas start small (64 KiB each) and grow only if needed up to MW_ARENA_MAX_BYTES, keeping idle & active client RAM well below 15 MB. Trimming copies survivors into the spare arena and resets the old one in one O(1) bulk reset; channel switching resets both arenas in nanoseconds.
- `#define MW_PENDING_ID_BASE     (1ull << 62)` — Synthetic id range for optimistic local messages not yet ACKed by the server. Strictly above any real SQLite autoincrement id so items[] stays sorted.
- `#define MSG_MAX_REACTIONS 20u` — Distinct reaction names shown under one message (the hub enforces the same cap, HUB_MAX_REACTIONS_PER_MESSAGE).
- `char name[EMOJI_MAX_NAME_BYTES + 1];` — Shortcode or custom emote name.
- `MSG_DELIVERY_PENDING   = 1,` — Optimistically rendered; awaiting server MESSAGE_ACK.
- `MSG_DELIVERY_FAILED    = 2,` — Local send failed or disconnected before ACK.
- `MSG_DELIVERY_QUEUED    = 3,` — Persisted in pending_outbox; flushes on reconnect (Part 12).
- `typedef struct {` — Input descriptor passed to mw_insert / mw_insert_pending / mw_insert_queued.
- `uint64_t id;` — Confirmed server id (ignored / 0 for mw_insert_pending).
- `uint64_t client_nonce;` — Non-zero while pending, queued, or failed; 0 once reconciled.
- `ArenaSlice author_slice;` — (offset, len) in the active window arena.
- `ArenaSlice body_slice;` — (offset, len) in the active window arena.
- `uint32_t attachment_slot;` — Sparse attachment pool (mirroring `reaction_block`): 1-based index into `window->attachments` (0 = none), read via `mw_msg_attachment`, shrinking `ChatMessage` from ~416 B to ~112 B so text-only channels allocate zero attachment storage.
- `uint32_t reaction_block;` — Part 22: reactions live in the window's sparse pool (most messages have none, and an inline array cost ~800 bytes per loaded message). 1-based index of this message's block, 0 = no reactions; read them with mw_msg_reaction.
- `uint32_t reaction_count;` — In first-used order, at most MSG_MAX_REACTIONS.
- `float height;` — Layout cache, filled in after the row is drawn. 0 = never measured.
- `float height_width;` — Feed width the height was measured at.
- `typedef struct {` — One message's reactions (Part 22 reaction pool).
- `ChatMessage *items;` — Up to MW_CAPACITY slots (heap), grown lazily on demand via `grow_reserve`; `arenas[0]` is initialized lazily on first insert and `arenas[1]` only on the first `mw_trim`.
- `uint64_t pending_seq;` — Monotonic suffix for MW_PENDING_ID_BASE ids.
- `MsgReactionBlock *reaction_blocks;` — Part 22: reaction blocks, handed out on a message's first reaction and returned when its reactions are cleared or the message leaves the window. Grows on demand up to one block per loaded message.
- `size_t reaction_block_used;` — Blocks ever handed out since the last reset.
- `uint32_t *reaction_free;` — 1-based indexes of returned blocks.
- `typedef enum {` — Which end to drop from when the window is full.
- `MW_TRIM_OLDEST,` — Appending newer messages (user is at the bottom).
- `MW_TRIM_NEWEST,` — Prepending older messages (user scrolled up).
- `MW_DUPLICATE,` — Same id (or client_nonce) already present.
- `MW_OUT_OF_RANGE,` — Would break contiguity; the database still has it.
- `MW_FAILED,` — Invalid input or out of memory.
- `static inline const MsgReaction *mw_msg_reaction(const MessageWindow *window, const ChatMessa...` — Reaction `slot` of `msg` (a message of `window`), or NULL past the last one.
- `void mw_reset(MessageWindow *window, uint64_t channel_id);` — Empties the window and points it at another channel in O(1).
- `MwInsertResult mw_insert(MessageWindow *window, const ChatMessageInput *msg, MwTrimSide trim_...` — Copies msg's strings into the active arena as ArenaSlices. Layout fields start unmeasured.
- `MwInsertResult mw_insert_pending(MessageWindow *window, uint64_t client_nonce,` — Optimistic local send (Part 7): appends a pending message immediately using `client_nonce` (must be non-zero). Reconciled asynchronously via mw_reconcile_ack.
- `MwInsertResult mw_insert_queued(MessageWindow *window, uint64_t client_nonce,` — Offline compose queue entry (Part 12): rendered with MSG_DELIVERY_QUEUED.
- `bool mw_apply_edit(MessageWindow *window, uint64_t message_id, StrSlice new_body, int64_t edi...` — In-place message edit / deletion tombstone / thread reply counter updates (Part 12).
- `bool mw_reconcile_ack(MessageWindow *window, uint64_t client_nonce, uint64_t message_id,` — Reconciles a pending message matching `client_nonce` to the authoritative server `message_id` and `sent_at_ms`, preserving sorted order and deduplicating if the confirmed message already arrived. Returns true if a pending entry matched.
- `bool mw_fail_pending(MessageWindow *window, uint64_t client_nonce);` — Marks a pending optimistic message as failed. Returns true if found.
- `void mw_fail_all_pending(MessageWindow *window);` — Marks all still-pending optimistic messages as failed (e.g. on disconnect).
- `int64_t mw_find(const MessageWindow *window, uint64_t id);` — Index of `id` (confirmed or synthetic pending), or -1.
- `int64_t mw_find_nonce(const MessageWindow *window, uint64_t client_nonce);` — Index of pending/failed message with `client_nonce`, or -1.
- `uint64_t mw_first_id(const MessageWindow *window);` — Confirmed message id bounds (ignores pending optimistic sends); 0 when none.
- `void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id);` — Reactions come from the database (store pages), never from counting live events, so a refresh replaces them. Both invalidate the row's height. Clears the reactions of every loaded message with first_id <= id <= last_id.
- `void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool...` — Appends one aggregated reaction to message `id` (ignored when the message is not loaded, the name is invalid or the message is at its cap).
- `void mw_invalidate_heights(MessageWindow *window);` — Clears cached row heights after a zoom or message-density change (Part 11).
