# `src/ui/model/text/` Notes

Text editing, parsing, selection and lookup.

## `emoji_search.c`
- `static int es_rank(StrSlice name, StrSlice query) {` — 0 = no match, 1 = contains the query, 2 = starts with it.
- `static size_t es_collect(StrSlice query, int want, const StrSlice *custom_names, size_t custo...` — Appends matches of exactly rank `want` from both tables.

## `emoji_search.h`
- `typedef struct {` — `:shortcode:` autocomplete and picker search (Part 4). Pure logic.
- `bool is_custom;` — Index into the custom emote names, else the emoji table.
- `#define EMOJI_SEARCH_MIN_QUERY 2u` — Minimum query length before the composer shows suggestions.
- `size_t emoji_search(StrSlice query, const StrSlice *custom_names, size_t custom_count, EmojiM...` — Fills `out` with up to `cap` matches for `query` (case-insensitive): names that start with the query first, then names that contain it, each in table order with custom emotes after standard emoji. An empty query matches nothing. Returns the number of matches.
- `bool emoji_search_active_query(StrSlice text, size_t cursor, size_t *out_start, StrSlice *out...` — The `:partial` being typed just before the cursor, for autocomplete. On success *out_start is the offset of the ':' and *out_query the name typed so far (without the colon). The colon must start the text or follow whitespace, so "10:30" and URLs do not trigger suggestions.

## `input_edit.c`
- `static size_t input_edit_sanitize(StrSlice text, bool multiline, char *out, size_t out_cap) {` — Copies `text` into `out` normalizing line endings when `multiline` is true (or replacing tabs/newlines with spaces in single-line mode) and dropping other control characters, including bidi overrides and isolates.
- `if (pos + step < text.len && text.ptr[pos + step] == '\n') {` — Collapse CRLF into a single newline in multi-line mode.
- `return false;` — Rejected input leaves the selection alone.
- `size_t source_len = utf8_floor_boundary(text.ptr, text.len, room);` — Truncate the (valid) source on a code point boundary first. Sanitizing only drops or replaces single ASCII bytes, so the result stays valid UTF-8 and can only shrink: it always fits in `room`.
- `static size_t edit_line_start(const InputEdit *edit, size_t offset) {` — Line boundary helpers (multi-line navigation)
- `size_t prev_end = cur_start - 1u;` — The '\n' separating previous line.
- `bool input_edit_move_left(InputEdit *edit) {` — Cursor movement & selection
- `static bool edit_wrap_selection(InputEdit *edit, const char *prefix, const char *suffix) {` — Formatting helpers (Part 12)
- `memmove(&edit->text[end + slen], &edit->text[end], edit->len - end);` — Insert suffix first so `start` remains valid.
- `edit->anchor = start + plen;` — Keep the inner text selected.
- `edit->anchor = start + plen;` — Place caret between prefix and suffix.

## `input_edit.h`
- `#define INPUT_EDIT_MAX_BYTES 32768u` — UTF-8 edit buffer (single-line or multi-line) with a cursor and selection. Pure logic (no SDL) so it can be unit tested. Invariants: text[0..len) is always valid UTF-8 and text[len] == '\0'. cursor and anchor are always code point boundaries in [0, len]. The selection is the text between anchor and cursor (anchor is where it started, cursor where it ends; either may come first). When they are equal nothing is selected. Typing replaces the selection; plain cursor moves collapse it.
- `#define INPUT_EDIT_MAX_BYTES 32768u` — Part 20: lifted from 8 KiB for large Canvases. Metadata fields (`len`, `cursor`, `anchor`, `multiline`) precede `text[]` so initializing or clearing an idle `InputEdit` only touches its first page instead of faulting in the trailing 32 KiB buffer pages.
- `bool multiline;` — When true, preserves '\n' and enables multi-line navigation.
- `bool input_edit_insert(InputEdit *edit, StrSlice text);` — Inserts at the cursor. Invalid UTF-8 is rejected; in single-line mode newlines/tabs become spaces, while in multi-line mode '\r\n'/'\r' normalize to '\n' and '\n' is preserved. Other control characters and bidi overrides are dropped. Input that does not fit is truncated on a code point boundary. Returns true if anything changed.
- `bool input_edit_select_left(InputEdit *edit);` — Shift+arrow / Shift+Home / Shift+End: move the cursor, keep the anchor.
- `bool input_edit_select_range(InputEdit *edit, size_t anchor, size_t cursor);` — Sets anchor and cursor (each clamped to a code point boundary); equal values just place the cursor. Returns true if anything changed.
- `bool input_edit_selection(const InputEdit *edit, size_t *out_start, size_t *out_end);` — The selected bytes [start, end); false when nothing is selected.
- `bool input_edit_delete_range(InputEdit *edit, size_t start, size_t end);` — Removes text[start, end) (both clamped to code point boundaries of the current text) and puts the cursor at start, with nothing selected.
- `bool input_edit_apply_format(InputEdit *edit, InputFormatKind kind);` — Applies Markdown formatting around the selection (or inserts delimiters at the cursor, or prefixes selected/current lines for quote/list formats).
- `StrSlice input_edit_trimmed(const InputEdit *edit);` — The text with surrounding whitespace (spaces/newlines) removed.

## `mentions.c`
- `static bool mention_is_boundary(StrSlice text, size_t at) {` — A sigil starts a token only at the start or after a non-name character (so "a@b.com" is an address, not a mention).
- `static size_t mention_name_len(StrSlice text, size_t at) {` — Length of the name after a sigil at `at`, trailing punctuation dropped.
- `static bool mention_subsequence(StrSlice query, StrSlice candidate, uint32_t *out_word_starts) {` — Subsequence match; *out_word_starts counts matches on a word start.
- `return 100 - length_penalty;` — Everything matches; shortest first.

## `mentions.h`
- `#define MENTION_MAX_SPANS 32u` — @mentions and #channel links in message text (Part 15). Pure logic: no SDL, no AppState, so it is unit tested on its own (tests/unit/test_mentions.c).
- `#define MENTION_MAX_SPANS 32u` — A token is a sigil ('@' or '#') at the start of the text or after a character that cannot be part of a name, followed by name characters ([A-Za-z0-9._-], the hub's user name alphabet). Trailing '.' and '-' are punctuation ("ping @ana."), and nothing inside `code` counts.
- `MENTION_KIND_NAME,` — @name: a user or a user group (the caller resolves which).
- `MENTION_KIND_HERE,` — @here: members who are online.
- `MENTION_KIND_CHANNEL,` — @channel / @everyone: every member.
- `MENTION_KIND_CHANNEL_LINK,` — #name.
- `size_t start;` — Byte offset of the sigil.
- `size_t len;` — Sigil + name.
- `StrSlice name;` — Without the sigil (points into the scanned text).
- `size_t mention_scan(StrSlice text, MentionSpan *out, size_t cap);` — Fills up to `cap` spans in text order; returns how many.
- `typedef struct {` — Who "me" is, for deciding whether a message mentions us.
- `const StrSlice *group_names;` — Groups we belong to.
- `bool is_online;` — @here only reaches people who are around.
- `MENTION_HIT_DIRECT    = 1u << 0,` — @self_name.
- `MENTION_HIT_GROUP     = 1u << 1,` — @a-group-we-are-in.
- `MENTION_HIT_BROADCAST = 1u << 2,` — @channel, @everyone, or @here while online.
- `uint32_t mention_hits_self(StrSlice text, const MentionSelf *self);` — MentionHit bits for `text`.
- `bool mention_query_at(StrSlice text, size_t cursor, char *out_sigil, size_t *out_start, StrSl...` — Autocomplete: when the cursor sits right after "@que" or "#que" (a token that started at a valid boundary), reports the sigil, where the token starts, and the query typed so far (may be empty).
- `int32_t mention_fuzzy_score(StrSlice query, StrSlice candidate);` — Ranks `candidate` for `query` (ASCII case-insensitive): -1 = no match, higher = better. Exact > prefix > word-start subsequence > subsequence; shorter candidates win ties.

## `rich_text.c`
- `typedef struct {` — A token, and after wrapping a "piece" (a token or a slice of a long word).
- `uint8_t level;` — Resolved UAX #9 bidi embedding level.
- `uint8_t base;` — Paragraph level (0 = LTR, 1 = RTL).
- `uint8_t syntax_kind;` — SyntaxTokenKind for TOK_CODE_TOKEN.
- `bool is_plain_space;` — Only U+0020: safe to draw merged with words.
- `bool joins_prev;` — Split from the previous token by bidi level (keep together when wrapping).
- `uint32_t style_flags;` — RichStyleFlags bitmask (Part 12).
- `StrSlice link_url;` — TOK_LINK only.
- `float glyph_side;` — Emoji/emote side for this layout (inline or jumbo).
- `static void *rt_grow(Arena *arena, void *old, size_t count, size_t *cap, size_t elem, size_t...` — Growable arrays in the arena (old blocks are simply abandoned)
- `static bool rt_is_name_char(char c) {` — Tokenizer
- `static size_t rt_shortcode_len(StrSlice text, size_t pos) {` — Length of a `:name:` starting at `pos` (which holds ':'), or 0.
- `static size_t rt_copy_piece(StrSlice piece, char *out, size_t cap, size_t used) {` — Appends `piece` to out when it fits; always counts it.
- `static size_t rt_shortcode_display(StrSlice text, size_t pos, const RichStyle *style, StrSlic...` — What the shortcode at `pos` displays as: an emoji (its UTF-8), a custom emote (its own `:name:` text), or nothing (returns 0: plain text).
- `while (pos < end) {` — Scan from the start of the body: which colons begin a shortcode depends on everything before them, exactly as in the layout.
- `static size_t rt_try_shortcode(const RtCtx *ctx, size_t pos, Token *out) {` — Resolves `:name:` at pos into an emoji or emote token. Returns the bytes consumed, or 0 when it is not a known shortcode (then ':' is plain text).
- `Token *last = (tokens->count > 0) ? &tokens->items[tokens->count - 1] : NULL;` — Runs of whitespace become one token.
- `static ErrCode rt_tokenize_cluster(const RtCtx *ctx, RtTokenizer *tz, size_t pos, size_t *nex...` — Handles one cluster [pos, next). Returns the position to continue from.
- `#define RT_BIDI_MAX_ITEMS     4096u` — Full UAX #9 character-level implicit bidi (Part 11)
- `static BidiType rt_bidi_strong_for_neutral(BidiType t) {` — Direction an item pulls surrounding neutrals/brackets towards (N0/N1).
- `static void rt_bidi_resolve_brackets(BidiItem *items, size_t count, BidiType e) {` — UAX #9 N0 (BD16): resolve matching paired brackets in items[0..count).
- `break;` — BD16 overflow rule: stop processing brackets.
- `for (size_t i = 1; i < pair_count; i++) {` — Sort pairs by opening bracket index (BD16).
- `for (size_t k = lo + 1; k < count && items[k].orig == BIDI_T_NSM; k++) {` — N0: NSMs immediately following a resolved bracket take its type.
- `static uint8_t rt_bidi_run_uax9(BidiItem *items, size_t count) {` — Runs UAX #9 P2/P3, W1-W7, N0-N2, I1-I2 over `items[0..count)`.
- `uint8_t base = 0;` — P2/P3: paragraph embedding level from first strong character.
- `BidiType prev = e;` — W1: NSM takes preceding type (or sos).
- `BidiType last_strong = e;` — W2: EN -> AN when previous strong type is AL.
- `for (size_t i = 0; i < count; i++) {` — W3: AL -> R.
- `for (size_t i = 1; i + 1 < count; i++) {` — W4: single ES between EN, or single CS between EN or AN.
- `for (size_t i = 0; i < count; ) {` — W5: ET sequences adjacent to EN become EN.
- `for (size_t i = 0; i < count; i++) {` — W6: remaining ES, ET, CS become ON.
- `last_strong = e;` — W7: EN -> L when previous strong type is L.
- `rt_bidi_resolve_brackets(items, count, e);` — N0: paired brackets (BD16).
- `for (size_t i = 0; i < count; ) {` — N1/N2: resolve neutral runs.
- `for (size_t i = 0; i < count; i++) {` — I1/I2: compute final embedding levels.
- `static StrSlice rt_bidi_mirror_rtl(const RtCtx *ctx, StrSlice text) {` — UAX #9 L4: mirror paired brackets in an odd-level (RTL) run into an arena display string, leaving `src_start`/`src_len` unchanged for copy/selection.
- `char *buf = arena_alloc(ctx->arena, text.len + 1u, 1);` — Every mirrored glyph in unicode_bidi_mirror has the same UTF-8 length as its partner, so `text.len` bytes always suffice.
- `size_t item_count = 0;` — Count items for this paragraph (grapheme clusters in words + 1 per non-word).
- `size_t k = 0;` — Emit tokens, splitting TOK_WORD whenever the resolved bidi level changes.
- `static float rt_space_width(const RtCtx *ctx, StrSlice text) {` — Measuring and jumbo detection
- `case TOK_EMOTE:   t->w = ctx->glyph_side * 1.125f; break;` — A little air between glyphs.
- `typedef struct {` — Wrapping
- `float x;` — Width used on the current line.
- `bool is_soft_wrap;` — The current line began with a wrap, not a newline.
- `static size_t rt_fit_prefix(const RtCtx *ctx, StrSlice word, float avail) {` — Longest prefix of `word` (in whole grapheme clusters, at least one) that fits in `avail`. Binary search over the cluster boundaries.
- `size_t lo = 0;` — bounds[lo] always fits (one cluster is forced).
- `static ErrCode rt_place_split(const RtCtx *ctx, RtWrap *wrap, const Token *word) {` — A word wider than a whole line: emit slices that each fill a line.
- `if (wrap->is_soft_wrap && wrap->x == 0.0f) {` — Spaces may hang past the edge; they are dropped after a soft wrap.
- `uint8_t base = (tokens->count > 0) ? tokens->items[0].base : 0u;` — The first line takes the first paragraph's direction.
- `uint8_t next_base = (i + 1 < tokens->count) ? tokens->items[i + 1].base : 0u;` — The new line belongs to the paragraph after the newline.
- `if (t->kind == TOK_WORD && !t->joins_prev && wrap->x > 0.0f) {` — Keep bidi-split pieces of one word together on a line when they fit.
- `static void rt_reverse(size_t *order, size_t first, size_t end) {` — Visual order and runs
- `static void rt_reorder_line(Token *pieces, size_t first, size_t end, size_t *order) {` — L1 + L2 for pieces [first, end) of one line: fills order[] with indices.
- `pieces[i - 1].level = pieces[i - 1].base;` — L1: trailing spaces.
- `static bool rt_can_merge(const RichRun *run, const Token *piece) {` — Left-to-right words and plain spaces adjacent in the source draw as one string: fewer draw calls and shaped-text cache entries.
- `return false;` — Tabs are not drawable glyphs: keep them out of text runs.
- `run->kind = RICH_RUN_SPACE;` — May still become TEXT when a word merges in.
- `out->width = ctx->max_width;` — Right-aligned lines span the box.
- `#define RT_CODE_PAD_X        RICH_CODE_PAD_X` — URL safety, Markdown block & inline parser (Part 12)
- `#define RT_CODE_MARGIN_Y     8.0f` — Space above and below every fenced code block, even when it opens the message: a grouped message that starts with a code block otherwise sits flush against the one above.
- `size_t host_end = host_start;` — Extract host up to '/', '?', '#', or ':' (reject embedded whitespace/control).
- `size_t host_len = host_end - host_start;` — Must have at least one non-dot host character before any port/path.
- `if (url.ptr[host_start] == '@' || url.ptr[host_start] == ':' || url.ptr[host_start] == '.') {` — Reject empty host or userinfo '@' tricks like http://@evil.
- `for (size_t i = pos; i + 4u <= end; i++) {` — Check for any punycode label "xn--" (case-insensitive).
- `static size_t rt_scan_url(StrSlice text, size_t pos) {` — Length of a raw http(s):// URL starting at `pos` in `text`, or 0.
- `while (end > pos) {` — Trim trailing sentence punctuation.
- `static size_t rt_find_delim(StrSlice text, size_t from, size_t end, const char *delim, size_t...` — Finds closing delimiter `delim` (len 1..3) starting at `from` before `end`, skipping inline backtick spans. Returns SIZE_MAX if unmatched.
- `if (delim[0] == '_' && i + dlen < end && rt_is_word_char(text.ptr[i + dlen])) {` — For '_' delimiters, don't close inside a word like foo_bar_baz.
- `static ErrCode rt_tokenize_inline_md(const RtCtx *ctx, TokVec *tokens, size_t start, size_t end,` — Iterative single-pass inline markdown tokenizer over ctx->text[start..end).
- `struct {` — Small explicit close-stack (no recursion) supporting bold/italic/strike nesting.
- `if (sp > 0 && pos == stack[sp - 1u].close_pos) {` — Pop any active style whose closing delimiter begins here.
- `if (c == ''') {` — 1. Inline code: `...`
- `if (c == '[') {` — 2. Markdown link: [label](https://...)
- `if (c == 'h') {` — 3. Auto-detected http:// or https:// URL
- `if ((c == '@' || c == '#') && (cur_style & RICH_STYLE_INLINE_CODE) == 0u) {` — 3b. Part 20: @mentions and clickable #channel links (outside inline code).
- `t->link_url = span;` — "#channel-name"
- `if (sp < 8u && (c == '*' || c == '~' || c == '_')) {` — 4. Inline emphasis / strikethrough: ***, **, ~~, *, _
- `static ErrCode rt_layout_inline_segment(const RtCtx *ctx, size_t start, size_t end,` — Lays out one logical inline segment (paragraph/quote/list line) at (indent_x, *y_io).
- `static ErrCode rt_layout_code_block(const RtCtx *ctx, size_t code_start, size_t code_end,` — Lays out a syntax-highlighted fenced code block with header + copy icon. When `max_width` is bounded the block is exactly that wide and every run stays inside it.
- `static ErrCode rt_code_emit_segment(RtCodeEmit *em, size_t pos, size_t end, uint8_t syntax_kind) {` — Places one newline-free piece of a syntax token. A token that does not fit moves to the next line whole when it would fit there; one wider than a whole line (plain `text` blocks are one token per line) is split across lines, so long lines wrap instead of overflowing the card.
- `static size_t rt_code_break_len(const RtCtx *ctx, StrSlice rest, float room, bool is_line_start) {` — How much of `rest` goes on the current line: the grapheme-safe `rt_fit_prefix`, cut back to just after its last space when there is one. Returns 0 (wrap first) when nothing fits mid-line; at a line start it always takes at least one grapheme, so the loop always advances.
- `if (ctx->style->allow_jumbo &&` — Check emoji-only jumbo fast path before block parsing (no markdown syntax).
- `StrSlice lang_tag = {0};` — 1. Fenced code block: ```lang ... ```
- `size_t q_start = 0;` — 2. Blockquote: > ...
- `size_t ul_start = 0;` — 3. Unordered list: - item / * item
- `size_t ol_num = 0, ol_len = 0, ol_start = 0;` — 4. Ordered list: 1. item
- `ErrCode err = rt_layout_inline_segment(ctx, pos, lend, RICH_STYLE_NONE, 0.0f,` — 5. Normal line
- `ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,` — Public API
- `at_end = run;` — Caret right after this run's last character.
- `const RichRun *at_end = NULL;` — Check if offset lies inside or at the end of a laid-out run.
- `uint32_t line = 0;` — Caret sits on an empty line: count preceding newlines to determine y.
- `static float rt_boundary_x(const RichRun *run, StrSlice text, size_t into, const RichStyle *s...` — Selection
- `static float rt_boundary_x(const RichRun *run, StrSlice text, size_t into, const RichStyle *s...` — Visual x of the boundary `into` bytes into a run.
- `prefix = run->w;` — Emoji, emotes and spaces are one unit.
- `static size_t rt_offset_in_text_run(const RichRun *run, StrSlice text, float x, const RichSty...` — Nearest grapheme boundary inside a text run. A run is at most one line, so a linear scan (one measurement per cluster) is cheap enough for pointer events.
- `continue;` — Another line.
- `return text.len;` — Below the last line.
- `xa = run->x;` — Units are selected whole.

## `rich_text.h`
- `typedef enum {` — Rich text layout (Part 4): turns a message body into positioned runs of plain text, color emoji and custom emotes, wrapped to a width.
- `typedef enum {` — Pure logic, no SDL: text widths come from an injected callback so the module is unit-tested with a fake font. Units are whatever the callback and the style use (the chat feed passes logical points).
- `typedef enum {` — Pipeline (see documentation/text_rendering.md): 1. Tokenize grapheme clusters into words, spaces, newlines, emoji and `:shortcode:` emotes. Grapheme clusters are never split, so ZWJ sequences, skin tones and flags survive wrapping. 2. Resolve word-level bidi levels per paragraph (a simplified UAX #9: strong words set direction, numbers follow W7, neutrals follow N1/N2). 3. Wrap greedily in logical order; a word wider than the line is split at grapheme boundaries. 4. Reorder each line visually (UAX #9 L1/L2) and assign x positions; right-to-left paragraphs are right-aligned.
- `typedef enum {` — Input must be valid UTF-8 (validated at the network/disk boundary) and should already be sanitized (unicode_sanitize), so no bidi controls remain.
- `RICH_RUN_TEXT,` — Plain or styled glyphs: draw `text`.
- `RICH_RUN_EMOJI,` — One color emoji cluster: `text` is its UTF-8.
- `RICH_RUN_EMOTE,` — A custom emote: `emote_ref` from the resolver.
- `RICH_RUN_SPACE,` — Whitespace that is not drawn (kept for caret mapping).
- `RICH_RUN_LINK,` — Clickable http:// or https:// link (Part 12).
- `RICH_RUN_CODE_TOKEN,` — Syntax-highlighted token inside a fenced code block (Part 12).
- `typedef enum {` — Markdown run style bitflags (Part 12).
- `RICH_STYLE_MENTION     = 1u << 8,` — Part 20: @user / @here / @channel highlight.
- `RICH_STYLE_CHANNEL_LINK = 1u << 9,` — Part 20: clickable #channel jump link.
- `StrSlice text;` — Glyphs / emoji cluster (may point at static data).
- `StrSlice link_url;` — RICH_RUN_LINK only: validated http(s):// target URL.
- `uint32_t style_flags;` — RichStyleFlags bitmask (Part 12).
- `uint8_t syntax_kind;` — SyntaxTokenKind for RICH_RUN_CODE_TOKEN.
- `uint32_t emote_ref;` — RICH_RUN_EMOTE only.
- `uint32_t src_start;` — Source byte range this run came from.
- `float x;` — Box relative to the layout origin.
- `float y;` — Top of the line.
- `float line_h;` — Height of the line the run sits on.
- `float glyph_h;` — Emoji/emote side, or 0 for text.
- `bool is_rtl;` — Odd bidi level: glyphs read right to left.
- `typedef struct {` — Block-level decoration box (fenced code card or blockquote bar), allocated in the same frame arena as RichLayout.runs (Part 12).
- `float copy_x;` — Hit box for the one-click copy icon (code blocks only). `RT_CODE_COPY_W`/`RT_CODE_COPY_H` make it a 20x20 square; `RT_CODE_MIN_LINE_W` keeps the narrowest block as wide as it was with the old 52-wide text button.
- `uint32_t code_start;` — Byte offset of inner code text in source message.
- `uint32_t code_len;` — Byte length of inner code text.
- `StrSlice lang_label;` — Canonical language label (e.g. "c", "py", "text").
- `bool is_quote;` — True = blockquote left accent bar; false = fenced code block.
- `RichRun *runs;` — Visual order, line by line.
- `RichBlock *blocks;` — Block backgrounds (code blocks, quotes).
- `float width;` — Widest line (max_width if any line is right-aligned).
- `bool is_jumbo;` — Only emoji: drawn large.
- `typedef float (*RichMeasureFn)(const void *userdata, StrSlice text);` — Width of `text` in the layout's units (the body font).
- `typedef bool (*RichEmoteFn)(const void *userdata, StrSlice name, uint32_t *out_ref);` — Maps a custom emote name (without colons) to a renderer reference.
- `RichEmoteFn resolve_emote;` — May be NULL (no custom emotes).
- `const void *userdata;` — Passed back to the callbacks, read only.
- `float line_height;` — Height of one text line.
- `float emoji_size;` — Inline emoji/emote side (about the line height).
- `float jumbo_size;` — Side for emoji-only messages.
- `bool resolve_shortcodes;` — Substitute `:name:` (off for the composer).
- `bool parse_markdown;` — Part 12: markdown, code blocks, and clickable URLs.
- `#define RICH_NO_WRAP 1.0e9f` — max_width for text that never wraps (the composer line).
- `#define RICH_CODE_HEADER_H 32.0f` — Height of a code block's header strip (language label, copy icon). Public so the renderer draws the divider and centres the label on the same line the layout used.
- `#define RICH_CODE_PAD_X 12.0f` — Left/right inset of code text and the language label.
- `#define RICH_JUMBO_MAX_EMOJI 27u` — Messages with more emoji than this are drawn at the inline size.
- `#define RICH_MAX_SHORTCODE 32u` — Shortcode names, as in emoji_name_is_valid: [a-z0-9_+-]{1,32}.
- `ErrCode rich_text_layout(StrSlice text, float max_width, const RichStyle *style, Arena *arena,` — Lays out `text` wrapped at `max_width` (use a huge value for one line). Every allocation comes from `arena`; the result points into `text`, the static emoji table and the arena, so it lives as long as all three.
- `void rich_text_caret_pos(const RichLayout *layout, StrSlice text, size_t offset, const RichSt...` — (x, y) position of a caret in a possibly multi-line laid-out text (composer).
- `const RichRun *rich_text_link_at(const RichLayout *layout, float x, float y);` — --- Links, code blocks & URL safety (Part 12) -----------------------------
- `const RichRun *rich_text_link_at(const RichLayout *layout, float x, float y);` — Returns the RICH_RUN_LINK at (x, y) relative to the layout origin, or NULL.
- `const RichBlock *rich_text_code_copy_at(const RichLayout *layout, float x, float y);` — Returns the fenced code RichBlock whose copy icon contains (x, y), or NULL.
- `bool rich_text_first_url(StrSlice text, StrSlice *out_url);` — First http:// or https:// URL found in `text` (for opt-in link unfurling).
- `bool rich_url_is_safe_scheme(StrSlice url);` — True only for well-formed http:// or https:// URLs with a non-empty host.
- `bool rich_url_is_idn_or_punycode(StrSlice url);` — True if the URL host contains non-ASCII or punycode (`xn--`) labels (IDN/homograph alert).
- `size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const R...` — --- Text selection (the feed) ---------------------------------------------
- `size_t rich_text_offset_at(const RichLayout *layout, StrSlice text, float x, float y, const R...` — Source byte offset (always a grapheme boundary) nearest to the point (x, y), relative to the layout origin. Above the first line gives 0, below the last gives text.len; left or right of a line snaps to its nearest run. Emoji and emotes are never split: their left half maps to the offset before them, the right half to the offset after.
- `bool rich_text_run_span(const RichRun *run, StrSlice text, size_t sel_start, size_t sel_end,` — Horizontal span [*out_x0, *out_x1) that the source range [sel_start, sel_end) covers within one run (right-to-left runs are mirrored). False when the run holds none of it.
- `size_t rich_text_copy_plain(StrSlice text, size_t start, size_t end, const RichStyle *style,...` — The text a reader sees in [start, end) of a message body: `:shortcode:`s that render as emoji become the emoji (custom emotes keep their `:name:`). A shortcode overlapping the range is copied whole, as it is highlighted whole. `style` must be the one the body was laid out with (its emote resolver decides which `:name:`s are consumed). Writes at most `cap` bytes (no terminator) when `out` is non-NULL; returns the bytes needed, so call once with NULL to size the buffer.

## `selection.c`
- `size_t total = 0;` — First pass: size. Bodies are capped and the window holds at most MW_CAPACITY messages, and an emoji is at most a few times longer than its shortcode, so the total cannot overflow size_t.
- `total += rich_text_copy_plain(body, a, b, style, NULL, 0) + 1u;` — Plus '\n' or NUL.

## `selection.h`
- `typedef struct {` — Text selection in the chat feed. Pure logic (no SDL), unit tested.
- `typedef struct {` — A position is (message id, byte offset into the displayed body), so a selection survives scrolling, paging and window trims: messages that leave the window simply stop contributing. The anchor is where the drag started, the focus where it is now; either may come first.
- `uint32_t offset;` — Grapheme boundary in the body.
- `bool is_active;` — Something was clicked in the feed.
- `bool is_dragging;` — The mouse button is still down.
- `void selection_begin(FeedSelection *sel, uint64_t message_id, uint32_t start, uint32_t end);` — Starts a selection of [start, end) in one message (a click selects nothing, a double click a word, a triple click the message).
- `bool selection_range(const FeedSelection *sel, uint64_t id, size_t len, size_t *out_start, si...` — The selected bytes of message `id` whose body is `len` bytes long.
- `void selection_word_bounds(StrSlice text, size_t offset, size_t *out_start, size_t *out_end);` — The word around `offset`: the run of non-whitespace grapheme clusters containing it (or the whitespace run, when clicked between words).
- `ErrCode selection_copy_text(const FeedSelection *sel, const MessageWindow *window, const Rich...` — The selected text of the loaded messages as the reader sees it (emoji shortcodes become emoji; see rich_text_copy_plain), one message per line. `style` is the one message bodies are laid out with. Heap allocated, NUL-terminated (free() it). ERR_NOT_FOUND when nothing is selected.

## `snippet.h`
- `#define SNIPPET_MAX_TITLE_BYTES    96u` — Pure, SDL-free snippet metadata & quote/forward formatters (Part 14B).
- `ErrCode snippet_format_caption(SyntaxLang lang, uint32_t lines, StrSlice title,` — Encodes "[clack-snippet:v1:<tag>:<lines>] <title>" into `out`.
- `bool snippet_parse_caption(StrSlice body, SnippetMeta *out);` — Parses the caption prefix above. Returns false if `body` is not a snippet.
- `void snippet_make_filename(StrSlice title, SyntaxLang lang, char *out, size_t cap);` — Produces a safe attachment filename like "my_snippet.py" or "snippet.txt".
- `size_t prod_format_quote(StrSlice author, StrSlice body, char *out, size_t cap);` — Formats a Markdown quote block ("> <author> wrote:\n> line1\n> line2\n").
- `size_t prod_format_forward(StrSlice source_label, StrSlice author, StrSlice body,` — Formats an attributed forwarded message body.

## `syntax_hl.c`
- `static char hl_lower(char c) {` — Helpers (ASCII classification, case-insensitive comparison)
- `SyntaxLang syntax_hl_lang_from_tag(StrSlice tag) {` — Language identification & color mapping
- `static const char *const KW_C[] = {` — Keyword / type tables
- `static size_t hl_scan_line_end(StrSlice code, size_t pos) {` — Specialized tokenizers (DIFF, JSON, HTML, CSS)
- `while (i < code.len && (code.ptr[i] == 'u' || code.ptr[i] == 'U' ||` — Optional integer/float suffixes (u, ll, f, etc.)
- `size_t peek = end;` — Peek ahead for ':' to distinguish object keys from string values.
- `static SyntaxTokenKind hl_classify_word(SyntaxLang lang, StrSlice word, bool next_is_paren) {` — General C-like / Python / Shell / SQL tokenizer
- `if (lang != SYNTAX_LANG_SH && lang != SYNTAX_LANG_SQL &&` — PascalCase identifiers are conventionally types in C/JS/TS/Rust/Go/Py.
- `if ((has_slash_comment && c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '/') ||` — Line comments
- `if ((has_slash_comment || lang == SYNTAX_LANG_SQL) &&` — Block comments /* ... */
- `if (lang == SYNTAX_LANG_C && c == '#') {` — C preprocessor directives (#include, #define, ...)
- `if (lang == SYNTAX_LANG_SH && c == '$') {` — Shell variables ($VAR, ${VAR})
- `if (c == '"' || c == '\'' || (has_backtick_str && c == ''')) {` — Strings
- `if (hl_is_digit(c)) {` — Numbers
- `if (hl_is_alpha(c)) {` — Identifiers / keywords / types / functions
- `if (hl_is_operator_char(c)) {` — Operators & punctuation
- `if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }` — Whitespace / UTF-8 / other

## `syntax_hl.h`
- `typedef enum {` — Fast, zero-malloc single-pass syntax highlighter for fenced code blocks (Part 12). Colors map directly to the active VS Code theme's `UiSyntaxColors` (Part 11), so switching VS Code themes recolors all code blocks immediately.
- `uint32_t start;` — Byte offset into `code`.
- `uint32_t len;` — Byte length (> 0).
- `SyntaxLang syntax_hl_lang_from_tag(StrSlice tag);` — Maps a fenced code block language tag (case-insensitive, e.g. "c", "js", "ts", "py", "rs", "go", "sh", "json", "sql", "diff", "html", "css").
- `const char *syntax_hl_lang_name(SyntaxLang lang);` — Human-readable canonical label for display in code block headers.
- `size_t syntax_hl_tokenize(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap);` — Single-pass tokenizer over `code` (zero heap allocations). Emits contiguous, non-overlapping tokens covering `code` (stopping at `cap` tokens if `code` has more). Returns number of tokens written.
- `Clay_Color syntax_hl_color(SyntaxTokenKind kind, const UiTheme *theme);` — Maps a token kind to its color in `theme->syntax` (or `theme->text` for PLAIN).

## `slash_command.c`
- `bool slash_command_split(StrSlice text, SlashCommand *out) {` — Only text that starts with `/` counts. Whether the name is a real command is the caller's decision.
