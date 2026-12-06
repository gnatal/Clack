#include "ui/render.h"

#include "ui/theme.h"

#define CORNER_SEGMENTS 6
#define ROUNDED_VERTS   (1 + 4 * (CORNER_SEGMENTS + 1))
#define ROUNDED_INDICES (3 * 4 * (CORNER_SEGMENTS + 1))

typedef struct {
    SDL_Renderer *renderer;
    UiText *text;
    float density;
} RenderCtx;

static SDL_FRect render_to_px(const RenderCtx *ctx, Clay_BoundingBox box) {
    SDL_FRect r = {box.x * ctx->density, box.y * ctx->density, box.width * ctx->density,
                   box.height * ctx->density};
    return r;
}

static SDL_FColor render_fcolor(Clay_Color c) {
    SDL_FColor out = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
    return out;
}

static void render_set_color(SDL_Renderer *renderer, Clay_Color c) {
    SDL_SetRenderDrawColorFloat(renderer, c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
}

// Filled rounded rectangle as a triangle fan around the centre. Uses one
// radius (the top-left one) for all corners, which is all this UI needs.
static void render_rounded_rect(SDL_Renderer *renderer, SDL_FRect r, float radius, Clay_Color color) {
    float max_radius = SDL_min(r.w, r.h) / 2.0f;
    radius = SDL_min(radius, max_radius);
    SDL_Vertex verts[ROUNDED_VERTS];
    int indices[ROUNDED_INDICES];
    SDL_FColor fc = render_fcolor(color);
    verts[0] = (SDL_Vertex){.position = {r.x + r.w / 2.0f, r.y + r.h / 2.0f}, .color = fc};

    // Corner centres in clockwise order starting top-right, with start angles.
    const float cx[4] = {r.x + r.w - radius, r.x + r.w - radius, r.x + radius, r.x + radius};
    const float cy[4] = {r.y + radius, r.y + r.h - radius, r.y + r.h - radius, r.y + radius};
    const float start_angle[4] = {-SDL_PI_F / 2.0f, 0.0f, SDL_PI_F / 2.0f, SDL_PI_F};
    int v = 1;
    for (int corner = 0; corner < 4; corner++) {
        for (int s = 0; s <= CORNER_SEGMENTS; s++) {
            float a = start_angle[corner] + (SDL_PI_F / 2.0f) * ((float)s / (float)CORNER_SEGMENTS);
            verts[v].position = (SDL_FPoint){cx[corner] + SDL_cosf(a) * radius,
                                             cy[corner] + SDL_sinf(a) * radius};
            verts[v].color = fc;
            v++;
        }
    }
    int perimeter = ROUNDED_VERTS - 1;
    for (int i = 0; i < perimeter; i++) {
        indices[i * 3 + 0] = 0;
        indices[i * 3 + 1] = 1 + i;
        indices[i * 3 + 2] = 1 + ((i + 1) % perimeter);
    }
    SDL_RenderGeometry(renderer, NULL, verts, ROUNDED_VERTS, indices, ROUNDED_INDICES);
}

static void render_rectangle(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const Clay_RectangleRenderData *data = &cmd->renderData.rectangle;
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float radius = data->cornerRadius.topLeft * ctx->density;
    if (radius > 0.5f) {
        render_rounded_rect(ctx->renderer, r, radius, data->backgroundColor);
        return;
    }
    render_set_color(ctx->renderer, data->backgroundColor);
    SDL_RenderFillRect(ctx->renderer, &r);
}

static void render_border(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const Clay_BorderRenderData *data = &cmd->renderData.border;
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float d = ctx->density;
    render_set_color(ctx->renderer, data->color);
    SDL_FRect edges[4] = {
        {r.x, r.y, r.w, data->width.top * d},
        {r.x, r.y + r.h - data->width.bottom * d, r.w, data->width.bottom * d},
        {r.x, r.y, data->width.left * d, r.h},
        {r.x + r.w - data->width.right * d, r.y, data->width.right * d, r.h},
    };
    SDL_RenderFillRects(ctx->renderer, edges, 4);
}

static void render_text(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const Clay_TextRenderData *data = &cmd->renderData.text;
    if (data->stringContents.length <= 0) {
        return;
    }
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    StrSlice str = str_make(data->stringContents.chars, (size_t)data->stringContents.length);
    ui_text_draw_px(ctx->text, data->fontId, str, data->textColor, r.x, r.y);
}

// Attachment thumbnails and video pictures: imageData is an SDL_Texture the
// app owns (MediaTable or the player), sized to the element by layout.
static void render_image(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    SDL_Texture *texture = cmd->renderData.image.imageData;
    if (texture == NULL) {
        return;
    }
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    SDL_RenderTexture(ctx->renderer, texture, NULL, &r);
}

static void render_scissor_start(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    SDL_Rect clip = {(int)SDL_floorf(r.x), (int)SDL_floorf(r.y), (int)SDL_ceilf(r.w), (int)SDL_ceilf(r.h)};
    SDL_SetRenderClipRect(ctx->renderer, &clip);
}

// Draws text with a caret, scrolling horizontally so the caret stays visible.
static void render_input_line(const RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    StrSlice text = custom->data.input_line.text;
    size_t cursor = custom->data.input_line.cursor;
    bool is_placeholder = custom->data.input_line.is_placeholder;

    float prefix_w = 0.0f;
    float line_h = 0.0f;
    ui_text_measure_px(ctx->text, FONT_ID_BODY, str_make(text.ptr, cursor), &prefix_w, &line_h);
    float caret_w = THEME_CURSOR_WIDTH * ctx->density;
    float scroll = 0.0f;
    if (prefix_w + caret_w > box.w) {
        scroll = prefix_w + caret_w - box.w;
    }
    float y = box.y + (box.h - line_h) / 2.0f;

    SDL_Rect previous_clip = {0};
    bool had_clip = SDL_RenderClipEnabled(ctx->renderer);
    SDL_GetRenderClipRect(ctx->renderer, &previous_clip);
    SDL_Rect clip = {(int)box.x, (int)box.y, (int)SDL_ceilf(box.w), (int)SDL_ceilf(box.h)};
    SDL_SetRenderClipRect(ctx->renderer, &clip);

    Clay_Color color = is_placeholder ? THEME_TEXT_DIM : THEME_TEXT;
    ui_text_draw_px(ctx->text, FONT_ID_BODY, text, color, box.x - scroll, y);
    if (custom->data.input_line.has_focus) {
        SDL_FRect caret = {box.x + prefix_w - scroll, y, caret_w, line_h};
        render_set_color(ctx->renderer, THEME_CURSOR);
        SDL_RenderFillRect(ctx->renderer, &caret);
    }

    SDL_SetRenderClipRect(ctx->renderer, had_clip ? &previous_clip : NULL);
}

static void render_custom(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const UiCustom *custom = cmd->renderData.custom.customData;
    if (custom == NULL) {
        return;
    }
    SDL_FRect box = render_to_px(ctx, cmd->boundingBox);
    switch (custom->kind) {
    case UI_CUSTOM_INPUT_LINE:
        render_input_line(ctx, box, custom);
        break;
    }
}

void ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands) {
    RenderCtx ctx = {.renderer = renderer, .text = text, .density = ui_text_density(text)};
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        switch (cmd->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE:     render_rectangle(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_BORDER:        render_border(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_TEXT:          render_text(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: render_scissor_start(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:   SDL_SetRenderClipRect(renderer, NULL); break;
        case CLAY_RENDER_COMMAND_TYPE_CUSTOM:        render_custom(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_IMAGE:         render_image(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_NONE:          break;
        }
    }
}
