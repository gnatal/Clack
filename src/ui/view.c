#include "ui/view.h"

#include <stdarg.h>
#include <stdio.h>

#include "ui/clay_util.h"
#include "ui/components/channel_header.h"
#include "ui/components/chat_feed.h"
#include "ui/components/emoji_picker.h"
#include "ui/components/input_bar.h"
#include "ui/components/member_list.h"
#include "ui/components/modals.h"
#include "ui/components/sidebar.h"
#include "ui/rich_view.h"
#include "ui/theme.h"

StrSlice ui_frame_format(Arena *frame, const char *fmt, ...) {
    StrSlice empty = {0};
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return empty;
    }
    char *buf = arena_alloc(frame, (size_t)needed + 1, 1);
    if (buf == NULL) {
        va_end(args);
        return empty;
    }
    vsnprintf(buf, (size_t)needed + 1, fmt, args);
    va_end(args);
    return str_make(buf, (size_t)needed);
}

static void ui_chat_pane(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ChatPane"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
    }) {
        channel_header_layout(state, frame);
        chat_feed_layout(state, frame);
        input_bar_layout(state, frame);
    }
}

// Three panes (Slack-style): channels | chat | members, plus any modal.
Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame) {
    rich_view_begin_frame(text);
    Clay_BeginLayout();
    CLAY({
        .id = CLAY_ID("Root"),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
        .backgroundColor = THEME_BG,
    }) {
        sidebar_layout(state, frame);
        ui_chat_pane(state, frame);
        member_list_layout(state, frame);
        emoji_picker_layout(state, frame);
        modals_layout(state, frame);
    }
    return Clay_EndLayout();
}

// ===========================================================================
// Hit testing
// ===========================================================================

static bool ui_id_is(Clay_ElementId id, const char *label) {
    // baseId is the hash of the label alone, before any CLAY_IDI index.
    return id.baseId == Clay_GetElementId(clay_str(str_from_cstr(label))).baseId;
}

// Part 4 elements: picker, reactions, autocomplete.
static UiHit ui_hit_classify_emoji(Clay_ElementId id) {
    UiHit hit = {.index = id.offset};
    if (ui_id_is(id, INPUT_BAR_EMOJI_ID)) {
        hit.kind = UI_HIT_EMOJI_BUTTON;
    } else if (ui_id_is(id, EMOJI_PICKER_ITEM_ID)) {
        hit.kind = UI_HIT_PICKER_ITEM;
    } else if (ui_id_is(id, EMOJI_PICKER_TAB_ID)) {
        hit.kind = UI_HIT_PICKER_TAB;
    } else if (ui_id_is(id, EMOJI_PICKER_ADD_ID)) {
        hit.kind = UI_HIT_PICKER_ADD_EMOTE;
    } else if (ui_id_is(id, EMOJI_PICKER_ID)) {
        hit.kind = UI_HIT_PICKER_PANEL;
    } else if (ui_id_is(id, CHAT_FEED_REACTION_ID)) {
        hit.kind = UI_HIT_REACTION;
    } else if (ui_id_is(id, CHAT_FEED_ADD_REACTION_ID)) {
        hit.kind = UI_HIT_ADD_REACTION;
    } else if (ui_id_is(id, INPUT_BAR_SUGGESTION_ID)) {
        hit.kind = UI_HIT_AUTOCOMPLETE;
    } else {
        hit.index = 0;
    }
    return hit;
}

// Part 5 elements: dialog fields, sign-in and profile buttons.
static UiHit ui_hit_classify_profile(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, INPUT_BAR_FIELD_ID) && id.offset >= (uint32_t)INPUT_FIELD_MODAL) {
        hit.kind = UI_HIT_MODAL_FIELD;
        hit.index = id.offset - (uint32_t)INPUT_FIELD_MODAL;
    } else if (ui_id_is(id, MODAL_ALT_ID)) {
        hit.kind = UI_HIT_MODAL_ALT;
    } else if (ui_id_is(id, MODAL_SIGN_OUT_ID)) {
        hit.kind = UI_HIT_SIGN_OUT;
    } else if (ui_id_is(id, MODAL_AVATAR_PICK_ID)) {
        hit.kind = UI_HIT_AVATAR_PICK;
    } else if (ui_id_is(id, MODAL_AVATAR_REMOVE_ID)) {
        hit.kind = UI_HIT_AVATAR_REMOVE;
    } else if (ui_id_is(id, SIDEBAR_PROFILE_ID)) {
        hit.kind = UI_HIT_PROFILE_OPEN;
    } else {
        hit = ui_hit_classify_emoji(id);
    }
    return hit;
}

static UiHit ui_hit_classify(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, SIDEBAR_ROW_ID)) {
        hit.kind = UI_HIT_CHANNEL;
        hit.index = id.offset;
    } else if (ui_id_is(id, SIDEBAR_NEW_CHANNEL_ID)) {
        hit.kind = UI_HIT_NEW_CHANNEL;
    } else if (ui_id_is(id, CHANNEL_HEADER_INVITE_ID)) {
        hit.kind = UI_HIT_INVITE;
    } else if (ui_id_is(id, MODAL_SUBMIT_ID)) {
        hit.kind = UI_HIT_MODAL_SUBMIT;
    } else if (ui_id_is(id, MODAL_CANCEL_ID)) {
        hit.kind = UI_HIT_MODAL_CANCEL;
    } else if (ui_id_is(id, MODAL_PANEL_ID)) {
        hit.kind = UI_HIT_MODAL_PANEL;
    } else if (ui_id_is(id, MODAL_BACKDROP_ID)) {
        hit.kind = UI_HIT_MODAL_BACKDROP;
    } else if (ui_id_is(id, INPUT_BAR_ATTACH_ID)) {
        hit.kind = UI_HIT_ATTACH;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_PLAY_ID) || ui_id_is(id, CHAT_FEED_MEDIA_BOX_ID)) {
        hit.kind = UI_HIT_MEDIA_PLAY;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_SCRUB_ID)) {
        hit.kind = UI_HIT_MEDIA_SCRUB;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_SAVE_ID)) {
        hit.kind = UI_HIT_MEDIA_SAVE;
        hit.index = id.offset;
    } else {
        hit = ui_hit_classify_profile(id);
    }
    return hit;
}

// Where along an element's width the pointer is, 0..1.
static float ui_hit_fraction(Clay_ElementId id, float x) {
    Clay_ElementData data = Clay_GetElementData(id);
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return 0.0f;
    }
    float f = (x - data.boundingBox.x) / data.boundingBox.width;
    return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
}

// Lower kinds in this order win: a button inside the modal panel beats the
// panel, which beats the backdrop behind it.
static int ui_hit_priority(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_MODAL_SUBMIT:
    case UI_HIT_MODAL_CANCEL:
    case UI_HIT_ATTACH:
    case UI_HIT_MEDIA_PLAY:
    case UI_HIT_MEDIA_SCRUB:
    case UI_HIT_MEDIA_SAVE:
    case UI_HIT_CHANNEL:
    case UI_HIT_NEW_CHANNEL:
    case UI_HIT_INVITE:
    case UI_HIT_EMOJI_BUTTON:
    case UI_HIT_PICKER_TAB:
    case UI_HIT_PICKER_ITEM:
    case UI_HIT_PICKER_ADD_EMOTE:
    case UI_HIT_REACTION:
    case UI_HIT_ADD_REACTION:
    case UI_HIT_AUTOCOMPLETE:
    case UI_HIT_MODAL_FIELD:
    case UI_HIT_MODAL_ALT:
    case UI_HIT_PROFILE_OPEN:
    case UI_HIT_AVATAR_PICK:
    case UI_HIT_AVATAR_REMOVE:
    case UI_HIT_SIGN_OUT:       return 3;
    case UI_HIT_PICKER_PANEL:
    case UI_HIT_MODAL_PANEL:    return 2;
    case UI_HIT_MODAL_BACKDROP: return 1;
    case UI_HIT_NONE:           return 0;
    }
    return 0;
}

UiHit ui_hit_test(float x, float y) {
    (void)y;  // Clay already resolved the pointer; only scrub bars need x.
    UiHit best = {0};
    Clay_ElementIdArray ids = Clay_GetPointerOverIds();
    for (int32_t i = 0; i < ids.length; i++) {
        UiHit hit = ui_hit_classify(ids.internalArray[i]);
        if (hit.kind == UI_HIT_MEDIA_SCRUB) {
            hit.fraction = ui_hit_fraction(ids.internalArray[i], x);
        }
        if (ui_hit_priority(hit.kind) > ui_hit_priority(best.kind)) {
            best = hit;
        }
    }
    return best;
}
