#include "ui/components/media_viewer.h"

#include <math.h>

#include "ui/clay_util.h"
#include "ui/components/icon.h"
#include "ui/components/media_controls.h"
#include "ui/theme.h"
#include "ui/view.h"

#define VIEWER_TOP_H      56.0f
#define VIEWER_CONTROLS_H 64.0f
#define VIEWER_MARGIN     32.0f
#define VIEWER_CONTROLS_W 720.0f

typedef struct {
    void *texture;   // NULL: nothing to show yet.
    float width;     // Source size (pixels), used for the aspect ratio.
    float height;
} ViewerPicture;

static bool media_viewer_is_video(const AppState *state) {
    return state->viewer.attachment.kind == ATTACH_KIND_VIDEO;
}

static bool media_viewer_is_playing_this(const AppState *state) {
    const AppPlayback *pb = &state->playback;
    return pb->is_active && attachment_sha_equal(pb->sha256, state->viewer.attachment.sha256);
}

// The best picture there is: full size (pictures) or the current video
// frame, else the feed's thumbnail.
static ViewerPicture media_viewer_picture(const AppState *state) {
    const AppViewer *v = &state->viewer;
    const Attachment *att = &v->attachment;
    const MediaEntry *entry = media_table_find_const(&state->media, att->sha256);
    ViewerPicture pic = {0};
    if (entry != NULL && entry->texture != NULL) {
        pic = (ViewerPicture){entry->texture, (float)entry->tex_width, (float)entry->tex_height};
    }
    if (v->texture != NULL) {
        pic = (ViewerPicture){v->texture, (float)v->tex_width, (float)v->tex_height};
    }
    const AppPlayback *pb = &state->playback;
    if (media_viewer_is_playing_this(state) && pb->texture != NULL && pb->status.width > 0) {
        pic = (ViewerPicture){pb->texture, (float)pb->status.width, (float)pb->status.height};
    }
    // The sender's dimensions are the true ones (textures may be scaled down).
    if (att->width > 0 && att->height > 0) {
        pic.width = (float)att->width;
        pic.height = (float)att->height;
    }
    return pic;
}

// Fits the picture in the space left by the bars. Pictures never grow past
// their own size (they would only blur); videos fill the space.
static void media_viewer_fit(const AppState *state, const ViewerPicture *pic, float *out_w, float *out_h) {
    float avail_w = fmaxf(state->window_w - 2.0f * VIEWER_MARGIN, 64.0f);
    float chrome = VIEWER_TOP_H + (media_viewer_is_video(state) ? VIEWER_CONTROLS_H : 0.0f);
    float avail_h = fmaxf(state->window_h - chrome - VIEWER_MARGIN, 64.0f);
    float w = (pic->width > 0.0f) ? pic->width : avail_w;
    float h = (pic->height > 0.0f) ? pic->height : avail_h;
    float scale = fminf(avail_w / w, avail_h / h);
    if (!media_viewer_is_video(state)) {
        scale = fminf(scale, 1.0f);
    }
    *out_w = floorf(w * scale);
    *out_h = floorf(h * scale);
}

static void media_viewer_text(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = (font == FONT_ID_SMALL) ? FONT_SIZE_SMALL : FONT_SIZE_BODY,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

static void media_viewer_save_button(void) {
    CLAY({
        .id = CLAY_ID(VIEWER_SAVE_ID),
        .layout = {.sizing = {.height = CLAY_SIZING_FIXED(32)}, .padding = {14, 14, 0, 0},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_Hovered() ? THEME_ICON_BUTTON_HOVER : THEME_ICON_BUTTON,
        .cornerRadius = CLAY_CORNER_RADIUS(16),
    }) {
        media_viewer_text(str_from_cstr("Save"), FONT_ID_BOLD, THEME_TEXT);
    }
}

static void media_viewer_top_bar(const AppState *state, Arena *frame) {
    const Attachment *att = &state->viewer.attachment;
    CLAY({
        .id = CLAY_ID(VIEWER_CHROME_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(VIEWER_TOP_H)},
            .padding = {THEME_PAD_L, THEME_PAD_M, 0, 0},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .clip = {.horizontal = true}}) {
            media_viewer_text(attachment_name(att), FONT_ID_BOLD, THEME_TEXT);
            StrSlice hint = state->viewer.is_loading ? str_from_cstr("Loading full size...")
                                                     : str_from_cstr("Esc to close");
            media_viewer_text(hint, FONT_ID_SMALL, THEME_TEXT_DIM);
        }
        bool is_fullscreen = state->viewer.did_set_fullscreen;
        icon_button(CLAY_ID(VIEWER_FULLSCREEN_ID), is_fullscreen ? UI_ICON_COLLAPSE : UI_ICON_EXPAND, 32.0f, false,
                    frame);
        media_viewer_save_button();
        icon_button(CLAY_ID(VIEWER_CLOSE_ID), UI_ICON_CLOSE, 32.0f, false, frame);
    }
}

static void media_viewer_stage(const AppState *state, Arena *frame) {
    ViewerPicture pic = media_viewer_picture(state);
    float w = 0.0f;
    float h = 0.0f;
    media_viewer_fit(state, &pic, &w, &h);
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        Clay_ElementDeclaration box = {
            .id = CLAY_ID(VIEWER_PICTURE_ID),
            .layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(h)},
                       .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
        };
        if (pic.texture != NULL) {
            box.image.imageData = pic.texture;
        } else {
            box.backgroundColor = THEME_INPUT_BG;
        }
        CLAY(box) {
            bool is_hovered = Clay_Hovered();
            if (pic.texture == NULL) {
                media_viewer_text(str_from_cstr("Loading..."), FONT_ID_SMALL, THEME_TEXT_DIM);
            } else if (media_viewer_is_video(state) && !media_controls_is_running(state, &state->viewer.attachment)) {
                media_controls_play_disc(72.0f, is_hovered, frame);
            }
        }
    }
}

static void media_viewer_controls(const AppState *state, Arena *frame) {
    float width = fminf(VIEWER_CONTROLS_W, fmaxf(state->window_w - 2.0f * VIEWER_MARGIN, 200.0f));
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(VIEWER_CONTROLS_H)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({
            .id = CLAY_ID(VIEWER_CONTROLS_ID),
            .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(48)},
                       .padding = {8, 16, 0, 0}, .childGap = 12, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
            .backgroundColor = THEME_MODAL,
            .cornerRadius = CLAY_CORNER_RADIUS(24),
        }) {
            MediaControlsIds ids = {.play = CLAY_ID(VIEWER_PLAY_ID), .scrub = CLAY_ID(VIEWER_SCRUB_ID)};
            media_controls_layout(state, &state->viewer.attachment, &ids, (StrSlice){0}, 34.0f, frame);
        }
    }
}

void media_viewer_layout(const AppState *state, Arena *frame) {
    if (!state->viewer.is_open) {
        return;
    }
    CLAY({
        .id = CLAY_ID(VIEWER_BACKDROP_ID),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
        .backgroundColor = THEME_VIEWER_BG,
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 20},
    }) {
        media_viewer_top_bar(state, frame);
        media_viewer_stage(state, frame);
        if (media_viewer_is_video(state)) {
            media_viewer_controls(state, frame);
        }
    }
}
