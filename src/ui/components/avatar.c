#include "ui/components/avatar.h"

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

static const Clay_Color AVATAR_COLORS[] = {
    {88, 101, 242, 255}, {59, 165, 93, 255}, {250, 166, 26, 255},
    {237, 66, 69, 255},  {155, 89, 182, 255}, {26, 188, 156, 255},
};
#define AVATAR_COLOR_COUNT (sizeof(AVATAR_COLORS) / sizeof(AVATAR_COLORS[0]))

void *avatar_texture(const AppState *state, const DirUser *user, bool is_large) {
    if (user == NULL || !user->avatar.has_avatar) {
        return NULL;
    }
    const AvatarRef *ref = is_large ? &user->avatar.large : &user->avatar.small;
    const AvatarEntry *entry = avatar_table_find_const(&state->avatars, ref->sha256);
    return (entry != NULL && entry->state == AVATAR_STATE_READY) ? entry->texture : NULL;
}

// The @name is validated ASCII, so its first byte is a whole character.
static StrSlice avatar_initial(const DirUser *user, Arena *frame) {
    char c = (user != NULL && user->name[0] != '\0') ? user->name[0] : '?';
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    return ui_frame_format(frame, "%c", c);
}

void avatar_view(const AppState *state, const DirUser *user, float size, bool is_large, Arena *frame) {
    void *texture = avatar_texture(state, user, is_large);
    Clay_ElementDeclaration box = {
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
    };
    if (texture != NULL) {
        box.image.imageData = texture;  // Already circle-masked (alpha).
    } else {
        uint64_t id = (user != NULL) ? user->id : 0u;
        box.backgroundColor = AVATAR_COLORS[id % AVATAR_COLOR_COUNT];
        box.cornerRadius = CLAY_CORNER_RADIUS(size / 2.0f);
    }
    CLAY(box) {
        if (texture == NULL) {
            CLAY_TEXT(clay_str(avatar_initial(user, frame)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = (size >= 40.0f) ? FONT_SIZE_BODY : FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
            }));
        }
    }
}
