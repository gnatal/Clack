#ifndef CLACK_UI_NOTIFY_RULES_H
#define CLACK_UI_NOTIFY_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

typedef enum {
    NOTIFY_LEVEL_DEFAULT  = 0,
    NOTIFY_LEVEL_ALL      = 1,
    NOTIFY_LEVEL_MENTIONS = 2,
    NOTIFY_LEVEL_NOTHING  = 3,
} NotifyLevel;
#define NOTIFY_LEVEL_COUNT 4u

typedef struct {
    bool has_quiet_hours;
    uint16_t quiet_start_min;
    uint16_t quiet_end_min;
    int64_t snooze_until_ms;
} DndSchedule;

#define DND_MINUTES_PER_DAY 1440

bool dnd_quiet_hours_contain(uint16_t start_min, uint16_t end_min, int32_t minute_of_day);
bool dnd_is_active(const DndSchedule *dnd, int64_t now_wall_ms, int32_t local_minute_of_day);
bool dnd_parse_time(StrSlice text, uint16_t *out_minute);

#define NOTIFY_MAX_KEYWORDS      16u
#define NOTIFY_MAX_KEYWORD_BYTES 32u
typedef struct {
    uint32_t count;
    char words[NOTIFY_MAX_KEYWORDS][NOTIFY_MAX_KEYWORD_BYTES + 1];
} KeywordList;

bool keyword_list_parse(StrSlice csv, KeywordList *out);
bool keyword_list_matches(const KeywordList *list, StrSlice text);

typedef struct {
    bool is_own_message;
    bool is_dm;
    uint32_t mention_hits;
    bool is_keyword;
    NotifyLevel level;
    bool is_muted;
    bool is_dnd;
    bool is_viewing;
    bool is_fresh;
    bool desktop_enabled;
    bool sounds_enabled;
} NotifyInput;

typedef struct {
    bool counts_as_mention;
    bool should_alert;
    bool should_sound;
} NotifyDecision;

NotifyDecision notify_decide(const NotifyInput *in);
NotifyLevel notify_effective_level(NotifyLevel level, bool is_dm);

#define NOTIFY_BANNER_TITLE_BYTES 96u
#define NOTIFY_BANNER_BODY_BYTES  240u
void notify_clean_banner_text(StrSlice in, char *out, size_t cap);

#endif
