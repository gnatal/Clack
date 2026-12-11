#ifndef CLACK_UI_NOTIFY_RULES_H
#define CLACK_UI_NOTIFY_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// Who gets told about a new message, and how (Part 15). Pure logic, unit
// tested in tests/unit/test_dnd_schedule.c. The client decides everything
// locally after decrypting: the hub never learns who was mentioned.

// Per-channel setting. DEFAULT means ALL for direct messages and MENTIONS
// for channels.
typedef enum {
    NOTIFY_LEVEL_DEFAULT  = 0,
    NOTIFY_LEVEL_ALL      = 1,
    NOTIFY_LEVEL_MENTIONS = 2,
    NOTIFY_LEVEL_NOTHING  = 3,
} NotifyLevel;
#define NOTIFY_LEVEL_COUNT 4u

// Do Not Disturb: a manual snooze and/or daily quiet hours (local time).
typedef struct {
    bool has_quiet_hours;
    uint16_t quiet_start_min;  // Minute of the day, 0..1439.
    uint16_t quiet_end_min;    // Exclusive; before start = spans midnight.
    int64_t snooze_until_ms;   // Wall clock; 0 = not snoozed.
} DndSchedule;

#define DND_MINUTES_PER_DAY 1440

// start == end is an empty window (never quiet), not a full day.
bool dnd_quiet_hours_contain(uint16_t start_min, uint16_t end_min, int32_t minute_of_day);
bool dnd_is_active(const DndSchedule *dnd, int64_t now_wall_ms, int32_t local_minute_of_day);
// Parses "HH:MM" (24 h).
bool dnd_parse_time(StrSlice text, uint16_t *out_minute);

// Keyword alerts: up to 16 words or phrases, matched case-insensitively
// (ASCII) on word boundaries.
#define NOTIFY_MAX_KEYWORDS      16u
#define NOTIFY_MAX_KEYWORD_BYTES 32u
typedef struct {
    uint32_t count;
    char words[NOTIFY_MAX_KEYWORDS][NOTIFY_MAX_KEYWORD_BYTES + 1];
} KeywordList;

// Comma-separated; blanks trimmed, empties skipped, duplicates dropped.
// False when a keyword is too long, there are too many, or it is not UTF-8.
bool keyword_list_parse(StrSlice csv, KeywordList *out);
bool keyword_list_matches(const KeywordList *list, StrSlice text);

typedef struct {
    bool is_own_message;
    bool is_dm;
    uint32_t mention_hits;  // MentionHit bits (ui/mentions.h).
    bool is_keyword;
    NotifyLevel level;
    bool is_muted;
    bool is_dnd;            // Presence DND, snooze or quiet hours.
    bool is_viewing;        // The window has focus and shows this channel.
    bool is_fresh;          // Sent moments ago (not history being synced).
    bool desktop_enabled;
    bool sounds_enabled;
} NotifyInput;

typedef struct {
    bool counts_as_mention;  // Red badge and an Activity entry.
    bool should_alert;       // OS notification (and Dock bounce).
    bool should_sound;
} NotifyDecision;

NotifyDecision notify_decide(const NotifyInput *in);
NotifyLevel notify_effective_level(NotifyLevel level, bool is_dm);

// Text for an OS notification banner (Part 15, moved here in Part 17 so it
// is unit tested). Message text is hostile, and on Linux and macOS it is
// handed to a helper program as one argv element (never through a shell):
//   * invalid UTF-8 gives an empty string;
//   * unicode_sanitize() first (bidi controls, combining-mark floods);
//   * C0/C1 control characters are dropped, newlines and tabs become spaces;
//   * at most cap-1 bytes, cut on a character boundary, always terminated;
//   * a leading '-' becomes U+2010 so the helper never reads an option.
#define NOTIFY_BANNER_TITLE_BYTES 96u
#define NOTIFY_BANNER_BODY_BYTES  240u
void notify_clean_banner_text(StrSlice in, char *out, size_t cap);

#endif
