#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/app/app.h"
#include "ui/app/app_internal.h"
#include "ui/render/view.h"

#define APP_GUEST_INVITE_TTL_MS       (7ull * 24u * 60u * 60u * 1000u)
#define APP_GUEST_INVITE_USES         1u
#define APP_SIDEBAR_DRAG_THRESHOLD_PX 6.0f

ErrCode app_channels_init(AppState *state) {
    state->chan = calloc(1, sizeof(AppChannels));
    if (state->chan == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    sidebar_init(&state->chan->layout);
    bar_init(&state->chan->docs.bar);
    state->chan->guest_kind = PROTO_GUEST_SINGLE;
    return ERR_OK;
}

void app_channels_shutdown(AppState *state) {
    if (state->chan == NULL) {
        return;
    }
    app_docs_reset(state->chan);
    app_docs_canvas_unload(state->chan);
    app_doc_outbox_free(state->chan);
    free(state->chan->docs.shares);
    state->chan->docs.shares = NULL;
    free(state->chan->directory);
    state->chan->directory = NULL;
    free(state->chan);
    state->chan = NULL;
}

void app_channels_on_disconnected(AppState *state) {
    if (state->chan != NULL) {
        app_sidebar_drag_cancel(state);
        app_docs_on_disconnected(state);
        state->chan->is_directory_loading = false;
    }
}

bool app_is_guest(const AppState *state) {
    return (state->sec.account_flags & (uint8_t)PROTO_ACCOUNT_GUEST) != 0;
}

bool app_active_is_archived(const AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    return channel != NULL && channel->is_archived;
}

static void app_channels_result(AppState *state, bool is_error, const char *text) {
    snprintf(state->chan->result, sizeof(state->chan->result), "%s", text);
    state->chan->is_result_error = is_error;
    state->needs_redraw = true;
}

static bool app_channels_online(AppState *state) {
    if (state->conn_status == CONN_STATUS_ONLINE) {
        return true;
    }
    app_channels_result(state, true, "Not connected to the server.");
    return false;
}

static void app_channels_open(AppState *state, ChannelView view) {
    if (state->chan == NULL || state->modal == MODAL_SIGN_IN) {
        return;
    }
    app_sidebar_drag_cancel(state);
    if (state->modal == MODAL_CHANNELS) {
        app_channels_on_modal_close(state);
    }
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
        state->modal_inputs[i].multiline = false;
    }
    state->modal = MODAL_CHANNELS;
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->chan->view = view;
    state->chan->result[0] = '\0';
    state->needs_redraw = true;
}

static uint32_t app_channels_details_fields(const AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL || channel->dm_peer_id != 0 || channel->is_group_dm) {
        return 0;
    }
    bool is_creator = state->self_user_id != 0 && channel->creator_id == state->self_user_id;
    return is_creator ? 4u : 2u;
}

uint32_t app_channels_field_count(const AppState *state) {
    if (state->chan == NULL) {
        return 0;
    }
    switch (state->chan->view) {
    case CHV_DETAILS:       return app_channels_details_fields(state);
    case CHV_BOOKMARK_ADD:  return 2;
    case CHV_BROWSER:
    case CHV_NEW_GROUP_DM:
    case CHV_CONVERT:
    case CHV_SECTIONS:
    case CHV_NEW_DOC:
    case CHV_CANVAS:
    case CHV_LIST:
    case CHV_LIST_COLUMN:
    case CHV_LIST_CELL:
    case CHV_LIST_COMMENTS: return 1;
    case CHV_GUEST_INVITE:
    case CHV_DOCS:          return 0;
    }
    return 0;
}

void app_channels_on_modal_close(AppState *state) {
    if (state->chan != NULL && state->chan->view == CHV_CANVAS) {
        (void)app_docs_canvas_commit(state);
        app_docs_canvas_unload(state->chan);
    }
}

static void app_channels_fill_details(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    (void)input_edit_insert(&state->modal_inputs[0], str_from_cstr(channel->topic));
    state->modal_inputs[1].multiline = true;
    (void)input_edit_insert(&state->modal_inputs[1], str_from_cstr(channel->description));
    (void)input_edit_insert(&state->modal_inputs[2], str_from_cstr(channel->name));
}

static void app_channels_browse(AppState *state) {
    if (app_is_guest(state)) {
        return;
    }
    app_channels_open(state, CHV_BROWSER);
    state->chan->directory_count = 0;
    if (!app_channels_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CHANNEL_LIST_PUBLIC;
    state->chan->is_directory_loading = true;
    app_send_command(state, &cmd);
}

static void app_channels_on_directory(AppState *state, const NetEvent *evt) {
    AppChannels *chan = state->chan;
    if (chan->directory_count >= APP_DIRECTORY_MAX) {
        return;
    }
    if (chan->directory == NULL) {
        chan->directory = calloc(APP_DIRECTORY_MAX, sizeof(AppDirEntry));
        if (chan->directory == NULL) {
            return;
        }
    }
    AppDirEntry *entry = &chan->directory[chan->directory_count];
    memset(entry, 0, sizeof(*entry));
    entry->id = evt->data.channel_directory.channel_id;
    snprintf(entry->name, sizeof(entry->name), "%s", evt->data.channel_directory.name);
    snprintf(entry->topic, sizeof(entry->topic), "%s", evt->data.channel_directory.topic);
    entry->member_count = evt->data.channel_directory.member_count;
    entry->is_member = evt->data.channel_directory.is_member;
    entry->is_archived = (evt->data.channel_directory.flags & PROTO_CHANNEL_ARCHIVED) != 0;
    chan->directory_count++;
    state->needs_redraw = true;
}

static void app_channels_join(AppState *state, uint32_t index) {
    AppChannels *chan = state->chan;
    if (index >= chan->directory_count || !app_channels_online(state)) {
        return;
    }
    const AppDirEntry *entry = &chan->directory[index];
    if (entry->is_member && dir_find_channel(&state->dir, entry->id) != NULL) {
        app_switch_channel(state, entry->id);
        state->modal = MODAL_NONE;
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CHANNEL_JOIN;
    cmd.data.channel_join.channel_id = entry->id;
    snprintf(state->pending_channel, sizeof(state->pending_channel), "%s", entry->name);
    app_send_command(state, &cmd);
    state->modal = MODAL_NONE;
}

static void app_channels_update(AppState *state, ProtoChannelUpdateOp op, StrSlice text, ProtoVisibility visibility) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL || !app_channels_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    ErrCode err = net_command_make_channel_update(channel->id, op, text, visibility, &cmd);
    if (err != ERR_OK) {
        app_channels_result(state, true, "That is not valid here (check its length and characters).");
        return;
    }
    app_send_command(state, &cmd);
    app_channels_result(state, false, "Sent. Everyone in the channel sees the change.");
}

static void app_channels_delete(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    StrSlice typed = input_edit_trimmed(&state->modal_inputs[3]);
    if (!str_equals(typed, str_from_cstr(channel->name))) {
        app_channels_result(state, true, "Type the channel's name to confirm deleting it for everyone.");
        return;
    }
    app_channels_update(state, PROTO_CHUPD_DELETE, str_make("", 0), PROTO_VISIBILITY_PUBLIC);
}

static void app_channels_on_removed(AppState *state, const NetEvent *evt) {
    uint64_t channel_id = evt->data.channel_removed.channel_id;
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL) {
        return;
    }
    if (state->chan->drag.is_armed &&
        (state->chan->drag.channel_id == channel_id || state->chan->drag.drop.target_channel_id == channel_id)) {
        app_sidebar_drag_cancel(state);
    }
    sidebar_forget_channel(&state->chan->layout, channel_id);
    app_doc_outbox_forget_channel(state, channel_id);
    dir_remove_channel(&state->dir, channel_id);
    if (state->active_channel_id == channel_id) {
        if (state->modal == MODAL_CHANNELS) {
            state->modal = MODAL_NONE;
        }
        app_docs_reset(state->chan);
        uint64_t next = (state->dir.channel_count > 0) ? state->dir.channels[0].id : 0;
        state->active_channel_id = 0;
        if (next != 0) {
            app_switch_channel(state, next);
        }
    }
    state->needs_redraw = true;
}

static void app_channels_group_dm_create(AppState *state) {
    uint64_t ids[PROTO_MAX_GROUP_DM_OTHERS + 1u];
    size_t count = 0;
    char bad[PROTO_MAX_NAME_BYTES + 1] = {0};
    StrSlice csv = input_edit_trimmed(&state->modal_inputs[0]);
    if (!app_group_parse_members(state, csv, ids, PROTO_MAX_GROUP_DM_OTHERS + 1u, &count, bad, sizeof(bad))) {
        snprintf(state->chan->result, sizeof(state->chan->result), "Unknown name: %s", bad);
        state->chan->is_result_error = true;
        return;
    }
    uint64_t others[PROTO_MAX_GROUP_DM_OTHERS + 1u];
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (ids[i] != state->self_user_id) {
            others[n] = ids[i];
            n++;
        }
    }
    NetCommand cmd = {0};
    if (n < PROTO_MIN_GROUP_DM_OTHERS || net_command_make_open_group_dm(others, n, &cmd) != ERR_OK) {
        app_channels_result(state, true, "A group DM has 2 to 8 other people (use a DM for one).");
        return;
    }
    if (app_channels_online(state)) {
        state->pending_group_dm = true;
        app_send_command(state, &cmd);
        state->modal = MODAL_NONE;
    }
}

static void app_channels_convert(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    StrSlice name = input_edit_trimmed(&state->modal_inputs[0]);
    if (channel == NULL || !channel->is_group_dm) {
        return;
    }
    if (!proto_channel_name_is_valid(name)) {
        app_channels_result(state, true, "Use 1-32 lowercase letters, digits, '-' or '_'.");
        return;
    }
    if (!app_channels_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CONVERT_GROUP_DM;
    cmd.data.convert_group_dm.channel_id = channel->id;
    memcpy(cmd.data.convert_group_dm.name, name.ptr, name.len);
    app_send_command(state, &cmd);
    state->modal = MODAL_NONE;
}

static void app_channels_guest_toggle(AppState *state, uint32_t dir_index) {
    AppChannels *chan = state->chan;
    if (dir_index >= state->dir.channel_count) {
        return;
    }
    uint64_t id = state->dir.channels[dir_index].id;
    for (uint32_t i = 0; i < chan->guest_channel_count; i++) {
        if (chan->guest_channels[i] == id) {
            chan->guest_channels[i] = chan->guest_channels[chan->guest_channel_count - 1u];
            chan->guest_channel_count--;
            return;
        }
    }
    if (chan->guest_kind == PROTO_GUEST_SINGLE) {
        chan->guest_channel_count = 0;
    }
    if (chan->guest_channel_count < PROTO_MAX_GUEST_CHANNELS) {
        chan->guest_channels[chan->guest_channel_count] = id;
        chan->guest_channel_count++;
    }
}

static void app_channels_guest_create(AppState *state) {
    AppChannels *chan = state->chan;
    NetCommand cmd = {0};
    ErrCode err = net_command_make_guest_invite(APP_GUEST_INVITE_TTL_MS, APP_GUEST_INVITE_USES, chan->guest_kind,
                                                chan->guest_channels, chan->guest_channel_count, &cmd);
    if (err != ERR_OK) {
        app_channels_result(state, true, chan->guest_kind == PROTO_GUEST_SINGLE
                                             ? "Pick exactly one channel you created."
                                             : "Pick 1 to 16 channels you created.");
        return;
    }
    if (app_channels_online(state)) {
        app_send_command(state, &cmd);
        app_channels_result(state, false, "Creating the guest invite... the link is copied once it is ready.");
    }
}

static void app_channels_push_layout(AppState *state) {
    AppChannels *chan = state->chan;
    chan->layout_version++;
    state->needs_redraw = true;
    if (!state->e2ee.has_identity || state->self_user_id == 0 || state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    static uint8_t plain[SIDEBAR_MAX_PLAIN_BYTES];
    static uint8_t sealed[PROTO_MAX_SIDEBAR_BLOB_BYTES];
    size_t plain_len = 0;
    size_t sealed_len = 0;
    ErrCode err = sidebar_encode(&chan->layout, plain, sizeof(plain), &plain_len);
    if (err == ERR_OK) {
        err = doc_sidebar_seal(&state->e2ee.identity, state->self_user_id, chan->layout_version,
                               bytes_make(plain, plain_len), sealed, sizeof(sealed), &sealed_len);
    }
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_sidebar_sync(chan->layout_version, bytes_make(sealed, sealed_len), &cmd);
    }
    if (err == ERR_OK) {
        app_send_command(state, &cmd);
    } else {
        LOG_WARN("could not sync the sidebar layout: %s", err_str(err));
    }
}

static void app_channels_on_sidebar_sync(AppState *state, const NetEvent *evt) {
    AppChannels *chan = state->chan;
    uint64_t version = evt->data.sidebar_sync.version;
    if (version <= chan->layout_version || !state->e2ee.has_identity || evt->data.sidebar_sync.blob == NULL) {
        return;
    }
    static uint8_t plain[PROTO_MAX_SIDEBAR_BLOB_BYTES];
    size_t len = 0;
    ByteSlice sealed = bytes_make(evt->data.sidebar_sync.blob, evt->data.sidebar_sync.blob_len);
    ErrCode err = doc_sidebar_open(&state->e2ee.identity, state->self_user_id, version, sealed, plain,
                                   sizeof(plain), &len);
    SidebarLayout layout;
    if (err == ERR_OK) {
        err = sidebar_decode(bytes_make(plain, len), &layout);
    }
    if (err != ERR_OK) {
        LOG_WARN("ignoring a sidebar layout that does not open: %s", err_str(err));
        return;
    }
    chan->layout = layout;
    chan->layout_version = version;
    app_sidebar_drag_cancel(state);
    state->needs_redraw = true;
}

static bool app_sidebar_drag_drop_equal(const SidebarDropTarget *a, const SidebarDropTarget *b) {
    return a->kind == b->kind && a->target_channel_id == b->target_channel_id &&
           a->group_kind == b->group_kind && a->section_id == b->section_id;
}

bool app_sidebar_drag_is_armed(const AppState *state) {
    return state->chan != NULL && state->chan->drag.is_armed;
}

bool app_sidebar_drag_is_active(const AppState *state) {
    return state->chan != NULL && state->chan->drag.is_active;
}

void app_sidebar_drag_begin(AppState *state, uint64_t channel_id, float x, float y) {
    if (state->chan == NULL || channel_id == 0 || dir_find_channel(&state->dir, channel_id) == NULL) {
        return;
    }
    state->chan->drag = (AppSidebarDrag){
        .is_armed = true,
        .channel_id = channel_id,
        .start_x = x,
        .start_y = y,
    };
}

void app_sidebar_drag_cancel(AppState *state) {
    if (state->chan == NULL || !state->chan->drag.is_armed) {
        return;
    }
    bool was_active = state->chan->drag.is_active;
    state->chan->drag = (AppSidebarDrag){0};
    if (was_active) {
        state->needs_redraw = true;
    }
}

void app_sidebar_drag_update(AppState *state, float x, float y, Arena *frame) {
    if (state->chan == NULL || !state->chan->drag.is_armed) {
        return;
    }
    if (state->modal != MODAL_NONE || state->viewer.is_open) {
        app_sidebar_drag_cancel(state);
        return;
    }
    AppSidebarDrag *drag = &state->chan->drag;
    if (!drag->is_active) {
        float dx = x - drag->start_x;
        float dy = y - drag->start_y;
        if (dx * dx + dy * dy < APP_SIDEBAR_DRAG_THRESHOLD_PX * APP_SIDEBAR_DRAG_THRESHOLD_PX) {
            return;
        }
        drag->is_active = true;
        state->needs_redraw = true;
    }
    SidebarDropTarget next = ui_sidebar_drop_hit(state, drag->channel_id, x, y, frame);
    if (!app_sidebar_drag_drop_equal(&drag->drop, &next)) {
        drag->drop = next;
        state->needs_redraw = true;
    }
}

static bool app_sidebar_drag_apply_drop(AppState *state, uint64_t dragged_id, SidebarDropTarget drop, Arena *frame) {
    const DirChannel *dragged = dir_find_channel(&state->dir, dragged_id);
    if (dragged == NULL) {
        return false;
    }
    bool is_direct = dragged->dm_peer_id != 0 || dragged->is_group_dm;
    if (!sidebar_group_accepts_channel(drop.group_kind, is_direct)) {
        return false;
    }
    if (drop.kind == SIDEBAR_DROP_INTO_GROUP) {
        return sidebar_channel_move_to_group(&state->chan->layout, dragged_id, drop.group_kind, drop.section_id) ==
               ERR_OK;
    }
    if (frame == NULL || dir_find_channel(&state->dir, drop.target_channel_id) == NULL) {
        return false;
    }
    size_t mark = frame->used;
    SidebarLayout *scratch = arena_alloc(frame, sizeof(SidebarLayout), _Alignof(SidebarLayout));
    if (scratch == NULL) {
        frame->used = mark;
        return false;
    }
    *scratch = state->chan->layout;
    SidebarChannelInfo *infos = ui_sidebar_channel_infos(state, frame);
    if (infos != NULL) {
        sidebar_seed_custom_order(scratch, infos, state->dir.channel_count);
    }
    ErrCode err = (drop.kind == SIDEBAR_DROP_AFTER_ROW)
                      ? sidebar_channel_reorder_after(scratch, dragged_id, drop.target_channel_id)
                      : sidebar_channel_reorder(scratch, dragged_id, drop.target_channel_id);
    if (err != ERR_OK) {
        frame->used = mark;
        return false;
    }
    state->chan->layout = *scratch;
    frame->used = mark;
    return true;
}

bool app_sidebar_drag_commit(AppState *state, Arena *frame) {
    if (state->chan == NULL || !state->chan->drag.is_armed) {
        return false;
    }
    bool was_active = state->chan->drag.is_active;
    uint64_t dragged_id = state->chan->drag.channel_id;
    SidebarDropTarget drop = state->chan->drag.drop;
    state->chan->drag = (AppSidebarDrag){0};
    if (was_active) {
        state->needs_redraw = true;
    }
    if (!was_active || drop.kind == SIDEBAR_DROP_NONE) {
        return false;
    }
    if (!app_sidebar_drag_apply_drop(state, dragged_id, drop, frame)) {
        return false;
    }
    app_channels_push_layout(state);
    return true;
}

static void app_channels_move_to_section(AppState *state, uint32_t param) {
    const DirChannel *channel = app_active_channel(state);
    SidebarLayout *layout = &state->chan->layout;
    if (channel == NULL || param > layout->section_count) {
        return;
    }
    uint32_t section_id = (param == 0) ? 0u : layout->sections[param - 1u].id;
    if (sidebar_assign(layout, channel->id, section_id) == ERR_OK) {
        app_channels_push_layout(state);
    }
}

static void app_channels_section_action(AppState *state, ChannelAction action, uint32_t index) {
    SidebarLayout *layout = &state->chan->layout;
    if (index >= layout->section_count) {
        return;
    }
    uint32_t id = layout->sections[index].id;
    ErrCode err = ERR_OK;
    switch (action) {
    case CH_ACT_SECTION_RENAME:
        err = sidebar_section_rename(layout, id, input_edit_trimmed(&state->modal_inputs[0]));
        break;
    case CH_ACT_SECTION_DELETE: err = sidebar_section_delete(layout, id); break;
    case CH_ACT_SECTION_UP:     err = sidebar_section_move(layout, id, -1); break;
    case CH_ACT_SECTION_DOWN:   err = sidebar_section_move(layout, id, 1); break;
    default:                    return;
    }
    if (err != ERR_OK) {
        app_channels_result(state, true, "Type a name (1-40 characters) in the field first.");
        return;
    }
    app_channels_push_layout(state);
}

static void app_channels_section_create(AppState *state) {
    uint32_t id = 0;
    ErrCode err = sidebar_section_create(&state->chan->layout, input_edit_trimmed(&state->modal_inputs[0]), &id);
    if (err != ERR_OK) {
        app_channels_result(state, true, err == ERR_LIMIT_REACHED ? "At most 16 sections."
                                                                  : "Type a name (1-40 characters).");
        return;
    }
    input_edit_clear(&state->modal_inputs[0]);
    app_channels_push_layout(state);
}

static void app_channels_group_toggle(AppState *state, uint32_t encoded) {
    SidebarLayout *layout = &state->chan->layout;
    uint32_t kind = encoded >> 8;
    uint32_t section_index = encoded & 0xFFu;
    if (kind == (uint32_t)SIDEBAR_GROUP_STARRED) {
        layout->is_starred_collapsed = !layout->is_starred_collapsed;
    } else if (kind == (uint32_t)SIDEBAR_GROUP_CHANNELS) {
        layout->is_channels_collapsed = !layout->is_channels_collapsed;
    } else if (kind == (uint32_t)SIDEBAR_GROUP_DIRECT) {
        layout->is_dms_collapsed = !layout->is_dms_collapsed;
    } else if (section_index < layout->section_count) {
        layout->sections[section_index].is_collapsed = !layout->sections[section_index].is_collapsed;
    }
    app_channels_push_layout(state);
}

void app_channels_on_net_event(AppState *state, NetEvent *evt) {
    if (state->chan == NULL) {
        return;
    }
    switch (evt->type) {
    case NET_EVT_CHANNEL_DIRECTORY: app_channels_on_directory(state, evt); break;
    case NET_EVT_CHANNEL_LIST_DONE:
        state->chan->is_directory_loading = false;
        state->needs_redraw = true;
        break;
    case NET_EVT_CHANNEL_REMOVED:   app_channels_on_removed(state, evt); break;
    case NET_EVT_DOC_OP:            app_docs_on_op(state, evt); break;
    case NET_EVT_DOC_SYNC_DONE:     app_docs_on_sync_done(state, evt); break;
    case NET_EVT_SIDEBAR_SYNC:      app_channels_on_sidebar_sync(state, evt); break;
    default:                        break;
    }
}

#define APP_CANVAS_AUTOSAVE_MS 1500

static AppDoc *app_channels_open_doc(AppState *state) {
    AppChannels *chan = state->chan;
    if (chan->open_doc >= chan->docs.doc_count) {
        return NULL;
    }
    return &chan->docs.docs[chan->open_doc];
}

static ListTable *app_channels_open_list(AppState *state) {
    AppDoc *doc = app_channels_open_doc(state);
    return (doc != NULL) ? doc->list : NULL;
}

static void app_channels_doc_error(AppState *state, ErrCode err) {
    if (err == ERR_UNAVAILABLE) {
        app_channels_result(state, true, "Still syncing this channel's documents (or offline): try again shortly.");
    } else if (err == ERR_ARCHIVED || app_active_is_archived(state)) {
        app_channels_result(state, true, "This channel is archived: its documents are read-only.");
    } else {
        app_channels_result(state, true, err_str(err));
    }
}

static void app_channels_canvas_error(AppState *state, ErrCode err) {
    if (err == ERR_LIMIT_REACHED) {
        app_channels_result(state, true, "Not all of this text could be saved: the canvas is full. "
                                         "Copy what you need before closing.");
    } else {
        app_channels_doc_error(state, err);
    }
}

static void app_channels_canvas_save(AppState *state) {
    ErrCode err = app_docs_canvas_commit(state);
    if (err != ERR_OK) {
        app_channels_canvas_error(state, err);
        return;
    }
    state->chan->result[0] = '\0';
    state->needs_redraw = true;
}

static void app_channels_list_commit(AppState *state, const uint8_t *op, size_t len) {
    AppDoc *doc = app_channels_open_doc(state);
    if (doc == NULL || doc->list == NULL) {
        return;
    }
    if (app_active_is_archived(state)) {
        app_channels_doc_error(state, ERR_ARCHIVED);
        return;
    }
    ErrCode err = app_docs_send(state, doc->doc_id, PROTO_DOC_LIST, bytes_make(op, len));
    if (err == ERR_OK) {
        err = list_apply(doc->list, bytes_make(op, len), state->self_user_id, 0);
    }
    if (err != ERR_OK) {
        app_channels_doc_error(state, err);
        return;
    }
    state->chan->result[0] = '\0';
    state->needs_redraw = true;
}

static void app_channels_list_add_row(AppState *state) {
    ListTable *list = app_channels_open_list(state);
    static uint8_t op[LIST_MAX_OP_BYTES];
    size_t len = 0;
    CrdtId zero = {0};
    if (list != NULL &&
        list_make_row(list, state->chan->docs.replica, zero, false, op, sizeof(op), &len, NULL) == ERR_OK) {
        app_channels_list_commit(state, op, len);
    }
}

static void app_channels_list_delete_row(AppState *state, uint32_t row) {
    ListTable *list = app_channels_open_list(state);
    static uint8_t op[LIST_MAX_OP_BYTES];
    size_t len = 0;
    if (list != NULL && row < list->row_count &&
        list_make_row(list, state->chan->docs.replica, list->rows[row].id, true, op, sizeof(op), &len, NULL) ==
            ERR_OK) {
        app_channels_list_commit(state, op, len);
    }
}

static void app_channels_list_add_column(AppState *state) {
    ListTable *list = app_channels_open_list(state);
    static uint8_t op[LIST_MAX_OP_BYTES];
    size_t len = 0;
    CrdtId zero = {0};
    if (list == NULL) {
        return;
    }
    ErrCode err = list_make_column(list, state->chan->docs.replica, zero, input_edit_trimmed(&state->modal_inputs[0]),
                                   state->chan->new_column_type, false, op, sizeof(op), &len, NULL);
    if (err != ERR_OK) {
        app_channels_result(state, true, "Type a column name (1-64 characters).");
        return;
    }
    app_channels_list_commit(state, op, len);
    if (!state->chan->is_result_error) {
        app_channels_open(state, CHV_LIST);
    }
}

static void app_channels_list_cell_open(AppState *state, uint32_t param) {
    ListTable *list = app_channels_open_list(state);
    uint32_t row = param / LIST_MAX_COLUMNS;
    uint32_t column = param % LIST_MAX_COLUMNS;
    if (list == NULL || row >= list->row_count || column >= list->column_count) {
        return;
    }
    if (list->columns[column].type == LIST_COL_CHECKBOX) {
        const char *now = list_cell_value(list, list->rows[row].id, list->columns[column].id);
        StrSlice next = (now[0] == '\0') ? str_from_cstr("1") : str_make("", 0);
        static uint8_t op[LIST_MAX_OP_BYTES];
        size_t len = 0;
        if (list_make_cell(list, state->chan->docs.replica, list->rows[row].id, list->columns[column].id, next, op,
                           sizeof(op), &len) == ERR_OK) {
            app_channels_list_commit(state, op, len);
        }
        return;
    }
    const char *value = list_cell_value(list, list->rows[row].id, list->columns[column].id);
    app_channels_open(state, CHV_LIST_CELL);
    state->chan->edit_row = row;
    state->chan->edit_column = column;
    (void)input_edit_insert(&state->modal_inputs[0], str_from_cstr(value));
}

static void app_channels_list_cell_save(AppState *state) {
    ListTable *list = app_channels_open_list(state);
    AppChannels *chan = state->chan;
    if (list == NULL || chan->edit_row >= list->row_count || chan->edit_column >= list->column_count) {
        return;
    }
    const ListColumn *column = &list->columns[chan->edit_column];
    StrSlice value = input_edit_trimmed(&state->modal_inputs[0]);
    if (!list_value_fits_type(column->type, value)) {
        app_channels_result(state, true, column->type == LIST_COL_DATE ? "Use a date like 2026-12-31 (or nothing)."
                                                                        : "Use a number (or nothing).");
        return;
    }
    static uint8_t op[LIST_MAX_OP_BYTES];
    size_t len = 0;
    if (list_make_cell(list, chan->docs.replica, list->rows[chan->edit_row].id, column->id, value, op, sizeof(op),
                       &len) != ERR_OK) {
        app_channels_result(state, true, "A cell holds up to 256 bytes of text.");
        return;
    }
    app_channels_list_commit(state, op, len);
    if (!chan->is_result_error) {
        app_channels_open(state, CHV_LIST);
    }
}

static void app_channels_list_comment_add(AppState *state) {
    ListTable *list = app_channels_open_list(state);
    AppChannels *chan = state->chan;
    if (list == NULL || chan->edit_row >= list->row_count) {
        return;
    }
    static uint8_t op[LIST_MAX_OP_BYTES];
    size_t len = 0;
    if (list_make_comment(list, chan->docs.replica, list->rows[chan->edit_row].id,
                          input_edit_trimmed(&state->modal_inputs[0]), op, sizeof(op), &len) != ERR_OK) {
        app_channels_result(state, true, "Type a comment (up to 1000 bytes).");
        return;
    }
    app_channels_list_commit(state, op, len);
    if (!chan->is_result_error) {
        input_edit_clear(&state->modal_inputs[0]);
    }
}

static void app_channels_list_sort(AppState *state, uint32_t column) {
    ListTable *list = app_channels_open_list(state);
    AppChannels *chan = state->chan;
    if (list == NULL || column >= list->column_count) {
        return;
    }
    CrdtId id = list->columns[column].id;
    if (!crdt_id_equal(chan->sort_column, id)) {
        chan->sort_column = id;
        chan->is_sort_descending = false;
    } else if (!chan->is_sort_descending) {
        chan->is_sort_descending = true;
    } else {
        memset(&chan->sort_column, 0, sizeof(chan->sort_column));
        chan->is_sort_descending = false;
    }
    state->needs_redraw = true;
}

static void app_channels_list_filter(AppState *state, uint32_t param) {
    ListTable *list = app_channels_open_list(state);
    AppChannels *chan = state->chan;
    memset(&chan->filter_column, 0, sizeof(chan->filter_column));
    if (list != NULL && param > 0 && param <= list->column_count) {
        chan->filter_column = list->columns[param - 1u].id;
    }
    state->needs_redraw = true;
}

static void app_channels_bookmark_send(AppState *state, CrdtId id, StrSlice title, StrSlice url, bool is_deleted) {
    AppDocState *docs = &state->chan->docs;
    static uint8_t op[BAR_MAX_OP_BYTES];
    size_t len = 0;
    if (app_active_is_archived(state)) {
        app_channels_doc_error(state, ERR_ARCHIVED);
        return;
    }
    ErrCode err = bar_make_item(&docs->bar, docs->replica, id, title, url, is_deleted, op, sizeof(op), &len);
    if (err != ERR_OK) {
        app_channels_result(state, true, "Give it a title and an http(s):// or clack:// link.");
        return;
    }
    err = app_docs_send(state, 1u, PROTO_DOC_BOOKMARKS, bytes_make(op, len));
    if (err == ERR_OK) {
        err = bar_apply(&docs->bar, bytes_make(op, len));
    }
    if (err != ERR_OK) {
        app_channels_doc_error(state, err);
        return;
    }
    state->needs_redraw = true;
    if (state->modal == MODAL_CHANNELS && state->chan->view == CHV_BOOKMARK_ADD) {
        state->modal = MODAL_NONE;
    }
}

static void app_channels_bookmark_add(AppState *state) {
    StrSlice title = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice url = input_edit_trimmed(&state->modal_inputs[1]);
    if (title.len == 0 || !bar_url_is_valid(url)) {
        app_channels_result(state, true, "Give it a title and an http(s):// or clack:// link.");
        return;
    }
    CrdtId zero = {0};
    app_channels_bookmark_send(state, zero, title, url, false);
}

static void app_channels_bookmark_item(AppState *state, uint32_t index, bool is_remove) {
    BookmarksBar *bar = &state->chan->docs.bar;
    if (index >= bar->count || bar->items[index].is_deleted) {
        return;
    }
    const BarItem *item = &bar->items[index];
    if (!is_remove) {
        if (item->kind == BAR_KIND_FOLDER) {
            if (crdt_id_equal(state->chan->open_bookmark_folder, item->id)) {
                state->chan->open_bookmark_folder = (CrdtId){0};
            } else {
                state->chan->open_bookmark_folder = item->id;
            }
            state->needs_redraw = true;
            return;
        }
        if (item->kind == BAR_KIND_CANVAS && item->target_id != 0) {
            for (uint32_t i = 0; i < state->chan->docs.doc_count; i++) {
                if (state->chan->docs.docs[i].doc_id == item->target_id) {
                    app_channels_on_action(state, CH_ACT_DOC_OPEN, i);
                    return;
                }
            }
        }
        app_open_link(state, str_from_cstr(item->url));
        return;
    }
    app_channels_bookmark_send(state, item->id, str_from_cstr(item->title), str_from_cstr(item->url), true);
}

static void app_channels_new_doc(AppState *state) {
    uint32_t index = 0;
    ErrCode err = app_docs_create(state, state->chan->new_doc_kind, input_edit_trimmed(&state->modal_inputs[0]),
                                  &index);
    if (err == ERR_INVALID_ARG) {
        app_channels_result(state, true, "Type a name (1-64 characters).");
        return;
    }
    if (err != ERR_OK) {
        app_channels_doc_error(state, err);
        return;
    }
    app_channels_on_action(state, CH_ACT_DOC_OPEN, index);
}

static void app_channels_doc_open(AppState *state, uint32_t index) {
    AppChannels *chan = state->chan;
    if (index >= chan->docs.doc_count) {
        return;
    }
    const AppDoc *doc = &chan->docs.docs[index];
    app_channels_open(state, (doc->kind == PROTO_DOC_CANVAS) ? CHV_CANVAS : CHV_LIST);
    chan->open_doc = index;
    memset(&chan->sort_column, 0, sizeof(chan->sort_column));
    memset(&chan->filter_column, 0, sizeof(chan->filter_column));
    chan->is_sort_descending = false;
    if (doc->kind == PROTO_DOC_CANVAS) {
        app_docs_canvas_load_editor(state);
    }
}

static void app_channels_canvas_toggle(AppState *state, uint32_t item) {
    if (state->chan->view != CHV_CANVAS) {
        return;
    }
    ErrCode err = app_docs_canvas_toggle(state, item);
    if (err != ERR_OK) {
        app_channels_canvas_error(state, err);
        return;
    }
    state->chan->result[0] = '\0';
}

static void app_channels_docs_open(AppState *state) {
    if (app_active_channel(state) == NULL) {
        return;
    }
    app_channels_open(state, CHV_DOCS);
    state->chan->open_doc = UINT32_MAX;
}

int64_t app_channels_next_deadline_ms(const AppState *state) {
    if (state->chan == NULL) {
        return -1;
    }
    int64_t resend = app_doc_outbox_next_deadline_ms(state);
    if (state->chan->canvas_edited_ms == 0) {
        return resend;
    }
    int64_t autosave = state->chan->canvas_edited_ms + APP_CANVAS_AUTOSAVE_MS;
    return (resend >= 0 && resend < autosave) ? resend : autosave;
}

void app_channels_tick(AppState *state, int64_t now_ms) {
    AppChannels *chan = state->chan;
    if (chan == NULL) {
        return;
    }
    app_doc_outbox_tick(state, now_ms);
    if (state->modal != MODAL_CHANNELS || chan->view != CHV_CANVAS || !chan->is_canvas_loaded) {
        return;
    }
    const AppDoc *doc = app_channels_open_doc(state);
    if (doc == NULL || doc->canvas == NULL) {
        return;
    }
    if (chan->canvas_edited_ms == 0) {
        if (!app_docs_canvas_is_saved(state)) {
            chan->canvas_edited_ms = now_ms;
        }
        return;
    }
    if (now_ms - chan->canvas_edited_ms >= APP_CANVAS_AUTOSAVE_MS) {
        app_channels_canvas_save(state);
    }
}

static void app_channels_open_details(AppState *state) {
    if (app_active_channel(state) == NULL) {
        return;
    }
    app_channels_open(state, CHV_DETAILS);
    app_channels_fill_details(state);
}

static void app_channels_toggle_private(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    if (channel != NULL) {
        ProtoVisibility next = channel->is_private ? PROTO_VISIBILITY_PUBLIC : PROTO_VISIBILITY_PRIVATE;
        app_channels_update(state, PROTO_CHUPD_VISIBILITY, str_make("", 0), next);
    }
}

static void app_channels_toggle_star(AppState *state) {
    const DirChannel *channel = app_active_channel(state);
    SidebarLayout *layout = &state->chan->layout;
    if (channel == NULL) {
        return;
    }
    bool is_starred = sidebar_is_starred(layout, channel->id);
    if (sidebar_set_starred(layout, channel->id, !is_starred) != ERR_OK) {
        return;
    }
    app_channels_push_layout(state);
}

static void app_channels_guest_open(AppState *state) {
    if (app_is_guest(state)) {
        return;
    }
    app_channels_open(state, CHV_GUEST_INVITE);
    state->chan->guest_kind = PROTO_GUEST_SINGLE;
    state->chan->guest_channel_count = 0;
}

static void app_channels_on_details_action(AppState *state, ChannelAction action) {
    StrSlice none = str_make("", 0);
    switch (action) {
    case CH_ACT_SAVE_TOPIC:
        app_channels_update(state, PROTO_CHUPD_TOPIC, input_edit_trimmed(&state->modal_inputs[0]),
                            PROTO_VISIBILITY_PUBLIC);
        break;
    case CH_ACT_SAVE_DESCRIPTION:
        app_channels_update(state, PROTO_CHUPD_DESCRIPTION, input_edit_trimmed(&state->modal_inputs[1]),
                            PROTO_VISIBILITY_PUBLIC);
        break;
    case CH_ACT_RENAME:
        app_channels_update(state, PROTO_CHUPD_RENAME, input_edit_trimmed(&state->modal_inputs[2]),
                            PROTO_VISIBILITY_PUBLIC);
        break;
    case CH_ACT_TOGGLE_PRIVATE: app_channels_toggle_private(state); break;
    case CH_ACT_ARCHIVE:   app_channels_update(state, PROTO_CHUPD_ARCHIVE, none, PROTO_VISIBILITY_PUBLIC); break;
    case CH_ACT_UNARCHIVE: app_channels_update(state, PROTO_CHUPD_UNARCHIVE, none, PROTO_VISIBILITY_PUBLIC); break;
    case CH_ACT_DELETE:    app_channels_delete(state); break;
    default:               break;
    }
}

static SidebarSort app_channels_next_sort(const SidebarLayout *layout) {
    switch (layout->sort) {
    case SIDEBAR_SORT_ALPHA:  return SIDEBAR_SORT_RECENT;
    case SIDEBAR_SORT_RECENT: return (layout->custom_order_count > 0) ? SIDEBAR_SORT_CUSTOM : SIDEBAR_SORT_ALPHA;
    case SIDEBAR_SORT_CUSTOM: return SIDEBAR_SORT_ALPHA;
    }
    return SIDEBAR_SORT_ALPHA;
}

static bool app_channels_on_sidebar_action(AppState *state, ChannelAction action, uint32_t param) {
    SidebarLayout *layout = &state->chan->layout;
    switch (action) {
    case CH_ACT_STAR_TOGGLE:      app_channels_toggle_star(state); return true;
    case CH_ACT_MOVE_TO_SECTION:  app_channels_move_to_section(state, param); return true;
    case CH_ACT_SECTIONS_OPEN:    app_channels_open(state, CHV_SECTIONS); return true;
    case CH_ACT_SECTION_CREATE:   app_channels_section_create(state); return true;
    case CH_ACT_SECTION_RENAME:
    case CH_ACT_SECTION_DELETE:
    case CH_ACT_SECTION_UP:
    case CH_ACT_SECTION_DOWN:     app_channels_section_action(state, action, param); return true;
    case CH_ACT_GROUP_TOGGLE:     app_channels_group_toggle(state, param); return true;
    case CH_ACT_SORT_TOGGLE:
        layout->sort = app_channels_next_sort(layout);
        app_channels_push_layout(state);
        return true;
    case CH_ACT_UNREADS_TOGGLE:
        layout->is_unreads_only = !layout->is_unreads_only;
        app_channels_push_layout(state);
        return true;
    default:                      return false;
    }
}

static bool app_channels_on_doc_action(AppState *state, ChannelAction action, uint32_t param) {
    AppChannels *chan = state->chan;
    switch (action) {
    case CH_ACT_BOOKMARK_ADD_OPEN:   app_channels_open(state, CHV_BOOKMARK_ADD); return true;
    case CH_ACT_BOOKMARK_ADD:        app_channels_bookmark_add(state); return true;
    case CH_ACT_BOOKMARK_OPEN:       app_channels_bookmark_item(state, param, false); return true;
    case CH_ACT_BOOKMARK_REMOVE:     app_channels_bookmark_item(state, param, true); return true;
    case CH_ACT_DOCS_OPEN:
    case CH_ACT_DOCS_BACK:           app_channels_docs_open(state); return true;
    case CH_ACT_NEW_CANVAS:
    case CH_ACT_NEW_LIST:
        app_channels_open(state, CHV_NEW_DOC);
        chan->new_doc_kind = (action == CH_ACT_NEW_CANVAS) ? PROTO_DOC_CANVAS : PROTO_DOC_LIST;
        return true;
    case CH_ACT_NEW_DOC_CREATE:      app_channels_new_doc(state); return true;
    case CH_ACT_DOC_OPEN:            app_channels_doc_open(state, param); return true;
    case CH_ACT_CANVAS_SAVE:         app_channels_canvas_save(state); return true;
    case CH_ACT_CANVAS_TOGGLE:       app_channels_canvas_toggle(state, param); return true;
    case CH_ACT_LIST_ADD_ROW:        app_channels_list_add_row(state); return true;
    case CH_ACT_LIST_DELETE_ROW:     app_channels_list_delete_row(state, param); return true;
    case CH_ACT_LIST_ADD_COLUMN_OPEN:
        app_channels_open(state, CHV_LIST_COLUMN);
        chan->new_column_type = LIST_COL_TEXT;
        return true;
    case CH_ACT_LIST_COLUMN_TYPE:
        chan->new_column_type = (param < (uint32_t)LIST_COL_TYPE_COUNT) ? (ListColumnType)param : LIST_COL_TEXT;
        return true;
    case CH_ACT_LIST_ADD_COLUMN:     app_channels_list_add_column(state); return true;
    case CH_ACT_LIST_SORT:           app_channels_list_sort(state, param); return true;
    case CH_ACT_LIST_FILTER_COLUMN:  app_channels_list_filter(state, param); return true;
    case CH_ACT_LIST_CELL:           app_channels_list_cell_open(state, param); return true;
    case CH_ACT_LIST_CELL_SAVE:      app_channels_list_cell_save(state); return true;
    case CH_ACT_LIST_COMMENTS:
        app_channels_open(state, CHV_LIST_COMMENTS);
        chan->edit_row = param;
        return true;
    case CH_ACT_LIST_COMMENT_ADD:    app_channels_list_comment_add(state); return true;
    default:                         return false;
    }
}

void app_channels_on_action(AppState *state, ChannelAction action, uint32_t param) {
    if (state->chan == NULL) {
        return;
    }
    state->needs_redraw = true;
    if (app_channels_on_sidebar_action(state, action, param) || app_channels_on_doc_action(state, action, param)) {
        return;
    }
    switch (action) {
    case CH_ACT_BROWSE_OPEN:     app_channels_browse(state); break;
    case CH_ACT_BROWSE_JOIN:     app_channels_join(state, param); break;
    case CH_ACT_BROWSE_SORT:
        if (param <= (uint32_t)BROWSE_SORT_NEWEST) {
            state->chan->browse_sort = (BrowserSort)param;
        }
        break;
    case CH_ACT_DETAILS_OPEN:    app_channels_open_details(state); break;
    case CH_ACT_GROUP_DM_OPEN:
        if (!app_is_guest(state)) {
            app_channels_open(state, CHV_NEW_GROUP_DM);
        }
        break;
    case CH_ACT_GROUP_DM_CREATE: app_channels_group_dm_create(state); break;
    case CH_ACT_CONVERT_OPEN:    app_channels_open(state, CHV_CONVERT); break;
    case CH_ACT_CONVERT_SUBMIT:  app_channels_convert(state); break;
    case CH_ACT_GUEST_OPEN:      app_channels_guest_open(state); break;
    case CH_ACT_GUEST_KIND:
        state->chan->guest_kind = (param == (uint32_t)PROTO_GUEST_MULTI) ? PROTO_GUEST_MULTI : PROTO_GUEST_SINGLE;
        state->chan->guest_channel_count = 0;
        break;
    case CH_ACT_GUEST_CHANNEL:   app_channels_guest_toggle(state, param); break;
    case CH_ACT_GUEST_CREATE:    app_channels_guest_create(state); break;
    default:                     app_channels_on_details_action(state, action); break;
    }
}

void app_channels_submit(AppState *state) {
    if (state->chan == NULL) {
        return;
    }
    switch (state->chan->view) {
    case CHV_BROWSER:       break;
    case CHV_DETAILS:
        if (state->modal_focus == 0) {
            app_channels_on_action(state, CH_ACT_SAVE_TOPIC, 0);
        } else if (state->modal_focus == 2) {
            app_channels_on_action(state, CH_ACT_RENAME, 0);
        } else if (state->modal_focus == 3) {
            app_channels_on_action(state, CH_ACT_DELETE, 0);
        }
        break;
    case CHV_NEW_GROUP_DM:  app_channels_group_dm_create(state); break;
    case CHV_CONVERT:       app_channels_convert(state); break;
    case CHV_GUEST_INVITE:  app_channels_guest_create(state); break;
    case CHV_SECTIONS:      app_channels_section_create(state); break;
    case CHV_BOOKMARK_ADD:  app_channels_bookmark_add(state); break;
    case CHV_DOCS:          break;
    case CHV_NEW_DOC:       app_channels_new_doc(state); break;
    case CHV_CANVAS:        break;
    case CHV_LIST:          break;
    case CHV_LIST_COLUMN:   app_channels_list_add_column(state); break;
    case CHV_LIST_CELL:     app_channels_list_cell_save(state); break;
    case CHV_LIST_COMMENTS: app_channels_list_comment_add(state); break;
    }
}
