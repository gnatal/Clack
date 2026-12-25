# Text Rendering (Part 4: emoji and emotes)

How a message body goes from bytes on the wire to pixels: sanitizing,
grapheme clusters, bidi, wrapping, color emoji, custom emotes and the
batched atlas they are drawn from.

Code: `src/core/unicode.c` (clusters, bidi classes, sanitizer),
`src/core/emoji_data.c` (shortcode table), `src/ui/model/text/rich_text.c` (layout,
pure), `src/ui/render/rich_view.c` (Clay glue), `src/ui/render/glyph_atlas.c` and
`src/ui/model/layout/atlas_cache.c` (emoji atlas), `src/ui/model/tables/emote_table.c` (emote
textures), `src/media/emote_decode.c` (emote decoding), `src/ui/render/render.c`.

## 1. Pipeline

```
network / disk ──► utf8_is_valid (protocol, db: invalid text never stored)
                       │
                       ▼
               unicode_sanitize (app_display_text, at ingest into the window)
                 · strip bidi controls (U+202A–202E, U+2066–2069, LRM/RLM/ALM)
                 · ≤ 4 combining marks and ≤ 16 code points per cluster
                 · U+2028/2029 → '\n'
                       │
                       ▼
               rich_text_layout(text, width, style, frame arena)
                 1. tokenize clusters → WORD / SPACE / NEWLINE / EMOJI / EMOTE
                 2. bidi levels per paragraph (per character, UAX #9)
                 3. greedy wrap in logical order, split over-long words
                    at cluster boundaries (binary search on width)
                 4. reorder each line visually, assign x; RTL lines right-aligned
                       │
                       ▼
               Clay custom element (fixed size = layout width × height)
                       │
                       ▼
               render.c: TEXT runs → unified Page 0 GPU glyph atlas (ASCII fast path)
                                     or SDL_ttf / HarfBuzz (complex Unicode / RTL)
                         EMOJI runs → glyph atlas quad (Page 0 / Page 1)
                         EMOTE runs → emote strip frame quad
```

`rich_text` is pure C with an injected `measure` callback. The unit tests
(`tests/unit/test_rich_text.c`) lay out with a fake font where every code
point is 10 units wide, so wrapping and bidi are checked exactly.

## 2. Grapheme clusters

`unicode_next_grapheme` / `unicode_prev_grapheme` implement the parts of
UAX #29 that chat text needs:

* CR LF stays together; Extend, SpacingMark and ZWJ attach to the cluster
  before them.
* `Extended_Pictographic (Extend* ZWJ Extended_Pictographic)*`: family and
  profession emoji are one cluster.
* Regional indicators pair up (flags); skin-tone modifiers and U+FE0F
  attach; keycaps (`1️⃣`) and tag sequences (subdivision flags) too.
* Hangul L/V/T syllable sequences.

Every place that moves through text uses these: wrapping and word
splitting, the composer's caret, Backspace and Delete (one press removes a
whole family emoji or flag), and autocomplete replacement. A cluster is
therefore never split on screen or in an edit.

`unicode_cluster_is_emoji` decides color rendering. True for: a flag
pair, a keycap, a pictograph with default emoji presentation, a pictograph
followed by U+FE0F or a skin tone, and any ZWJ sequence. `©` and `™` stay
text unless followed by U+FE0F.

## 3. Bidirectional text

Levels are resolved per character with the implicit rules of UAX #9
(`rt_bidi_run_uax9`). A word whose characters get different levels is split
into runs, which stay together when the line wraps:

| Rule | What it does here |
| ---- | ----------------- |
| P2/P3 | Paragraph direction = first strong character (`L`, `R` or `AL`); default LTR |
| W1–W7 | Combining marks, numbers and their separators take their type from the text around them (so "rev 2" stays in order) |
| N0 | Paired brackets take one direction together |
| N1/N2 | Neutrals (spaces, punctuation, emoji) between text of the same direction take that direction, else the paragraph's |
| I1/I2 | Levels: paragraph 0 or 1; RTL text in an LTR paragraph gets 1; numbers in RTL context get 2 |
| L1 | Trailing whitespace takes the paragraph level |
| L2 | Reverse runs from the highest level down, per line |
| L4 | Brackets in RTL runs are drawn mirrored |

Inside one run, SDL_ttf/HarfBuzz shapes and orders the glyphs (Arabic
joining, Hebrew), guessing direction and script for each run. Explicit embedding controls are not supported. They are removed by
the sanitizer, because they are exactly the "Trojan Source" spoofing tool
(`U+202E` makes `exe.txt` look like `txt.exe`).

Tested cases: Hebrew and Arabic words inside English, a number after
Hebrew, an RTL paragraph that wraps (right-aligned), and mixed text with
emoji between the scripts.

## 4. Color emoji: the glyph atlas

SDL_ttf draws the body text. Color emoji fonts are bitmap fonts with fixed
strikes (Apple Color Emoji: 20/32/40/48/64/96/160 px). Mixed into a text
run, they come out at the wrong size and baseline, and shaping long mixed
runs every frame is slow. So emoji are separate runs drawn from an atlas.

* **Font fallback chain** (first that exists): Apple Color Emoji →
  Noto Color Emoji (three common Linux paths) → Segoe UI Emoji. No color
  font: emoji runs fall back to the text font's own glyph, if any.
* **Rasterize once**: `TTF_RenderText_Blended(cluster)` at 64 pt. The
  result is cropped to its alpha bounds, scaled to fit, and copied into a
  64 px cell with a 1 px transparent border, so linear filtering never
  bleeds between neighbours.
* **Unified Page 0 packing (Part 7)**: Page 0 is a `1024 × 1024` RGBA32 GPU
  texture (`4 MiB`). The top half (`y = 0..511`) shelf-packs lazily
  rasterized white printable ASCII text glyphs (`0x20..0x7E`) for all UI fonts
  with a `1 px` transparent border, tinted per-vertex via `SDL_FColor` at draw
  time; the bottom half (`y = 512..1023`) holds `128` fixed `64 × 64` color
  emoji cells. Page 1 (`1024 × 1024`, `256` overflow cells) is allocated
  lazily only when needed, and both the color emoji font (`Apple Color
  Emoji.ttc`) and wide-coverage fallback fonts open lazily on first use to
  keep cold start fast.
* **Cache** (`atlas_cache.c`, pure and unit tested): the key is the cluster
  UTF-8 (at most 64 bytes), hashed with FNV-1a into chained buckets. When
  the atlas is full, the least recently drawn cell not used this frame is
  reused. If every cell is in use this frame, the emoji falls back to text
  for that frame.
* **Budget**: at most 24 new emoji rasterizations per frame. A burst of new
  emoji (opening the picker) spreads over a few frames instead of stalling
  one, and the main loop redraws until the backlog is empty.
* **Batching**: ASCII text, color emoji, and emote quads share one pool of up
  to `2048` quads. On flush, the pool is sorted by texture and each texture is
  submitted in one `SDL_RenderGeometry` call—so message headers, timestamps,
  ASCII bodies, and inline emoji on Page 0 collapse into minimal draw calls.
  Non-ASCII / RTL runs flush the batch first to preserve draw order, then
  render through cached `TTF_Text` (HarfBuzz). The renderer also flushes
  before anything that could cover a glyph or change the clip: rectangles,
  borders, images, scissor changes and the composer's caret. Message rows
  therefore have no background unless hovered.

## 5. Custom emotes

* **Name**: `[a-z0-9_+-]{1,32}` and not a standard shortcode
  (`emote_name_is_valid`), so `:smile:` is never ambiguous. Names are
  unique per hub.
* **Upload limits** (`emoji_data.h`) apply to the emote as stored and
  served. The uploading client produces bytes that meet them (see "Picked
  images are resized" below), the hub checks size, ownership, name and
  count, and every decoder checks again, because a hostile hub can serve
  anything:

  | Limit | Value |
  | ----- | ----- |
  | File size | 256 KiB |
  | Width/height | 128 px, checked on the stream header **and** on every decoded frame |
  | Frames | 64 (more = `ERR_TOO_LARGE`, nothing kept) |
  | Formats | PNG, APNG, GIF, WebP (FFmpeg demuxer whitelist) |
  | Emotes per hub | 512 |
  | Frame delay | < 20 ms becomes 100 ms; capped at 10 s |

* **Picked images are resized** (`media_prepare_emote`, `emote_encode.c`,
  on a worker). A person may pick any PNG, APNG, JPEG, GIF or WebP of up to
  1 MB, 4096 px per side and 1024 frames (`EMOTE_MAX_SOURCE_*`; still
  decoded under the ff_source hardening). The steps:
  1. The picture is fitted into 128 × 128, aspect kept and never upscaled,
     with area averaging when shrinking.
  2. Past 64 frames, the animation is thinned evenly: the kept frames double
     their stride each time the 64 cells fill up, and every dropped frame's
     delay goes to the frame before it, so the animation keeps its length.
  3. The frames are re-encoded in memory as PNG, or as an infinitely looping
     APNG. The memory output is seekable, because the APNG muxer patches its
     frame count at the end.
  4. Over 256 KB, the encode is redone at 96, then 64 px, then with halved
     frame counts down to 8 frames (`EMOTE_REJECT_TOO_COMPLEX` past that).
  5. The result must pass `media_decode_emote`, the receivers' exact check,
     before it is uploaded.
* **Adding one** keeps the "Add a custom emote" dialog open from naming to
  the hub's announcement (`AddEmoteStage`). It shows progress ("Resizing the
  image...", "Uploading :name:..."), and every refusal appears in red in the
  dialog with the name kept: the broken source limit, with the image's real
  size (`EmoteReject`, filled by the decoder), a non-image file, an image
  still too big after shrinking, a name taken meanwhile, the hub's emote
  cap, or a failed upload or lost connection.
* **Decoding**: on a worker thread, into one horizontal RGBA strip of 64 px
  frames (`frame_count × 64` wide). An animated emote costs at most 1 MiB.
  Each emote is one texture.
* **Texture budget**: `EmoteTable` keeps at most 48 MiB of strips. Past
  that, emotes not drawn this frame are released least recently used first,
  and reloaded from the disk cache when they are drawn again.
* **Animation**: all copies share one clock (`now % total_ms`), so a wall of
  the same emote stays in step. The main loop sleeps exactly until the next
  frame change of the soonest animated emote on screen. Still emotes cost
  nothing while idle.
* **Loading**: a drawn emote triggers LOAD_EMOTE (disk cache). If it is not
  cached, the client fetches the blob over the data link, verifies its
  digest and caches it (STORE_EMOTE). Several names may share one image:
  one download serves all of them. Until the texture arrives, a quiet box
  of the same size is drawn, so nothing moves.

## 6. Shortcodes, picker, autocomplete, reactions

* `:name:` in a message body becomes an emoji run (standard shortcodes,
  `emoji_data.c`) or an emote run (registered names). Anything else stays
  text, including `10:30:45`, URLs and unknown names.
* **Jumbo**: a message of only 1–27 emoji or emotes (and whitespace) is
  drawn at 34 pt.
* **Composer**: the input line is a single rich-text line
  (`RICH_NO_WRAP`). Emoji show in color while typing; `:name:` is shown as
  typed. The caret position comes from `rich_text_caret_pos`.
* **Autocomplete** opens after `:` plus 2 characters, when the `:` starts
  the text or follows whitespace. Prefix matches come before substring
  matches, standard before custom. Keys: Up/Down, Tab or Enter to insert,
  Esc to dismiss at that `:`.
* **Picker**: Cmd/Ctrl+E or the `:)` button. It has category tabs, a
  scrolling grid and a "Custom" tab with "Add emote...". Opened from a
  message's "+ React" button, a pick toggles your reaction instead of
  inserting.
* **Reactions** are a closed vocabulary: standard shortcodes or registered
  emote names, at most 20 distinct per message, validated by the hub. The
  client never counts live events. Each change goes to SQLite (idempotent
  by its hub-wide `seq`), and the loaded window's reactions are re-read
  from the database at most once per frame. Chips wrap onto several lines;
  your own are highlighted.

### Selection and copy

A selection end is a `(message id, byte offset)` pair (`ui/model/text/selection.h`), so
it survives scrolling, paging and window trims: a message that leaves the
loaded window simply stops contributing. Hit testing
(`rich_text_offset_at`) only returns grapheme boundaries. Emoji and emote
runs are a single unit, so a click inside one lands on its nearer edge, and
the highlight (`rich_text_run_span`) covers such a run whole. RTL runs
mirror the offsets, so the logical start is the right edge. Copy
(`rich_text_copy_plain`) rescans the body from its start with the
tokenizer's rule, emitting each resolved `:shortcode:` as its emoji and each
custom emote as its `:name:`. Messages are joined with `\n`.

## 7. Performance

Measured with `clack_loadgen --emoji 2` (walls of 60 animated emotes,
reactions on every third post) and `clack --bench-frames 600` on a 1200 ×
760 pt window at 2× density (Apple M-series):

| Build | Emote/emoji quads per frame | Draw calls per frame | Layout + draw | Frame interval |
| ----- | --------------------------: | -------------------: | ------------: | -------------: |
| Release | ~578 | ~129 | 0.75 ms | 8.3 ms (display-capped, 120 Hz) |
| Debug (ASan + UBSan) | ~577 | ~129 | 2.8 ms | 8.3 ms |

The draw calls come from one call per distinct texture per flush. The
flushes are caused by the reaction-chip rectangles between rows.

## 8. Known limitations

* Color emoji in names, titles and statuses need `rich_view_inline`. The
  sidebar, headers, member list, profile panel and message authors use it;
  a label drawn with plain `CLAY_TEXT` shows an emoji as a monochrome glyph
  or a box.
* Explicit bidi embeddings and isolates are not supported: the sanitizer
  removes them on purpose (section 3).
* Emotes are one texture each rather than an atlas, so N distinct emotes on
  screen cost N draw calls per flush.
* Animated WebP emotes are accepted (`webp_anim`) but not covered by tests:
  the fixtures are GIF and APNG only.
