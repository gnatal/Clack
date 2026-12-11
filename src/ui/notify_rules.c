#include "ui/notify_rules.h"

#include <string.h>

#include "core/str.h"
#include "core/unicode.h"
#include "ui/mentions.h"

bool dnd_quiet_hours_contain(uint16_t start_min, uint16_t end_min, int32_t minute_of_day) {
    if (start_min >= DND_MINUTES_PER_DAY || end_min >= DND_MINUTES_PER_DAY || minute_of_day < 0 ||
        minute_of_day >= DND_MINUTES_PER_DAY || start_min == end_min) {
        return false;
    }
    int32_t start = start_min;
    int32_t end = end_min;
    if (start < end) {
        return minute_of_day >= start && minute_of_day < end;
    }
    return minute_of_day >= start || minute_of_day < end;  // Spans midnight.
}

bool dnd_is_active(const DndSchedule *dnd, int64_t now_wall_ms, int32_t local_minute_of_day) {
    if (dnd == NULL) {
        return false;
    }
    if (dnd->snooze_until_ms > 0 && now_wall_ms < dnd->snooze_until_ms) {
        return true;
    }
    return dnd->has_quiet_hours &&
           dnd_quiet_hours_contain(dnd->quiet_start_min, dnd->quiet_end_min, local_minute_of_day);
}

static bool notify_is_digit(char c) {
    return c >= '0' && c <= '9';
}

bool dnd_parse_time(StrSlice text, uint16_t *out_minute) {
    if (out_minute == NULL || text.ptr == NULL || (text.len != 4 && text.len != 5)) {
        return false;
    }
    size_t colon = text.len - 3u;  // "H:MM" or "HH:MM".
    if (text.ptr[colon] != ':') {
        return false;
    }
    for (size_t i = 0; i < text.len; i++) {
        if (i != colon && !notify_is_digit(text.ptr[i])) {
            return false;
        }
    }
    uint32_t hours = (uint32_t)(text.ptr[0] - '0');
    if (colon == 2u) {
        hours = hours * 10u + (uint32_t)(text.ptr[1] - '0');
    }
    uint32_t minutes = (uint32_t)(text.ptr[colon + 1u] - '0') * 10u + (uint32_t)(text.ptr[colon + 2u] - '0');
    if (hours > 23u || minutes > 59u) {
        return false;
    }
    *out_minute = (uint16_t)(hours * 60u + minutes);
    return true;
}

static char notify_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool notify_is_word_char(char c) {
    // Bytes >= 0x80 belong to multi-byte UTF-8 letters: treat them as word characters.
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || notify_is_digit(c) || c == '_' ||
           (unsigned char)c >= 0x80u;
}

static StrSlice notify_trim(StrSlice s) {
    while (s.len > 0 && (s.ptr[0] == ' ' || s.ptr[0] == '\t')) {
        s.ptr++;
        s.len--;
    }
    while (s.len > 0 && (s.ptr[s.len - 1u] == ' ' || s.ptr[s.len - 1u] == '\t')) {
        s.len--;
    }
    return s;
}

static bool keyword_list_has(const KeywordList *list, const char *word) {
    for (uint32_t i = 0; i < list->count; i++) {
        if (strcmp(list->words[i], word) == 0) {
            return true;
        }
    }
    return false;
}

static bool keyword_list_add(KeywordList *list, StrSlice word) {
    if (word.len > NOTIFY_MAX_KEYWORD_BYTES || !utf8_is_valid(word.ptr, word.len)) {
        return false;
    }
    char lowered[NOTIFY_MAX_KEYWORD_BYTES + 1];
    for (size_t i = 0; i < word.len; i++) {
        lowered[i] = notify_lower(word.ptr[i]);
    }
    lowered[word.len] = '\0';
    if (keyword_list_has(list, lowered)) {
        return true;
    }
    if (list->count >= NOTIFY_MAX_KEYWORDS) {
        return false;
    }
    memcpy(list->words[list->count++], lowered, word.len + 1u);
    return true;
}

bool keyword_list_parse(StrSlice csv, KeywordList *out) {
    if (out == NULL || (csv.len > 0 && csv.ptr == NULL)) {
        return false;
    }
    KeywordList list = {0};
    size_t start = 0;
    for (size_t i = 0; i <= csv.len; i++) {
        if (i < csv.len && csv.ptr[i] != ',') {
            continue;
        }
        StrSlice word = notify_trim(str_make(csv.ptr + start, i - start));
        if (word.len > 0 && !keyword_list_add(&list, word)) {
            return false;
        }
        start = i + 1u;
    }
    *out = list;
    return true;
}

static bool keyword_matches_at(StrSlice text, size_t at, const char *word, size_t len) {
    for (size_t k = 0; k < len; k++) {
        if (notify_lower(text.ptr[at + k]) != word[k]) {
            return false;
        }
    }
    bool is_start_ok = at == 0 || !notify_is_word_char(text.ptr[at - 1u]);
    bool is_end_ok = at + len == text.len || !notify_is_word_char(text.ptr[at + len]);
    return is_start_ok && is_end_ok;
}

bool keyword_list_matches(const KeywordList *list, StrSlice text) {
    if (list == NULL || text.ptr == NULL) {
        return false;
    }
    for (uint32_t w = 0; w < list->count; w++) {
        size_t len = strlen(list->words[w]);
        for (size_t i = 0; len > 0 && i + len <= text.len; i++) {
            if (keyword_matches_at(text, i, list->words[w], len)) {
                return true;
            }
        }
    }
    return false;
}

NotifyLevel notify_effective_level(NotifyLevel level, bool is_dm) {
    if (level == NOTIFY_LEVEL_DEFAULT) {
        return is_dm ? NOTIFY_LEVEL_ALL : NOTIFY_LEVEL_MENTIONS;
    }
    return level;
}

NotifyDecision notify_decide(const NotifyInput *in) {
    NotifyDecision out = {0};
    if (in == NULL || in->is_own_message) {
        return out;
    }
    NotifyLevel level = notify_effective_level(in->level, in->is_dm);
    // Personal: written to us, naming us, our group, or a word we watch.
    // These still count (badge, Activity) through a mute and "Nothing";
    // they still alert through a mute, but "Nothing" means no alerts at all.
    bool is_personal = in->is_dm || (in->mention_hits & (MENTION_HIT_DIRECT | MENTION_HIT_GROUP)) != 0 ||
                       in->is_keyword;
    bool is_broadcast = (in->mention_hits & MENTION_HIT_BROADCAST) != 0 && !in->is_muted &&
                        level != NOTIFY_LEVEL_NOTHING;
    out.counts_as_mention = is_personal || is_broadcast;
    bool wants_alert = in->is_muted ? (is_personal && !in->is_dm)  // A muted DM stays quiet.
                                    : (out.counts_as_mention || level == NOTIFY_LEVEL_ALL);
    if (level == NOTIFY_LEVEL_NOTHING) {
        wants_alert = false;
    }
    out.should_alert = wants_alert && in->is_fresh && in->desktop_enabled && !in->is_dnd && !in->is_viewing;
    out.should_sound = out.should_alert && in->sounds_enabled;
    return out;
}

// Bytes in the UTF-8 sequence that starts with `lead` (input is valid UTF-8).
static size_t notify_utf8_len(unsigned char lead) {
    if (lead < 0x80u) {
        return 1;
    }
    if (lead < 0xE0u) {
        return 2;
    }
    return (lead < 0xF0u) ? 3u : 4u;
}

#define NOTIFY_CLEAN_SCRATCH_BYTES 512u

void notify_clean_banner_text(StrSlice in, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (in.ptr == NULL || !utf8_is_valid(in.ptr, in.len)) {
        return;
    }
    // Bidi controls (which can make a banner read differently from the
    // message) and combining-mark floods go first, as in the chat view.
    char text[NOTIFY_CLEAN_SCRATCH_BYTES];
    size_t prefix = utf8_floor_boundary(in.ptr, in.len, sizeof(text));
    size_t text_len = unicode_sanitize(str_make(in.ptr, prefix), text, sizeof(text));
    size_t n = 0;
    size_t start = 0;
    if (text_len > 0 && text[0] == '-' && cap > 4) {
        memcpy(out, "\xE2\x80\x90", 3);  // U+2010 HYPHEN
        n = 3;
        start = 1;
    }
    size_t limit = start + utf8_floor_boundary(&text[start], text_len - start, cap - 1u - n);
    for (size_t i = start; i < limit;) {
        const unsigned char *p = (const unsigned char *)&text[i];
        size_t len = notify_utf8_len(p[0]);
        bool is_c0 = len == 1 && (p[0] < 0x20u || p[0] == 0x7Fu);
        bool is_c1 = len == 2 && p[0] == 0xC2u && p[1] <= 0x9Fu;  // U+0080..U+009F
        if (len == 1 && (p[0] == '\n' || p[0] == '\t')) {
            out[n++] = ' ';
        } else if (!is_c0 && !is_c1) {
            memcpy(&out[n], p, len);  // Fits: limit - start <= cap - 1 - (prefix bytes).
            n += len;
        }
        i += len;
    }
    out[n] = '\0';
}
