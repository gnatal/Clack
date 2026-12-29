#include "ui/components/dialogs/channel_views.h"

#include "ui/components/widgets/icon.h"

#include <stdio.h>
#include <string.h>

#include "ui/render/clay_util.h"
#include "ui/components/chat/input_bar.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define CV_LIST_MAX_SHOWN 200u

static void cv_text(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = (font == FONT_ID_BOLD) ? FONT_SIZE_BODY : FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void cv_small(StrSlice text, Clay_Color color) {
    cv_text(text, FONT_ID_SMALL, color);
}

static void cv_button_sized(ChannelAction action, uint32_t param, StrSlice label, bool is_primary, bool is_selected,
                            bool is_grow) {
    Clay_ElementId id = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(action, param));
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = is_primary ? THEME_BUTTON : (Clay_Color){0};
    if (is_selected) {
        bg = THEME_ROW_ACTIVE;
    } else if (is_hover) {
        bg = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    }
    Clay_Color fg = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {.sizing = {.width = is_grow ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0)},
                   .padding = {8, 8, 5, 5}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_selected ? THEME_ROW_ACTIVE_TEXT : fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void cv_button(ChannelAction action, uint32_t param, const char *label, bool is_primary) {
    cv_button_sized(action, param, str_from_cstr(label), is_primary, false, false);
}

static void cv_field(const AppState *state, uint32_t slot, const char *label, const char *placeholder,
                     Arena *frame) {
    if (label != NULL) {
        cv_small(str_from_cstr(label), THEME_TEXT_DIM);
    }
    InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + slot);
    input_bar_field(state, &state->modal_inputs[slot], str_from_cstr(placeholder), slot == state->modal_focus,
                    index, false, frame);
}

static void cv_result(const AppState *state) {
    if (state->chan->result[0] != '\0') {
        cv_small(str_from_cstr(state->chan->result),
                 state->chan->is_result_error ? THEME_STATUS_ERROR : THEME_STATUS_OK);
    }
}

#define CV_ROW CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})

static bool cv_matches(const char *haystack, StrSlice needle) {
    size_t len = strlen(haystack);
    if (needle.len == 0) {
        return true;
    }
    for (size_t i = 0; i + needle.len <= len; i++) {
        if (memcmp(haystack + i, needle.ptr, needle.len) == 0) {
            return true;
        }
    }
    return false;
}

static void cv_browser_row(const AppState *state, uint32_t index, Arena *frame) {
    const AppDirEntry *entry = &state->chan->directory[index];
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 8,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .padding = {0, 0, 3, 3}},
          .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}}}) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 1},
              .clip = {.horizontal = true}}) {
            cv_text(ui_frame_format(frame, "# %s%s", entry->name, entry->is_archived ? "  (archived)" : ""),
                    FONT_ID_SMALL_BOLD, THEME_TEXT);
            cv_small(ui_frame_format(frame, "%u member%s%s%s", entry->member_count,
                                     (entry->member_count == 1u) ? "" : "s", (entry->topic[0] != '\0') ? " - " : "",
                                     entry->topic),
                     THEME_TEXT_DIM);
        }
        cv_button(CH_ACT_BROWSE_JOIN, index, entry->is_member ? "Open" : "Join", false);
    }
}

static bool cv_browser_after(BrowserSort sort, const AppDirEntry *a, const AppDirEntry *b) {
    if (sort == BROWSE_SORT_MEMBERS && a->member_count != b->member_count) {
        return a->member_count < b->member_count;
    }
    if (sort == BROWSE_SORT_NEWEST && a->id != b->id) {
        return a->id < b->id;
    }
    return strcmp(a->name, b->name) > 0;
}

static void cv_browser(const AppState *state, Arena *frame) {
    const AppChannels *chan = state->chan;
    cv_field(state, 0, NULL, "Search channels", frame);
    CV_ROW {
        cv_small(str_from_cstr("Sort:"), THEME_TEXT_DIM);
        cv_button_sized(CH_ACT_BROWSE_SORT, BROWSE_SORT_ALPHA, str_from_cstr("A-Z"), false,
                        chan->browse_sort == BROWSE_SORT_ALPHA, false);
        cv_button_sized(CH_ACT_BROWSE_SORT, BROWSE_SORT_MEMBERS, str_from_cstr("Most members"), false,
                        chan->browse_sort == BROWSE_SORT_MEMBERS, false);
        cv_button_sized(CH_ACT_BROWSE_SORT, BROWSE_SORT_NEWEST, str_from_cstr("Newest"), false,
                        chan->browse_sort == BROWSE_SORT_NEWEST, false);
    }
    StrSlice filter = input_edit_trimmed(&state->modal_inputs[0]);
    uint32_t order[APP_DIRECTORY_MAX];
    uint32_t shown = 0;
    for (uint32_t i = 0; i < chan->directory_count && shown < APP_DIRECTORY_MAX; i++) {
        if (cv_matches(chan->directory[i].name, filter) || cv_matches(chan->directory[i].topic, filter)) {
            order[shown++] = i;
        }
    }
    for (uint32_t i = 1; i < shown; i++) {
        uint32_t key = order[i];
        uint32_t j = i;
        while (j > 0 && cv_browser_after(chan->browse_sort, &chan->directory[order[j - 1u]], &chan->directory[key])) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = key;
    }
    for (uint32_t i = 0; i < shown; i++) {
        cv_browser_row(state, order[i], frame);
    }
    if (chan->is_directory_loading) {
        cv_small(str_from_cstr("Loading channels..."), THEME_TEXT_DIM);
    } else if (shown == 0) {
        cv_small(str_from_cstr("No channels match. Private channels appear only to their members."),
                 THEME_TEXT_DIM);
    }
    cv_result(state);
}

static void cv_details_sections(const AppState *state, const DirChannel *channel, Arena *frame) {
    const SidebarLayout *layout = &state->chan->layout;
    uint32_t current = sidebar_section_of(layout, channel->id);
    cv_small(str_from_cstr("Sidebar section"), THEME_TEXT_DIM);
    CLAY({.layout = {.childGap = 6, .sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
        cv_button_sized(CH_ACT_MOVE_TO_SECTION, 0, str_from_cstr("Default"), false, current == 0, false);
        for (uint32_t i = 0; i < layout->section_count; i++) {
            cv_button_sized(CH_ACT_MOVE_TO_SECTION, i + 1u, ui_frame_format(frame, "%s", layout->sections[i].name),
                            false, current == layout->sections[i].id, false);
        }
    }
}

static void cv_details_owner(const AppState *state, const DirChannel *channel, Arena *frame) {
    cv_field(state, 2, "Name", "channel-name", frame);
    CV_ROW {
        cv_button(CH_ACT_RENAME, 0, "Rename", false);
        cv_button(CH_ACT_TOGGLE_PRIVATE, 0, channel->is_private ? "Make public" : "Make private", false);
        cv_button(channel->is_archived ? CH_ACT_UNARCHIVE : CH_ACT_ARCHIVE, 0,
                  channel->is_archived ? "Unarchive" : "Archive", false);
        if (!app_is_guest(state)) {
            cv_button(CH_ACT_GUEST_OPEN, 0, "Guest invite...", false);
        }
    }
    cv_field(state, 3, "Delete for everyone: type the channel's name", channel->name, frame);
    cv_button(CH_ACT_DELETE, 0, "Delete channel", false);
}

static void cv_details_channel(const AppState *state, const DirChannel *channel, Arena *frame) {
    const DirUser *creator = dir_find_user(&state->dir, channel->creator_id);
    cv_small(ui_frame_format(frame, "%s channel%s%s%s", channel->is_private ? "Private" : "Public",
                             channel->is_archived ? " - archived (read-only)" : "",
                             (creator != NULL) ? " - created by " : "",
                             (creator != NULL) ? dir_user_label(creator) : ""),
             THEME_TEXT_DIM);
    cv_field(state, 0, "Topic", "What this channel is about right now", frame);
    cv_button(CH_ACT_SAVE_TOPIC, 0, "Save topic", false);
    cv_field(state, 1, "Description", "A longer description", frame);
    cv_button(CH_ACT_SAVE_DESCRIPTION, 0, "Save description", false);
    if (channel->creator_id == state->self_user_id && state->self_user_id != 0) {
        cv_details_owner(state, channel, frame);
    }
}

static void cv_details(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    bool is_starred = sidebar_is_starred(&state->chan->layout, channel->id);
    CV_ROW {
        cv_button_sized(CH_ACT_STAR_TOGGLE, 0, str_from_cstr(is_starred ? "Starred" : "Star"), false, is_starred,
                        false);
        if (channel->is_group_dm && !app_is_guest(state)) {
            cv_button(CH_ACT_CONVERT_OPEN, 0, "Convert to private channel...", false);
        }
    }
    cv_details_sections(state, channel, frame);
    if (channel->dm_peer_id == 0 && !channel->is_group_dm) {
        cv_details_channel(state, channel, frame);
    } else if (channel->is_group_dm) {
        size_t first = 0;
        size_t count = dir_channel_members(&state->dir, channel->id, &first);
        cv_small(ui_frame_format(frame, "Group DM with %zu people. Its members are fixed.", count), THEME_TEXT_DIM);
    }
    cv_result(state);
}

static void cv_new_group_dm(const AppState *state, Arena *frame) {
    cv_small(str_from_cstr("Start a conversation with 2 to 8 people. Its members stay fixed; convert it to a "
                           "private channel to add more."),
             THEME_TEXT_DIM);
    cv_field(state, 0, "People", "alice, bob, carol", frame);
    cv_button(CH_ACT_GROUP_DM_CREATE, 0, "Start group DM", true);
    cv_result(state);
}

static void cv_convert(const AppState *state, Arena *frame) {
    cv_small(str_from_cstr("Everyone keeps the history; you become the channel's owner and can invite others."),
             THEME_TEXT_DIM);
    cv_field(state, 0, "Channel name", "project-x", frame);
    cv_button(CH_ACT_CONVERT_SUBMIT, 0, "Convert", true);
    cv_result(state);
}

static bool cv_guest_has(const AppChannels *chan, uint64_t id) {
    for (uint32_t i = 0; i < chan->guest_channel_count; i++) {
        if (chan->guest_channels[i] == id) {
            return true;
        }
    }
    return false;
}

static void cv_guest_invite(const AppState *state, Arena *frame) {
    const AppChannels *chan = state->chan;
    bool is_single = chan->guest_kind == PROTO_GUEST_SINGLE;
    cv_small(str_from_cstr("Guests see only the channels they are invited to, and only the people in them."),
             THEME_TEXT_DIM);
    CV_ROW {
        cv_button_sized(CH_ACT_GUEST_KIND, PROTO_GUEST_SINGLE, str_from_cstr("Single-channel"), false, is_single,
                        false);
        cv_button_sized(CH_ACT_GUEST_KIND, PROTO_GUEST_MULTI, str_from_cstr("Multi-channel"), false, !is_single,
                        false);
    }
    cv_small(str_from_cstr("Channels you created:"), THEME_TEXT_DIM);
    for (uint32_t i = 0; i < (uint32_t)state->dir.channel_count; i++) {
        const DirChannel *channel = &state->dir.channels[i];
        bool is_eligible = channel->dm_peer_id == 0 && !channel->is_group_dm && !channel->is_archived &&
                           channel->creator_id == state->self_user_id;
        if (is_eligible) {
            cv_button_sized(CH_ACT_GUEST_CHANNEL, i, ui_frame_format(frame, "# %s", channel->name), false,
                            cv_guest_has(chan, channel->id), true);
        }
    }
    cv_button(CH_ACT_GUEST_CREATE, 0, "Create guest invite (copies the link)", true);
    cv_result(state);
}

static const char *cv_sort_label(SidebarSort sort) {
    switch (sort) {
    case SIDEBAR_SORT_ALPHA:  return "Sort: A-Z";
    case SIDEBAR_SORT_RECENT: return "Sort: recent";
    case SIDEBAR_SORT_CUSTOM: return "Sort: custom";
    }
    return "Sort: A-Z";
}

static void cv_sections(const AppState *state, Arena *frame) {
    const SidebarLayout *layout = &state->chan->layout;
    CV_ROW {
        cv_button_sized(CH_ACT_SORT_TOGGLE, 0, str_from_cstr(cv_sort_label(layout->sort)), false, false, false);
        cv_button_sized(CH_ACT_UNREADS_TOGGLE, 0, str_from_cstr("Unreads only"), false, layout->is_unreads_only,
                        false);
    }
    cv_field(state, 0, "Section name", "Projects", frame);
    cv_button(CH_ACT_SECTION_CREATE, 0, "Create section", true);
    for (uint32_t i = 0; i < layout->section_count; i++) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
                cv_text(ui_frame_format(frame, "%s", layout->sections[i].name), FONT_ID_SMALL_BOLD, THEME_TEXT);
            }
            cv_button(CH_ACT_SECTION_UP, i, "Up", false);
            cv_button(CH_ACT_SECTION_DOWN, i, "Down", false);
            cv_button(CH_ACT_SECTION_RENAME, i, "Rename", false);
            cv_button(CH_ACT_SECTION_DELETE, i, "Delete", false);
        }
    }
    cv_small(str_from_cstr("Drag channels in the sidebar to reorder or move them between sections."), THEME_TEXT_DIM);
    cv_small(str_from_cstr("Your layout is end-to-end encrypted and synced to your other devices."), THEME_TEXT_DIM);
    cv_result(state);
}

static void cv_bookmark_add(const AppState *state, Arena *frame) {
    cv_field(state, 0, "Title", "Design spec", frame);
    cv_field(state, 1, "Link", "https://...", frame);
    cv_button(CH_ACT_BOOKMARK_ADD, 0, "Add to the bar", true);
    cv_result(state);
}

static UiIconKind cv_bookmark_icon(BarItemKind kind) {
    switch (kind) {
    case BAR_KIND_FOLDER: return UI_ICON_SECTIONS;
    case BAR_KIND_FILE:
    case BAR_KIND_CANVAS: return UI_ICON_DOC;
    case BAR_KIND_LINK:   return UI_ICON_BOOKMARK;
    }
    return UI_ICON_BOOKMARK;
}

void channel_bookmarks_bar_layout(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    if (state->chan == NULL || channel == NULL || state->chan->docs.channel_id != channel->id) {
        return;
    }
    uint32_t indexes[BAR_MAX_ITEMS];
    size_t count = bar_visible(&state->chan->docs.bar, indexes, BAR_MAX_ITEMS);
    CLAY({.id = CLAY_ID("BookmarksBar"),
          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {THEME_PAD_M, THEME_PAD_M, 4, 4},
                     .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
          .clip = {.horizontal = true},
          .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}}}) {
        for (size_t i = 0; i < count; i++) {
            const BarItem *item = &state->chan->docs.bar.items[indexes[i]];
            IconTool open_tool = {
                .icon = cv_bookmark_icon(item->kind),
                .text = ui_frame_format(frame, "%s", item->title),
                .tooltip = (item->url[0] != '\0') ? str_from_cstr(item->url) : str_from_cstr(item->title),
                .is_active = item->kind == BAR_KIND_FOLDER &&
                             crdt_id_equal(state->chan->open_bookmark_folder, item->id),
            };
            icon_tool(CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_BOOKMARK_OPEN, indexes[i])),
                      &open_tool, frame);
            IconTool rm_tool = {
                .icon = UI_ICON_CLOSE,
                .tooltip = str_from_cstr("Remove bookmark"),
            };
            icon_tool(CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_BOOKMARK_REMOVE, indexes[i])),
                      &rm_tool, frame);
        }
        if (!channel->is_archived) {
            IconTool add_tool = {
                .icon = (count == 0) ? UI_ICON_BOOKMARK : UI_ICON_PLUS,
                .tooltip = str_from_cstr("Add a bookmark"),
            };
            icon_tool(CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_BOOKMARK_ADD_OPEN, 0)),
                      &add_tool, frame);
        }
    }
}

static void cv_header_tool(ChannelAction action, const IconTool *tool, Arena *frame) {
    icon_tool(CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(action, 0)), tool, frame);
}

void channel_header_part16_buttons(const AppState *state, const DirChannel *channel, Arena *frame) {
    if (state->chan == NULL || channel == NULL) {
        return;
    }
    bool is_starred = sidebar_is_starred(&state->chan->layout, channel->id);
    IconTool tool = {.icon = is_starred ? UI_ICON_STAR_FILLED : UI_ICON_STAR,
                     .tooltip = str_from_cstr(is_starred ? "Unstar" : "Star")};
    cv_header_tool(CH_ACT_STAR_TOGGLE, &tool, frame);
    tool = (IconTool){.icon = UI_ICON_INFO, .tooltip = str_from_cstr("Details")};
    cv_header_tool(CH_ACT_DETAILS_OPEN, &tool, frame);
    if (channel->dm_peer_id == 0) {
        tool = (IconTool){.icon = UI_ICON_DOC, .tooltip = str_from_cstr("Canvases & lists")};
        cv_header_tool(CH_ACT_DOCS_OPEN, &tool, frame);
    }
}

static void cv_docs(const AppState *state, Arena *frame) {
    const AppDocState *docs = &state->chan->docs;
    if (!app_active_is_archived(state)) {
        CV_ROW {
            IconTool new_canvas = {.icon = UI_ICON_PLUS, .text = str_from_cstr("New canvas")};
            cv_header_tool(CH_ACT_NEW_CANVAS, &new_canvas, frame);
            IconTool new_list = {.icon = UI_ICON_PLUS, .text = str_from_cstr("New list")};
            cv_header_tool(CH_ACT_NEW_LIST, &new_list, frame);
        }
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        cv_small(str_from_cstr("Not connected. Canvas edits are sent when you reconnect."), THEME_TEXT_DIM);
    } else if (!docs->is_synced) {
        cv_small(str_from_cstr("Syncing this channel's documents..."), THEME_TEXT_DIM);
    } else if (docs->doc_count == 0) {
        cv_small(str_from_cstr("No canvases or lists yet. They are end-to-end encrypted for the channel's members."),
                 THEME_TEXT_DIM);
    }
    for (uint32_t i = 0; i < docs->doc_count; i++) {
        const AppDoc *doc = &docs->docs[i];
        const char *kind = (doc->kind == PROTO_DOC_CANVAS) ? "Canvas" : "List";
        const char *title = (doc->title[0] != '\0') ? doc->title : "(untitled)";
        cv_button_sized(CH_ACT_DOC_OPEN, i, ui_frame_format(frame, "%s - %s", kind, title), false, false, true);
    }
    if (docs->pending_count > 0) {
        cv_small(ui_frame_format(frame, "%u edit(s) wait for a key from another member.", docs->pending_count),
                 THEME_TEXT_DIM);
    }
    cv_result(state);
}

static void cv_new_doc(const AppState *state, Arena *frame) {
    bool is_canvas = state->chan->new_doc_kind == PROTO_DOC_CANVAS;
    cv_field(state, 0, is_canvas ? "Canvas title" : "List title", "Name", frame);
    CV_ROW {
        cv_button(CH_ACT_NEW_DOC_CREATE, 0, "Create", true);
        cv_button(CH_ACT_DOCS_BACK, 0, "Back", false);
    }
    cv_result(state);
}

static void cv_checklist_row(const CanvasBlock *item, uint32_t index, bool is_read_only, Arena *frame) {
    Clay_ElementId id = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(CH_ACT_CANVAS_TOGGLE, index));
    bool is_hover = !is_read_only && Clay_PointerOver(id);
    Clay_Color color = item->is_checked ? THEME_TEXT_DIM : THEME_TEXT;
    CLAY({
        .id = is_read_only ? (Clay_ElementId){0} : id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {6, 6, 4, 4}, .childGap = 8},
        .backgroundColor = is_hover ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(item->is_checked ? UI_ICON_CHECKBOX_CHECKED : UI_ICON_CHECKBOX, 16.0f, color, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            cv_small((item->content.len > 0) ? item->content : str_from_cstr("(empty item)"), color);
        }
    }
}

static void cv_canvas_checklist(const AppState *state, bool is_read_only, Arena *frame) {
    CanvasChecklist list;
    canvas_checklist(input_edit_text(&state->modal_inputs[0]), &list);
    if (list.total == 0) {
        return;
    }
    cv_small(ui_frame_format(frame, "Checklist: %zu of %zu done", list.done, list.total), THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        for (uint32_t i = 0; i < (uint32_t)list.count; i++) {
            cv_checklist_row(&list.items[i], i, is_read_only, frame);
        }
    }
    if (list.total > list.count) {
        cv_small(ui_frame_format(frame, "Showing the first %zu items: edit the text for the rest.", list.count),
                 THEME_TEXT_DIM);
    }
}

static void cv_canvas_status(const AppState *state) {
    const AppChannels *chan = state->chan;
    if (!chan->is_canvas_loaded) {
        cv_small(str_from_cstr("This canvas could not be loaded, so typing here is not saved. Go back and open it "
                               "again."),
                 THEME_STATUS_ERROR);
    }
    if (chan->canvas_tail_len > 0) {
        cv_small(str_from_cstr("This canvas is too long to edit all at once. You are editing the first part; the "
                               "rest is kept and appears as you shorten this part."),
                 THEME_TEXT_DIM);
    }
    if (state->conn_status != CONN_STATUS_ONLINE && app_doc_outbox_count(state, chan->docs.channel_id) > 0) {
        cv_small(str_from_cstr("Not connected. Your edits are sent when you reconnect; quitting Clack before then "
                               "loses them."),
                 THEME_STATUS_ERROR);
    }
}

static void cv_canvas(const AppState *state, Arena *frame) {
    bool is_read_only = app_active_is_archived(state);
    CV_ROW {
        cv_button(CH_ACT_DOCS_BACK, 0, "Back", false);
        if (!is_read_only) {
            cv_button(CH_ACT_CANVAS_SAVE, 0, "Save", true);
        }
    }
    cv_small(str_from_cstr(is_read_only ? "Archived: read-only."
                                        : "Markdown, with \"- [ ] task\" checklists. Saves while you type; "
                                          "everyone's edits merge."),
             THEME_TEXT_DIM);
    cv_canvas_status(state);
    cv_field(state, 0, NULL, "Write here...", frame);
    cv_canvas_checklist(state, is_read_only, frame);
    cv_result(state);
}

static const char *cv_column_type_label(ListColumnType type) {
    switch (type) {
    case LIST_COL_TEXT:       return "Text";
    case LIST_COL_NUMBER:     return "Number";
    case LIST_COL_CHECKBOX:   return "Checkbox";
    case LIST_COL_DATE:       return "Date";
    case LIST_COL_TYPE_COUNT: return "";
    }
    return "";
}

static const ListTable *cv_open_list(const AppState *state) {
    const AppChannels *chan = state->chan;
    if (chan->open_doc >= chan->docs.doc_count) {
        return NULL;
    }
    return chan->docs.docs[chan->open_doc].list;
}

static void cv_list_header(const AppState *state, const ListTable *list, Arena *frame) {
    const AppChannels *chan = state->chan;
    CV_ROW {
        for (uint32_t c = 0; c < list->column_count; c++) {
            const ListColumn *column = &list->columns[c];
            if (column->is_deleted) {
                continue;
            }
            bool is_sorted = crdt_id_equal(chan->sort_column, column->id);
            const char *arrow = "";
            if (is_sorted) {
                arrow = chan->is_sort_descending ? " v" : " ^";
            }
            cv_button_sized(CH_ACT_LIST_SORT, c, ui_frame_format(frame, "%s%s", column->name, arrow), false,
                            is_sorted, false);
        }
    }
}

static void cv_list_row(const AppState *state, const ListTable *list, uint32_t row, Arena *frame) {
    CV_ROW {
        for (uint32_t c = 0; c < list->column_count; c++) {
            const ListColumn *column = &list->columns[c];
            if (column->is_deleted) {
                continue;
            }
            const char *value = list_cell_value(list, list->rows[row].id, column->id);
            StrSlice label = ui_frame_format(frame, "%s", (value[0] != '\0') ? value : "-");
            if (column->type == LIST_COL_CHECKBOX) {
                label = str_from_cstr((value[0] != '\0') ? "[x]" : "[ ]");
            }
            cv_button_sized(CH_ACT_LIST_CELL, row * LIST_MAX_COLUMNS + c, label, false, false, false);
        }
        cv_button(CH_ACT_LIST_COMMENTS, row, "Comments", false);
        if (!app_active_is_archived(state)) {
            cv_button(CH_ACT_LIST_DELETE_ROW, row, "Delete", false);
        }
    }
}

static void cv_list_filters(const AppState *state, const ListTable *list, Arena *frame) {
    const AppChannels *chan = state->chan;
    bool has_filter = !crdt_id_is_zero(chan->filter_column);
    CLAY({.layout = {.childGap = 6, .sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
        cv_button_sized(CH_ACT_LIST_FILTER_COLUMN, 0, str_from_cstr("No filter"), false, !has_filter, false);
        for (uint32_t c = 0; c < list->column_count; c++) {
            if (!list->columns[c].is_deleted) {
                cv_button_sized(CH_ACT_LIST_FILTER_COLUMN, c + 1u,
                                ui_frame_format(frame, "Filter %s", list->columns[c].name), false,
                                crdt_id_equal(chan->filter_column, list->columns[c].id), false);
            }
        }
    }
    if (has_filter) {
        cv_field(state, 0, NULL, "Contains... (a checkbox: 1 or empty)", frame);
    }
}

static void cv_list(const AppState *state, Arena *frame) {
    const ListTable *list = cv_open_list(state);
    if (list == NULL) {
        return;
    }
    const AppChannels *chan = state->chan;
    CV_ROW {
        cv_button(CH_ACT_DOCS_BACK, 0, "Back", false);
        if (!app_active_is_archived(state)) {
            cv_button(CH_ACT_LIST_ADD_ROW, 0, "Add row", true);
            cv_button(CH_ACT_LIST_ADD_COLUMN_OPEN, 0, "Add column", false);
        }
    }
    cv_list_filters(state, list, frame);
    ListViewSpec spec = {.sort_column = chan->sort_column, .is_descending = chan->is_sort_descending,
                         .filter_column = chan->filter_column, .filter_text = input_edit_trimmed(&state->modal_inputs[0])};
    uint32_t *rows = arena_alloc(frame, LIST_MAX_ROWS * sizeof(uint32_t), _Alignof(uint32_t));
    size_t count = (rows != NULL) ? list_view(list, &spec, rows, LIST_MAX_ROWS) : 0u;
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 4, .sizing = {.width = CLAY_SIZING_GROW(0)}},
          .clip = {.horizontal = true}}) {
        cv_list_header(state, list, frame);
        for (size_t i = 0; i < count && i < CV_LIST_MAX_SHOWN; i++) {
            cv_list_row(state, list, rows[i], frame);
        }
    }
    if (count > CV_LIST_MAX_SHOWN) {
        cv_small(ui_frame_format(frame, "Showing %u of %zu rows: filter to narrow.", CV_LIST_MAX_SHOWN, count),
                 THEME_TEXT_DIM);
    }
    cv_result(state);
}

static void cv_list_column(const AppState *state, Arena *frame) {
    cv_field(state, 0, "Column name", "Status", frame);
    CV_ROW {
        for (uint32_t t = 0; t < (uint32_t)LIST_COL_TYPE_COUNT; t++) {
            cv_button_sized(CH_ACT_LIST_COLUMN_TYPE, t, str_from_cstr(cv_column_type_label((ListColumnType)t)), false,
                            state->chan->new_column_type == (ListColumnType)t, false);
        }
    }
    CV_ROW {
        cv_button(CH_ACT_LIST_ADD_COLUMN, 0, "Add column", true);
        cv_button(CH_ACT_DOC_OPEN, state->chan->open_doc, "Back", false);
    }
    (void)frame;
    cv_result(state);
}

static void cv_list_cell(const AppState *state, Arena *frame) {
    const ListTable *list = cv_open_list(state);
    const AppChannels *chan = state->chan;
    if (list == NULL || chan->edit_column >= list->column_count) {
        return;
    }
    const ListColumn *column = &list->columns[chan->edit_column];
    cv_field(state, 0, ui_frame_format(frame, "%s (%s)", column->name, cv_column_type_label(column->type)).ptr,
             "Value", frame);
    CV_ROW {
        cv_button(CH_ACT_LIST_CELL_SAVE, 0, "Save", true);
        cv_button(CH_ACT_DOC_OPEN, chan->open_doc, "Back", false);
    }
    cv_result(state);
}

static void cv_list_comments(const AppState *state, Arena *frame) {
    const ListTable *list = cv_open_list(state);
    const AppChannels *chan = state->chan;
    if (list == NULL || chan->edit_row >= list->row_count) {
        return;
    }
    CrdtId row_id = list->rows[chan->edit_row].id;
    uint32_t shown = 0;
    for (uint32_t i = 0; i < list->comment_count; i++) {
        const ListComment *comment = &list->comments[i];
        if (!crdt_id_equal(comment->row_id, row_id)) {
            continue;
        }
        const DirUser *author = dir_find_user(&state->dir, comment->author_id);
        cv_text(ui_frame_format(frame, "%s", (author != NULL) ? dir_user_label(author) : "Someone"),
                FONT_ID_SMALL_BOLD, THEME_TEXT);
        cv_small(ui_frame_format(frame, "%s", comment->body), THEME_TEXT);
        shown++;
    }
    if (shown == 0) {
        cv_small(str_from_cstr("No comments on this row yet."), THEME_TEXT_DIM);
    }
    if (!app_active_is_archived(state)) {
        cv_field(state, 0, NULL, "Add a comment", frame);
    }
    CV_ROW {
        if (!app_active_is_archived(state)) {
            cv_button(CH_ACT_LIST_COMMENT_ADD, 0, "Comment", true);
        }
        cv_button(CH_ACT_DOC_OPEN, chan->open_doc, "Back", false);
    }
    cv_result(state);
}

static void cv_body(const AppState *state, Arena *frame) {
    switch (state->chan->view) {
    case CHV_BROWSER:       cv_browser(state, frame); break;
    case CHV_DETAILS:       cv_details(state, frame); break;
    case CHV_NEW_GROUP_DM:  cv_new_group_dm(state, frame); break;
    case CHV_CONVERT:       cv_convert(state, frame); break;
    case CHV_GUEST_INVITE:  cv_guest_invite(state, frame); break;
    case CHV_SECTIONS:      cv_sections(state, frame); break;
    case CHV_BOOKMARK_ADD:  cv_bookmark_add(state, frame); break;
    case CHV_DOCS:          cv_docs(state, frame); break;
    case CHV_NEW_DOC:       cv_new_doc(state, frame); break;
    case CHV_CANVAS:        cv_canvas(state, frame); break;
    case CHV_LIST:          cv_list(state, frame); break;
    case CHV_LIST_COLUMN:   cv_list_column(state, frame); break;
    case CHV_LIST_CELL:     cv_list_cell(state, frame); break;
    case CHV_LIST_COMMENTS: cv_list_comments(state, frame); break;
    }
}

void channel_modal_body(const AppState *state, Arena *frame) {
    if (state->chan == NULL) {
        return;
    }
    CLAY({.id = CLAY_ID("ChannelModalScroll"),
          .layout = {.sizing = {.width = CLAY_SIZING_GROW(0), .height = CLAY_SIZING_FIT(0, 520)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 8},
          .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()}}) {
        cv_body(state, frame);
    }
}

const char *channel_modal_title(const AppState *state) {
    if (state->chan == NULL) {
        return "";
    }
    const AppChannels *chan = state->chan;
    bool has_doc = chan->open_doc < chan->docs.doc_count;
    switch (chan->view) {
    case CHV_BROWSER:       return "Browse channels";
    case CHV_DETAILS:       return "Channel details";
    case CHV_NEW_GROUP_DM:  return "New group DM";
    case CHV_CONVERT:       return "Convert to a private channel";
    case CHV_GUEST_INVITE:  return "Invite a guest";
    case CHV_SECTIONS:      return "Sidebar sections";
    case CHV_BOOKMARK_ADD:  return "Add a bookmark";
    case CHV_DOCS:          return "Canvases and lists";
    case CHV_NEW_DOC:       return (chan->new_doc_kind == PROTO_DOC_CANVAS) ? "New canvas" : "New list";
    case CHV_CANVAS:
    case CHV_LIST:
        if (has_doc && chan->docs.docs[chan->open_doc].title[0] != '\0') {
            return chan->docs.docs[chan->open_doc].title;
        }
        return "Document";
    case CHV_LIST_COLUMN:   return "Add a column";
    case CHV_LIST_CELL:     return "Edit cell";
    case CHV_LIST_COMMENTS: return "Row comments";
    }
    return "";
}
