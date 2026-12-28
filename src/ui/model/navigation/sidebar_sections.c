#include "ui/model/navigation/sidebar_sections.h"

#include <string.h>

#include "ui/model/sync/crdt.h"

#define SIDEBAR_BLOB_VERSION 1u
#define SIDEBAR_FLAG_UNREADS_ONLY 0x01u
#define SIDEBAR_FLAG_STARRED_COLLAPSED 0x02u
#define SIDEBAR_FLAG_CHANNELS_COLLAPSED 0x04u
#define SIDEBAR_FLAG_DMS_COLLAPSED 0x08u
#define SIDEBAR_FLAG_MASK 0x0Fu

void sidebar_init(SidebarLayout *layout) {
    if (layout != NULL) {
        memset(layout, 0, sizeof(*layout));
    }
}

static bool sidebar_name_is_valid(StrSlice name) {
    return name.len > 0 && name.len <= SIDEBAR_MAX_NAME_BYTES && utf8_is_valid(name.ptr, name.len) &&
           !str_has_control_chars(name, false);
}

static int32_t sidebar_section_index(const SidebarLayout *layout, uint32_t section_id) {
    for (uint32_t i = 0; section_id != 0 && i < layout->section_count; i++) {
        if (layout->sections[i].id == section_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void sidebar_copy_name(char *out, StrSlice name) {
    memcpy(out, name.ptr, name.len);
    out[name.len] = '\0';
}

ErrCode sidebar_section_create(SidebarLayout *layout, StrSlice name, uint32_t *out_id) {
    if (layout == NULL || !sidebar_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    if (layout->section_count >= SIDEBAR_MAX_SECTIONS) {
        return ERR_LIMIT_REACHED;
    }
    uint32_t id = 1;
    for (uint32_t i = 0; i < layout->section_count; i++) {
        if (layout->sections[i].id >= id) {
            id = layout->sections[i].id + 1u;
        }
    }
    SidebarSection *section = &layout->sections[layout->section_count];
    memset(section, 0, sizeof(*section));
    section->id = id;
    sidebar_copy_name(section->name, name);
    layout->section_count++;
    if (out_id != NULL) {
        *out_id = id;
    }
    return ERR_OK;
}

ErrCode sidebar_section_rename(SidebarLayout *layout, uint32_t section_id, StrSlice name) {
    int32_t i = (layout != NULL) ? sidebar_section_index(layout, section_id) : -1;
    if (i < 0 || !sidebar_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    sidebar_copy_name(layout->sections[i].name, name);
    return ERR_OK;
}

ErrCode sidebar_section_delete(SidebarLayout *layout, uint32_t section_id) {
    int32_t i = (layout != NULL) ? sidebar_section_index(layout, section_id) : -1;
    if (i < 0) {
        return ERR_INVALID_ARG;
    }
    memmove(&layout->sections[i], &layout->sections[i + 1],
            (size_t)(layout->section_count - (uint32_t)i - 1u) * sizeof(SidebarSection));
    layout->section_count--;
    uint32_t kept = 0;
    for (uint32_t j = 0; j < layout->assignment_count; j++) {
        if (layout->assignments[j].section_id != section_id) {
            layout->assignments[kept] = layout->assignments[j];
            kept++;
        }
    }
    layout->assignment_count = kept;
    return ERR_OK;
}

ErrCode sidebar_section_move(SidebarLayout *layout, uint32_t section_id, int delta) {
    int32_t i = (layout != NULL) ? sidebar_section_index(layout, section_id) : -1;
    if (i < 0 || (delta != -1 && delta != 1)) {
        return ERR_INVALID_ARG;
    }
    int32_t j = i + delta;
    if (j < 0 || (uint32_t)j >= layout->section_count) {
        return ERR_OK;
    }
    SidebarSection tmp = layout->sections[i];
    layout->sections[i] = layout->sections[j];
    layout->sections[j] = tmp;
    return ERR_OK;
}

static int32_t sidebar_assignment_index(const SidebarLayout *layout, uint64_t channel_id) {
    for (uint32_t i = 0; i < layout->assignment_count; i++) {
        if (layout->assignments[i].channel_id == channel_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void sidebar_unassign_at(SidebarLayout *layout, int32_t i) {
    layout->assignments[i] = layout->assignments[layout->assignment_count - 1u];
    layout->assignment_count--;
}

ErrCode sidebar_assign(SidebarLayout *layout, uint64_t channel_id, uint32_t section_id) {
    if (layout == NULL || channel_id == 0 || (section_id != 0 && sidebar_section_index(layout, section_id) < 0)) {
        return ERR_INVALID_ARG;
    }
    int32_t i = sidebar_assignment_index(layout, channel_id);
    if (section_id == 0) {
        if (i >= 0) {
            sidebar_unassign_at(layout, i);
        }
        return ERR_OK;
    }
    if (i >= 0) {
        layout->assignments[i].section_id = section_id;
        return ERR_OK;
    }
    if (layout->assignment_count >= SIDEBAR_MAX_ASSIGNMENTS) {
        return ERR_LIMIT_REACHED;
    }
    layout->assignments[layout->assignment_count].channel_id = channel_id;
    layout->assignments[layout->assignment_count].section_id = section_id;
    layout->assignment_count++;
    return ERR_OK;
}

uint32_t sidebar_section_of(const SidebarLayout *layout, uint64_t channel_id) {
    int32_t i = (layout != NULL) ? sidebar_assignment_index(layout, channel_id) : -1;
    return (i >= 0) ? layout->assignments[i].section_id : 0u;
}

bool sidebar_is_starred(const SidebarLayout *layout, uint64_t channel_id) {
    for (uint32_t i = 0; layout != NULL && i < layout->starred_count; i++) {
        if (layout->starred[i] == channel_id) {
            return true;
        }
    }
    return false;
}

ErrCode sidebar_set_starred(SidebarLayout *layout, uint64_t channel_id, bool is_starred) {
    if (layout == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    for (uint32_t i = 0; i < layout->starred_count; i++) {
        if (layout->starred[i] == channel_id) {
            if (!is_starred) {
                memmove(&layout->starred[i], &layout->starred[i + 1u],
                        (layout->starred_count - i - 1u) * sizeof(uint64_t));
                layout->starred_count--;
            }
            return ERR_OK;
        }
    }
    if (!is_starred) {
        return ERR_OK;
    }
    if (layout->starred_count >= SIDEBAR_MAX_STARRED) {
        return ERR_LIMIT_REACHED;
    }
    layout->starred[layout->starred_count] = channel_id;
    layout->starred_count++;
    return ERR_OK;
}

static uint32_t sidebar_custom_rank(const SidebarLayout *layout, uint64_t channel_id) {
    for (uint32_t i = 0; i < layout->custom_order_count; i++) {
        if (layout->custom_order[i] == channel_id) {
            return i;
        }
    }
    return UINT32_MAX;
}

static void sidebar_custom_remove(SidebarLayout *layout, uint64_t channel_id) {
    for (uint32_t i = 0; i < layout->custom_order_count; i++) {
        if (layout->custom_order[i] == channel_id) {
            memmove(&layout->custom_order[i], &layout->custom_order[i + 1u],
                    (layout->custom_order_count - i - 1u) * sizeof(uint64_t));
            layout->custom_order_count--;
            return;
        }
    }
}

static ErrCode sidebar_reorder_match_group(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id) {
    if (sidebar_is_starred(layout, target_id)) {
        return sidebar_set_starred(layout, dragged_id, true);
    }
    uint32_t target_sec = sidebar_section_of(layout, target_id);
    if (target_sec != sidebar_section_of(layout, dragged_id)) {
        ErrCode err = sidebar_assign(layout, dragged_id, target_sec);
        if (err != ERR_OK) {
            return err;
        }
    }
    return sidebar_set_starred(layout, dragged_id, false);
}

static ErrCode sidebar_channel_reorder_impl(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id,
                                            bool insert_after) {
    if (layout == NULL || dragged_id == 0 || target_id == 0 || dragged_id == target_id) {
        return ERR_INVALID_ARG;
    }
    uint32_t added = (sidebar_custom_rank(layout, dragged_id) == UINT32_MAX ? 1u : 0u) +
                     (sidebar_custom_rank(layout, target_id) == UINT32_MAX ? 1u : 0u);
    if (layout->custom_order_count + added > SIDEBAR_MAX_ASSIGNMENTS) {
        return ERR_LIMIT_REACHED;
    }
    ErrCode err = sidebar_reorder_match_group(layout, dragged_id, target_id);
    if (err != ERR_OK) {
        return err;
    }
    sidebar_custom_remove(layout, dragged_id);
    uint32_t pos = sidebar_custom_rank(layout, target_id);
    if (pos == UINT32_MAX) {
        layout->custom_order[layout->custom_order_count++] = insert_after ? target_id : dragged_id;
        layout->custom_order[layout->custom_order_count++] = insert_after ? dragged_id : target_id;
    } else {
        uint32_t at = insert_after ? (pos + 1u) : pos;
        if (at < layout->custom_order_count) {
            memmove(&layout->custom_order[at + 1u], &layout->custom_order[at],
                    (size_t)(layout->custom_order_count - at) * sizeof(uint64_t));
        }
        layout->custom_order[at] = dragged_id;
        layout->custom_order_count++;
    }
    layout->sort = SIDEBAR_SORT_CUSTOM;
    return ERR_OK;
}

ErrCode sidebar_channel_reorder(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id) {
    return sidebar_channel_reorder_impl(layout, dragged_id, target_id, false);
}

ErrCode sidebar_channel_reorder_after(SidebarLayout *layout, uint64_t dragged_id, uint64_t target_id) {
    return sidebar_channel_reorder_impl(layout, dragged_id, target_id, true);
}

bool sidebar_group_accepts_channel(SidebarGroupKind kind, bool is_direct) {
    switch (kind) {
    case SIDEBAR_GROUP_STARRED:  return true;
    case SIDEBAR_GROUP_SECTION:  return true;
    case SIDEBAR_GROUP_CHANNELS: return !is_direct;
    case SIDEBAR_GROUP_DIRECT:   return is_direct;
    }
    return false;
}

ErrCode sidebar_channel_move_to_group(SidebarLayout *layout, uint64_t channel_id,
                                      SidebarGroupKind kind, uint32_t section_id) {
    if (layout == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    switch (kind) {
    case SIDEBAR_GROUP_STARRED:
        return sidebar_set_starred(layout, channel_id, true);
    case SIDEBAR_GROUP_SECTION: {
        if (section_id == 0) {
            return ERR_INVALID_ARG;
        }
        ErrCode err = sidebar_assign(layout, channel_id, section_id);
        if (err != ERR_OK) {
            return err;
        }
        return sidebar_set_starred(layout, channel_id, false);
    }
    case SIDEBAR_GROUP_CHANNELS:
    case SIDEBAR_GROUP_DIRECT: {
        ErrCode err = sidebar_assign(layout, channel_id, 0u);
        if (err != ERR_OK) {
            return err;
        }
        return sidebar_set_starred(layout, channel_id, false);
    }
    }
    return ERR_INVALID_ARG;
}

void sidebar_forget_channel(SidebarLayout *layout, uint64_t channel_id) {
    if (layout == NULL) {
        return;
    }
    (void)sidebar_set_starred(layout, channel_id, false);
    sidebar_custom_remove(layout, channel_id);
    int32_t i = sidebar_assignment_index(layout, channel_id);
    if (i >= 0) {
        sidebar_unassign_at(layout, i);
    }
}

static uint8_t sidebar_flags(const SidebarLayout *layout) {
    uint8_t flags = 0;
    flags |= layout->is_unreads_only ? SIDEBAR_FLAG_UNREADS_ONLY : 0u;
    flags |= layout->is_starred_collapsed ? SIDEBAR_FLAG_STARRED_COLLAPSED : 0u;
    flags |= layout->is_channels_collapsed ? SIDEBAR_FLAG_CHANNELS_COLLAPSED : 0u;
    flags |= layout->is_dms_collapsed ? SIDEBAR_FLAG_DMS_COLLAPSED : 0u;
    return flags;
}

ErrCode sidebar_encode(const SidebarLayout *layout, uint8_t *out, size_t cap, size_t *out_len) {
    if (layout == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    CrdtWriter w = crdt_writer(out, cap);
    crdt_put_u8(&w, SIDEBAR_BLOB_VERSION);
    crdt_put_u8(&w, sidebar_flags(layout));
    crdt_put_u8(&w, (uint8_t)layout->sort);
    crdt_put_u8(&w, (uint8_t)layout->section_count);
    for (uint32_t i = 0; i < layout->section_count; i++) {
        const SidebarSection *s = &layout->sections[i];
        crdt_put_u64(&w, s->id);
        crdt_put_u8(&w, s->is_collapsed ? 1u : 0u);
        crdt_put_text(&w, str_from_cstr(s->name));
    }
    crdt_put_u16(&w, (uint16_t)layout->assignment_count);
    for (uint32_t i = 0; i < layout->assignment_count; i++) {
        crdt_put_u64(&w, layout->assignments[i].channel_id);
        crdt_put_u64(&w, layout->assignments[i].section_id);
    }
    crdt_put_u8(&w, (uint8_t)layout->starred_count);
    for (uint32_t i = 0; i < layout->starred_count; i++) {
        crdt_put_u64(&w, layout->starred[i]);
    }
    if (layout->custom_order_count > 0) {
        crdt_put_u16(&w, (uint16_t)layout->custom_order_count);
        for (uint32_t i = 0; i < layout->custom_order_count; i++) {
            crdt_put_u64(&w, layout->custom_order[i]);
        }
    }
    if (!w.is_ok) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.len;
    return ERR_OK;
}

static bool sidebar_decode_header(CrdtReader *r, SidebarLayout *l) {
    uint8_t version = crdt_get_u8(r);
    uint8_t flags = crdt_get_u8(r);
    uint8_t sort = crdt_get_u8(r);
    if (version != SIDEBAR_BLOB_VERSION || (flags & ~SIDEBAR_FLAG_MASK) != 0 || sort > SIDEBAR_SORT_CUSTOM) {
        return false;
    }
    l->is_unreads_only = (flags & SIDEBAR_FLAG_UNREADS_ONLY) != 0;
    l->is_starred_collapsed = (flags & SIDEBAR_FLAG_STARRED_COLLAPSED) != 0;
    l->is_channels_collapsed = (flags & SIDEBAR_FLAG_CHANNELS_COLLAPSED) != 0;
    l->is_dms_collapsed = (flags & SIDEBAR_FLAG_DMS_COLLAPSED) != 0;
    l->sort = (SidebarSort)sort;
    return r->is_ok;
}

static bool sidebar_decode_sections(CrdtReader *r, SidebarLayout *l) {
    uint8_t count = crdt_get_u8(r);
    if (count > SIDEBAR_MAX_SECTIONS) {
        return false;
    }
    for (uint8_t i = 0; i < count && r->is_ok; i++) {
        uint64_t id = crdt_get_u64(r);
        uint8_t collapsed = crdt_get_u8(r);
        StrSlice name = crdt_get_text(r, SIDEBAR_MAX_NAME_BYTES, false);
        if (id == 0 || id > UINT32_MAX || collapsed > 1u || !sidebar_name_is_valid(name) ||
            sidebar_section_index(l, (uint32_t)id) >= 0) {
            return false;
        }
        SidebarSection *s = &l->sections[l->section_count];
        s->id = (uint32_t)id;
        s->is_collapsed = collapsed != 0;
        sidebar_copy_name(s->name, name);
        l->section_count++;
    }
    return r->is_ok;
}

static bool sidebar_decode_lists(CrdtReader *r, SidebarLayout *l) {
    uint16_t assignments = crdt_get_u16(r);
    if (assignments > SIDEBAR_MAX_ASSIGNMENTS) {
        return false;
    }
    for (uint16_t i = 0; i < assignments && r->is_ok; i++) {
        uint64_t channel_id = crdt_get_u64(r);
        uint64_t section_id = crdt_get_u64(r);
        if (section_id == 0 || section_id > UINT32_MAX ||
            sidebar_assign(l, channel_id, (uint32_t)section_id) != ERR_OK) {
            return false;
        }
    }
    uint8_t starred = crdt_get_u8(r);
    if (starred > SIDEBAR_MAX_STARRED) {
        return false;
    }
    for (uint8_t i = 0; i < starred && r->is_ok; i++) {
        if (sidebar_set_starred(l, crdt_get_u64(r), true) != ERR_OK) {
            return false;
        }
    }
    if (r->is_ok && r->pos < r->data.len) {
        uint16_t custom_n = crdt_get_u16(r);
        if (custom_n > SIDEBAR_MAX_ASSIGNMENTS) {
            return false;
        }
        for (uint16_t i = 0; i < custom_n && r->is_ok; i++) {
            uint64_t ch_id = crdt_get_u64(r);
            if (ch_id == 0 || sidebar_custom_rank(l, ch_id) != UINT32_MAX) {
                return false;
            }
            l->custom_order[l->custom_order_count++] = ch_id;
        }
    }
    return crdt_reader_done(r);
}

ErrCode sidebar_decode(ByteSlice blob, SidebarLayout *out_layout) {
    if (out_layout == NULL || blob.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    static SidebarLayout scratch;
    sidebar_init(&scratch);
    CrdtReader r = crdt_reader(blob);
    bool is_ok = sidebar_decode_header(&r, &scratch) && sidebar_decode_sections(&r, &scratch) &&
                 sidebar_decode_lists(&r, &scratch);
    if (!is_ok) {
        return ERR_MALFORMED_PACKET;
    }
    *out_layout = scratch;
    return ERR_OK;
}

static char sidebar_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int sidebar_compare_labels(StrSlice a, StrSlice b) {
    size_t n = (a.len < b.len) ? a.len : b.len;
    for (size_t i = 0; i < n; i++) {
        char x = sidebar_lower(a.ptr[i]);
        char y = sidebar_lower(b.ptr[i]);
        if (x != y) {
            return (int)(unsigned char)x - (int)(unsigned char)y;
        }
    }
    return (a.len < b.len) ? -1 : (int)(a.len > b.len);
}

static bool sidebar_after(const SidebarLayout *layout, const SidebarChannelInfo *a, const SidebarChannelInfo *b) {
    if (layout->sort == SIDEBAR_SORT_CUSTOM) {
        uint32_t ra = sidebar_custom_rank(layout, a->id);
        uint32_t rb = sidebar_custom_rank(layout, b->id);
        if (ra != rb) {
            return ra > rb;
        }
    } else if (layout->sort == SIDEBAR_SORT_RECENT && a->last_activity_ms != b->last_activity_ms) {
        return a->last_activity_ms < b->last_activity_ms;
    }
    return sidebar_compare_labels(a->label, b->label) > 0;
}

static void sidebar_sort_rows(const SidebarLayout *layout, const SidebarChannelInfo *infos, uint32_t *rows,
                              uint32_t n) {
    for (uint32_t i = 1; i < n; i++) {
        uint32_t k = rows[i];
        uint32_t j = i;
        while (j > 0 && sidebar_after(layout, &infos[rows[j - 1u]], &infos[k])) {
            rows[j] = rows[j - 1u];
            j--;
        }
        rows[j] = k;
    }
}

typedef struct {
    SidebarGroupKind kind;
    uint32_t section_id;
} SidebarGroupKey;

static bool sidebar_row_belongs(const SidebarLayout *layout, const SidebarChannelInfo *info, SidebarGroupKey key) {
    bool is_starred = sidebar_is_starred(layout, info->id);
    uint32_t section = sidebar_section_of(layout, info->id);
    switch (key.kind) {
    case SIDEBAR_GROUP_STARRED:  return is_starred;
    case SIDEBAR_GROUP_SECTION:  return !is_starred && section == key.section_id;
    case SIDEBAR_GROUP_CHANNELS: return !is_starred && section == 0 && !info->is_direct;
    case SIDEBAR_GROUP_DIRECT:   return !is_starred && section == 0 && info->is_direct;
    }
    return false;
}

static void sidebar_add_group(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count,
                              SidebarGroup group, SidebarView *view) {
    SidebarGroupKey key = {.kind = group.kind, .section_id = group.section_id};
    group.first = view->row_count;
    group.count = 0;
    for (size_t i = 0; i < count && view->row_count < SIDEBAR_MAX_ASSIGNMENTS; i++) {
        const SidebarChannelInfo *info = &infos[i];
        bool is_hidden = layout->is_unreads_only && !info->has_unread && !info->is_active;
        if (!is_hidden && sidebar_row_belongs(layout, info, key)) {
            view->rows[view->row_count] = (uint32_t)i;
            view->row_count++;
            group.count++;
        }
    }
    sidebar_sort_rows(layout, infos, &view->rows[group.first], group.count);
    bool is_kept = group.count > 0 || group.kind == SIDEBAR_GROUP_SECTION;
    if (is_kept && view->group_count < SIDEBAR_MAX_GROUPS) {
        view->groups[view->group_count] = group;
        view->group_count++;
    } else {
        view->row_count = group.first;
    }
}

void sidebar_build_view(const SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count,
                        SidebarView *out_view) {
    memset(out_view, 0, sizeof(*out_view));
    if (layout == NULL || infos == NULL) {
        return;
    }
    SidebarGroup starred = {.kind = SIDEBAR_GROUP_STARRED, .title = "Starred",
                            .is_collapsed = layout->is_starred_collapsed};
    sidebar_add_group(layout, infos, count, starred, out_view);
    for (uint32_t i = 0; i < layout->section_count; i++) {
        const SidebarSection *s = &layout->sections[i];
        SidebarGroup g = {.kind = SIDEBAR_GROUP_SECTION, .section_id = s->id, .title = s->name,
                          .is_collapsed = s->is_collapsed};
        sidebar_add_group(layout, infos, count, g, out_view);
    }
    SidebarGroup channels = {.kind = SIDEBAR_GROUP_CHANNELS, .title = "Channels",
                             .is_collapsed = layout->is_channels_collapsed};
    sidebar_add_group(layout, infos, count, channels, out_view);
    SidebarGroup direct = {.kind = SIDEBAR_GROUP_DIRECT, .title = "Direct messages",
                           .is_collapsed = layout->is_dms_collapsed};
    sidebar_add_group(layout, infos, count, direct, out_view);
}

void sidebar_seed_custom_order(SidebarLayout *layout, const SidebarChannelInfo *infos, size_t count) {
    if (layout == NULL || infos == NULL || count == 0) {
        return;
    }
    static SidebarLayout probe;
    static SidebarView view;
    probe = *layout;
    probe.is_unreads_only = false;
    sidebar_build_view(&probe, infos, count, &view);
    if (layout->sort != SIDEBAR_SORT_CUSTOM) {
        layout->custom_order_count = 0;
    }
    for (uint32_t i = 0; i < view.row_count && layout->custom_order_count < SIDEBAR_MAX_ASSIGNMENTS; i++) {
        uint64_t id = infos[view.rows[i]].id;
        if (id != 0 && sidebar_custom_rank(layout, id) == UINT32_MAX) {
            layout->custom_order[layout->custom_order_count++] = id;
        }
    }
}
