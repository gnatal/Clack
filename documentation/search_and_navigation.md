# Power Search, Quick Switcher & Multi-Window Architecture (Part 18)

## 1. Structured Power Search & FTS5 Grammar

All message search runs strictly locally on the client's **encrypted SQLite + FTS5** database (`src/db/search_query.c`, `src/db/db_search.c`). Search queries are never sent to the hub.

### 1.1 Supported Modifiers

| Modifier | Meaning | SQLite Parameter Binding |
| :--- | :--- | :--- |
| `from:@user` | Messages authored by `user` (`@` optional, case-insensitive) | `LOWER(u.name) = LOWER(?2)` |
| `in:#channel` | Messages in `#channel` (`#` optional, case-insensitive) | `LOWER(c.name) = LOWER(?3)` |
| `before:YYYY-MM-DD` | Messages sent strictly before `00:00:00 UTC` on that date | `m.sent_at_ms < ?5` |
| `after:YYYY-MM-DD` | Messages sent at or after `00:00:00 UTC` on that date | `m.sent_at_ms >= ?7` |
| `has:link` | Body contains `http://` or `https://` | `m.body LIKE '%http://%' OR ...` |
| `has:file` | Message carries an attachment (`has:attachment` alias) | `m.att_sha IS NOT NULL` |
| `has:reaction` | Message has at least one active reaction | `EXISTS (SELECT 1 FROM reactions ...)` |
| `is:pinned` | Message is pinned in its channel (`is:pin` alias) | `EXISTS (SELECT 1 FROM pins ...)` |
| `"exact phrase"` | Exact phrase match inside FTS5 | Quoted FTS5 phrase token |

### 1.2 SQL & FTS5 Injection Prevention

- Every SQL statement in `src/db/db_search.c` is a compile-time constant string prepared with `sqlite3_prepare_v2` and bound exclusively with `sqlite3_bind_*`.
- `search_query_parse` quotes every user word/phrase and doubles internal `"` characters so FTS5 operators (`AND`, `OR`, `NOT`, `NEAR`, column filters) can never be injected by user input.
- Dates are validated (including leap years) and converted to UTC epoch milliseconds using Howard Hinnant's civil-calendar algorithm with zero locale or timezone dependence.

### 1.3 Tabs, Sorting & Full-History Indexing

- **Tabs (`Tab` key):** Messages, Files, Channels, People. Channels and People match locally against `Directory`; Messages and Files execute asynchronously on the `Store` thread.
- **Sorting:** `SEARCH_SORT_RELEVANCE` (`ORDER BY bm25(messages_fts), m.sent_at_ms DESC`) or `SEARCH_SORT_RECENT` (`ORDER BY m.sent_at_ms DESC, m.id DESC`).
- **Index All History:** Issues paginated `PACKET_BACKFILL_ALL` requests (`app_search_start_backfill` → `app_search_on_backfill_done`) to populate uncached server history into the encrypted local FTS5 index.

---

## 2. Quick Switcher (`Cmd/Ctrl+K`) & Navigation History

Implemented as pure SDL-free logic in `src/ui/quick_switcher.c` (`clack_ui_logic`) and wired in `src/ui/app_part18.c`:

- **Fuzzy Scorer (`qs_fuzzy_score`):** Case-insensitive subsequence match with weighted bonuses:
  - `+100` full prefix match, `+50` exact length match
  - `+40` start-of-string match, `+30` word-boundary match (after space, `-`, `_`, `#`, `@`, `/`, `.`, `>`)
  - `+15 × run_length` consecutive character streak
  - Mild length penalty (`min(40, candidate.len - query.len)`) to prefer concise matches on ties.
- **Command Mode (`>`):** Prefixing the query with `>` filters exclusively to workspace commands (`>Theme`, `>Settings`, `>Unread`, `>New Channel`, `>Files`, `>Shortcuts`, `>Pop Out`, `>Index All History`, `>Search`, `>Sign Out`).
- **Back / Forward History (`NavHistory`):** 64-entry history stack navigated via `Cmd/Ctrl+[`, `Cmd/Ctrl+]`, or mouse buttons `X1`/`X2`. Consecutive duplicates are ignored; branching truncates forward history.
- **Shortcut Cheat Sheet (`Cmd/Ctrl+/`):** Opens `MODAL_SHORTCUTS`.

---

## 3. Multi-Window Pop-Out Architecture (`src/ui/popout.c`, `src/main.c`)

To preserve Clack's single-owner `AppState` threading model (zero shared mutable state across threads):

1. `PopoutRegistry` inside `AppState` tracks up to `POPOUT_MAX_WINDOWS` (`4`) detached `(channel_id, thread_parent_id)` slots.
2. `main_sync_popouts` in `src/main.c` reconciles `PopoutRegistry` with secondary `SDL_Window` / `SDL_Renderer` pairs on the main thread inside the same event-driven `SDL_WaitEventTimeout` loop.
3. Incoming `NET_EVT_MESSAGE` and `NET_EVT_E2EE_MESSAGE` events call `popout_registry_sync_channel`, immediately marking every pop-out viewing that channel as dirty for redraw on the next frame.
4. `SDL_EVENT_WINDOW_CLOSE_REQUESTED` on a secondary window closes only that pop-out slot without quitting the main application.

---

## 4. Client Disk Cache LRU & Safe PDF Preview

- **Disk LRU Cache (`src/media/cache.c`):** Enforces a configurable byte cap via `--cache-max-mb` (default `1024` MiB). Reads and writes update logical LRU recency (falling back to file `st_mtime` across restarts), evicting least-recently-used blobs automatically on insert.
- **Safe PDF Preview (`src/media/pdf.c`):** Enforces `PDF_MAX_FILE_BYTES` (25 MiB), `PDF_MAX_PAGES` (2000), `PDF_MAX_RENDER_DIM` (1024 px), overflow-checked RGBA allocations, and zero recursion. Covered by `tests/fuzz/fuzz_pdf.c`.
