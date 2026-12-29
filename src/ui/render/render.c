#include "ui/render/render.h"

#include "ui/model/text/syntax_hl.h"
#include "ui/theme/theme.h"

#define CORNER_SEGMENTS_MAX 6
#define ROUNDED_PERIMETER   (4 * (CORNER_SEGMENTS_MAX + 1))
#define ROUNDED_VERTS       ROUNDED_PERIMETER
#define ROUNDED_INDICES     (3 * (ROUNDED_PERIMETER - 2))
#define BORDER_VERTS        (2 * ROUNDED_PERIMETER)
#define BORDER_INDICES      (6 * ROUNDED_PERIMETER)

#define CROP_CIRCLE_SEGMENTS 96
#define CROP_RING_PT         2.0f

#define RENDER_CLIP_STACK_MAX 16
#define RENDER_CLIP_MARGIN_PX 4.0f

typedef struct {
    SDL_Renderer *renderer;
    UiText *text;
    GlyphAtlas *atlas;
    float density;
    uint64_t now_ms;
    bool reduced_motion;
    bool needs_frame;
    SDL_Rect clip_stack[RENDER_CLIP_STACK_MAX];
    int clip_depth;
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

static int render_corner_segments(float radius) {
    if (radius <= 4.0f) {
        return 2;
    }
    if (radius <= 12.0f) {
        return 3;
    }
    if (radius <= 24.0f) {
        return 4;
    }
    return CORNER_SEGMENTS_MAX;
}

static void render_rounded_geometry(SDL_Renderer *renderer, SDL_Texture *texture, SDL_FRect r, float radius,
                                    Clay_Color color) {
    if (r.w <= 0.0f || r.h <= 0.0f) {
        return;
    }
    float max_radius = SDL_min(r.w, r.h) / 2.0f;
    radius = SDL_min(radius, max_radius);
    if (texture == NULL && radius <= 1.5f) {
        render_set_color(renderer, color);
        SDL_RenderFillRect(renderer, &r);
        return;
    }
    int segs = render_corner_segments(radius);
    int perimeter = 4 * (segs + 1);
    SDL_Vertex verts[ROUNDED_VERTS];
    int indices[ROUNDED_INDICES];
    SDL_FColor fc = render_fcolor(color);

    const float cx[4] = {r.x + r.w - radius, r.x + r.w - radius, r.x + radius, r.x + radius};
    const float cy[4] = {r.y + radius, r.y + r.h - radius, r.y + r.h - radius, r.y + radius};
    const float start_angle[4] = {-SDL_PI_F / 2.0f, 0.0f, SDL_PI_F / 2.0f, SDL_PI_F};
    int v = 0;
    for (int corner = 0; corner < 4; corner++) {
        for (int s = 0; s <= segs; s++) {
            float a = start_angle[corner] + (SDL_PI_F / 2.0f) * ((float)s / (float)segs);
            verts[v].position = (SDL_FPoint){cx[corner] + SDL_cosf(a) * radius,
                                             cy[corner] + SDL_sinf(a) * radius};
            verts[v].color = fc;
            verts[v].tex_coord = (SDL_FPoint){(verts[v].position.x - r.x) / r.w, (verts[v].position.y - r.y) / r.h};
            v++;
        }
    }
    int tris = perimeter - 2;
    for (int i = 0; i < tris; i++) {
        indices[i * 3 + 0] = 0;
        indices[i * 3 + 1] = i + 1;
        indices[i * 3 + 2] = i + 2;
    }
    SDL_RenderGeometry(renderer, texture, verts, perimeter, indices, tris * 3);
}

static void render_rounded_rect(SDL_Renderer *renderer, SDL_FRect r, float radius, Clay_Color color) {
    render_rounded_geometry(renderer, NULL, r, radius, color);
}

static void render_rectangle(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const Clay_RectangleRenderData *data = &cmd->renderData.rectangle;
    if (data->backgroundColor.a <= 0.0f) {
        return;
    }
    glyph_atlas_flush(ctx->atlas);
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float radius = data->cornerRadius.topLeft * ctx->density;
    if (radius > 0.5f) {
        render_rounded_rect(ctx->renderer, r, radius, data->backgroundColor);
        return;
    }
    render_set_color(ctx->renderer, data->backgroundColor);
    SDL_RenderFillRect(ctx->renderer, &r);
}

static void render_rounded_border(SDL_Renderer *renderer, SDL_FRect r, float radius, float thickness,
                                  Clay_Color color) {
    if (r.w <= 0.0f || r.h <= 0.0f || thickness <= 0.0f) {
        return;
    }
    float max_radius = SDL_min(r.w, r.h) / 2.0f;
    float outer_r = SDL_min(radius, max_radius);
    if (r.w <= 2.0f * thickness || r.h <= 2.0f * thickness) {
        render_rounded_rect(renderer, r, outer_r, color);
        return;
    }
    int segs = render_corner_segments(outer_r);
    int perimeter = 4 * (segs + 1);
    float inner_r = SDL_max(0.0f, outer_r - thickness);
    SDL_FRect ir = {r.x + thickness, r.y + thickness, r.w - 2.0f * thickness, r.h - 2.0f * thickness};
    SDL_Vertex verts[BORDER_VERTS];
    int indices[BORDER_INDICES];
    SDL_FColor fc = render_fcolor(color);

    const float ocx[4] = {r.x + r.w - outer_r, r.x + r.w - outer_r, r.x + outer_r, r.x + outer_r};
    const float ocy[4] = {r.y + outer_r, r.y + r.h - outer_r, r.y + r.h - outer_r, r.y + outer_r};
    const float icx[4] = {ir.x + ir.w - inner_r, ir.x + ir.w - inner_r, ir.x + inner_r, ir.x + inner_r};
    const float icy[4] = {ir.y + inner_r, ir.y + ir.h - inner_r, ir.y + ir.h - inner_r, ir.y + inner_r};
    const float start_angle[4] = {-SDL_PI_F / 2.0f, 0.0f, SDL_PI_F / 2.0f, SDL_PI_F};

    int v = 0;
    for (int corner = 0; corner < 4; corner++) {
        for (int s = 0; s <= segs; s++) {
            float a = start_angle[corner] + (SDL_PI_F / 2.0f) * ((float)s / (float)segs);
            float ca = SDL_cosf(a);
            float sa = SDL_sinf(a);
            verts[v++] = (SDL_Vertex){.position = {ocx[corner] + ca * outer_r, ocy[corner] + sa * outer_r},
                                      .color = fc};
            verts[v++] = (SDL_Vertex){.position = {icx[corner] + ca * inner_r, icy[corner] + sa * inner_r},
                                      .color = fc};
        }
    }
    for (int i = 0; i < perimeter; i++) {
        int next = (i + 1) % perimeter;
        int o0 = i * 2;
        int i0 = i * 2 + 1;
        int o1 = next * 2;
        int i1 = next * 2 + 1;
        int k = i * 6;
        indices[k + 0] = o0;
        indices[k + 1] = o1;
        indices[k + 2] = i0;
        indices[k + 3] = i0;
        indices[k + 4] = o1;
        indices[k + 5] = i1;
    }
    SDL_RenderGeometry(renderer, NULL, verts, perimeter * 2, indices, perimeter * 6);
}

static void render_border(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const Clay_BorderRenderData *data = &cmd->renderData.border;
    glyph_atlas_flush(ctx->atlas);
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float d = ctx->density;
    float radius = data->cornerRadius.topLeft * d;
    if (radius > 0.5f && data->width.top > 0 && data->width.top == data->width.bottom &&
        data->width.top == data->width.left && data->width.top == data->width.right) {
        render_rounded_border(ctx->renderer, r, radius, (float)data->width.top * d, data->color);
        return;
    }
    render_set_color(ctx->renderer, data->color);
    SDL_FRect edges[4] = {
        {r.x, r.y, r.w, (float)data->width.top * d},
        {r.x, r.y + r.h - (float)data->width.bottom * d, r.w, (float)data->width.bottom * d},
        {r.x, r.y, (float)data->width.left * d, r.h},
        {r.x + r.w - (float)data->width.right * d, r.y, (float)data->width.right * d, r.h},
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

static void render_image(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    SDL_Texture *texture = cmd->renderData.image.imageData;
    if (texture == NULL) {
        return;
    }
    glyph_atlas_flush(ctx->atlas);
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float radius = cmd->renderData.image.cornerRadius.topLeft * ctx->density;
    if (radius > 0.5f && r.w > 0.0f && r.h > 0.0f) {
        render_rounded_geometry(ctx->renderer, texture, r, radius, (Clay_Color){255, 255, 255, 255});
        return;
    }
    SDL_RenderTexture(ctx->renderer, texture, NULL, &r);
}

static bool render_clip_within_parent(const RenderCtx *ctx, SDL_Rect *clip) {
    if (ctx->clip_depth <= 0) {
        return true;
    }
    int parent = (ctx->clip_depth <= RENDER_CLIP_STACK_MAX) ? (ctx->clip_depth - 1) : (RENDER_CLIP_STACK_MAX - 1);
    SDL_Rect merged = {0};
    if (!SDL_GetRectIntersection(&ctx->clip_stack[parent], clip, &merged)) {
        *clip = (SDL_Rect){0, 0, 0, 0};
        return false;
    }
    *clip = merged;
    return true;
}

static void render_scissor_start(RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    glyph_atlas_flush(ctx->atlas);
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    SDL_Rect clip = {(int)SDL_floorf(r.x), (int)SDL_floorf(r.y), (int)SDL_ceilf(r.w), (int)SDL_ceilf(r.h)};
    render_clip_within_parent(ctx, &clip);
    if (ctx->clip_depth < RENDER_CLIP_STACK_MAX) {
        ctx->clip_stack[ctx->clip_depth] = clip;
    }
    ctx->clip_depth++;
    if (!SDL_RectEmpty(&clip)) {
        SDL_SetRenderClipRect(ctx->renderer, &clip);
    }
}

static bool render_should_skip(const RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    Clay_RenderCommandType type = cmd->commandType;
    if (type == CLAY_RENDER_COMMAND_TYPE_SCISSOR_START || type == CLAY_RENDER_COMMAND_TYPE_SCISSOR_END) {
        return false;
    }
    if (ctx->clip_depth <= 0) {
        return false;
    }
    int top = (ctx->clip_depth <= RENDER_CLIP_STACK_MAX) ? (ctx->clip_depth - 1) : (RENDER_CLIP_STACK_MAX - 1);
    const SDL_Rect *clip = &ctx->clip_stack[top];
    if (SDL_RectEmpty(clip)) {
        return true;
    }
    SDL_FRect r = render_to_px(ctx, cmd->boundingBox);
    float m = RENDER_CLIP_MARGIN_PX * ctx->density;
    return r.x + r.w + m < (float)clip->x || r.x - m > (float)(clip->x + clip->w) ||
           r.y + r.h + m < (float)clip->y || r.y - m > (float)(clip->y + clip->h);
}

static void render_scissor_end(RenderCtx *ctx) {
    glyph_atlas_flush(ctx->atlas);
    if (ctx->clip_depth > 0) {
        ctx->clip_depth--;
    }
    if (ctx->clip_depth > 0) {
        int top = (ctx->clip_depth <= RENDER_CLIP_STACK_MAX) ? (ctx->clip_depth - 1) : (RENDER_CLIP_STACK_MAX - 1);
        if (!SDL_RectEmpty(&ctx->clip_stack[top])) {
            SDL_SetRenderClipRect(ctx->renderer, &ctx->clip_stack[top]);
        }
    } else {
        SDL_SetRenderClipRect(ctx->renderer, NULL);
    }
}

static bool render_emote(RenderCtx *ctx, const EmoteTable *emotes, int32_t index, SDL_FRect dst) {
    const Emote *emote = (emotes != NULL && index >= 0) ? emote_table_at_const(emotes, (size_t)index) : NULL;
    if (emote == NULL || emote->texture == NULL || emote->frame_count == 0) {
        return false;
    }
    uint32_t frame = ctx->reduced_motion ? 0u : emote_frame_at(emote, ctx->now_ms, NULL);
    float px = (float)emote->frame_px;
    SDL_FRect src = {px * (float)frame, 0.0f, px, px};
    glyph_atlas_queue_texture(ctx->atlas, emote->texture, src, dst);
    return true;
}

static void render_emoji(RenderCtx *ctx, StrSlice cluster, SDL_FRect dst, Clay_Color fallback_color) {
    bool needs_frame = false;
    if (glyph_atlas_queue_emoji(ctx->atlas, cluster, dst, &needs_frame)) {
        return;
    }
    ctx->needs_frame |= needs_frame;
    if (!needs_frame) {
        ui_text_draw_px(ctx->text, FONT_ID_BODY, cluster, fallback_color, dst.x, dst.y);
    }
}

static uint16_t render_rich_font(uint16_t base_font, const RichRun *run) {
    if (run->kind == RICH_RUN_CODE_TOKEN || (run->style_flags & RICH_STYLE_INLINE_CODE) != 0u) {
        return FONT_ID_MONO;
    }
    bool bold = (run->style_flags & RICH_STYLE_BOLD) != 0u;
    bool italic = (run->style_flags & RICH_STYLE_ITALIC) != 0u;
    if (bold && italic) {
        return FONT_ID_BOLD_ITALIC;
    }
    if (bold) {
        return FONT_ID_BOLD;
    }
    if (italic) {
        return FONT_ID_ITALIC;
    }
    return base_font;
}

static void render_icon_copy(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color);

static bool render_is_pointer_in(const RenderCtx *ctx, SDL_FRect r) {
    float mx = 0.0f;
    float my = 0.0f;
    SDL_GetMouseState(&mx, &my);
    SDL_Window *window = SDL_GetRenderWindow(ctx->renderer);
    float pixels = (window != NULL) ? SDL_GetWindowPixelDensity(window) : 0.0f;
    if (pixels <= 0.0f) {
        pixels = 1.0f;
    }
    SDL_FPoint p = {mx * pixels, my * pixels};
    return SDL_PointInRectFloat(&p, &r);
}

static void render_code_copy_icon(RenderCtx *ctx, SDL_FRect btn) {
    const UiTheme *theme = ui_theme_active();
    bool is_hovered = render_is_pointer_in(ctx, btn);
    if (is_hovered) {
        render_rounded_rect(ctx->renderer, btn, 4.0f * ctx->density, theme->row_hover);
    }
    float side = SDL_min(btn.w, btn.h) * 0.78f;
    SDL_FRect icon = {btn.x + (btn.w - side) / 2.0f, btn.y + (btn.h - side) / 2.0f, side, side};
    render_icon_copy(ctx->renderer, icon, is_hovered ? theme->text : theme->text_dim);
}

static void render_rich_blocks(RenderCtx *ctx, const RichLayout *layout, float ox, float oy) {
    if (layout->block_count == 0) {
        return;
    }
    float d = ctx->density;
    const UiTheme *theme = ui_theme_active();
    for (size_t i = 0; i < layout->block_count; i++) {
        const RichBlock *b = &layout->blocks[i];
        glyph_atlas_flush(ctx->atlas);
        if (b->is_quote) {
            SDL_FRect bar = {ox + b->x * d, oy + b->y * d, b->w * d, b->h * d};
            render_rounded_rect(ctx->renderer, bar, 1.5f * d, theme->focus_border);
            continue;
        }
        SDL_FRect card = {ox + b->x * d, oy + b->y * d, b->w * d, b->h * d};
        render_rounded_rect(ctx->renderer, card, 6.0f * d, theme->code_bg);
        SDL_FRect div = {card.x, card.y + RICH_CODE_HEADER_H * d, card.w, 1.0f * d};
        render_set_color(ctx->renderer, theme->divider);
        SDL_RenderFillRect(ctx->renderer, &div);
        if (b->lang_label.len > 0) {
            float label_h = ui_text_line_height_pt(ctx->text, FONT_ID_SMALL_BOLD);
            float label_y = card.y + (RICH_CODE_HEADER_H - label_h) * 0.5f * d;
            ui_text_draw_px(ctx->text, FONT_ID_SMALL_BOLD, b->lang_label, theme->text_dim,
                            card.x + RICH_CODE_PAD_X * d, label_y);
        }
        glyph_atlas_flush(ctx->atlas);
        SDL_FRect btn = {ox + b->copy_x * d, oy + b->copy_y * d, b->copy_w * d, b->copy_h * d};
        render_code_copy_icon(ctx, btn);
    }
}

static void render_rich_run(RenderCtx *ctx, const UiCustom *custom, const RichRun *run, float ox, float oy,
                            uint16_t font_id, Clay_Color color) {
    float d = ctx->density;
    if (run->kind == RICH_RUN_SPACE) {
        return;
    }
    if (run->kind == RICH_RUN_TEXT || run->kind == RICH_RUN_LINK || run->kind == RICH_RUN_CODE_TOKEN) {
        uint16_t run_font = render_rich_font(font_id, run);
        float text_h = ui_text_line_height_pt(ctx->text, run_font);
        float y = run->y + (run->line_h - text_h) / 2.0f;
        Clay_Color draw_color = color;
        if (run->kind == RICH_RUN_CODE_TOKEN) {
            draw_color = syntax_hl_color((SyntaxTokenKind)run->syntax_kind, ui_theme_active());
        } else if ((run->style_flags & RICH_STYLE_MENTION) != 0u) {
            draw_color = THEME_LINK;
        } else if (run->kind == RICH_RUN_LINK) {
            draw_color = THEME_LINK;
        } else if ((run->style_flags & RICH_STYLE_QUOTE) != 0u) {
            draw_color = THEME_TEXT_DIM;
        }
        if ((run->style_flags & (RICH_STYLE_MENTION | RICH_STYLE_CHANNEL_LINK)) != 0u) {
            glyph_atlas_flush(ctx->atlas);
            Clay_Color pill_bg = THEME_LINK;
            pill_bg.a = 42.0f;
            SDL_FRect pill = {ox + (run->x - 2.0f) * d, oy + (run->y + 1.0f) * d,
                              (run->w + 4.0f) * d, (run->line_h - 2.0f) * d};
            render_rounded_rect(ctx->renderer, pill, 3.0f * d, pill_bg);
        } else if ((run->style_flags & RICH_STYLE_INLINE_CODE) != 0u) {
            glyph_atlas_flush(ctx->atlas);
            SDL_FRect pill = {ox + (run->x - 2.0f) * d, oy + (run->y + 1.0f) * d,
                              (run->w + 4.0f) * d, (run->line_h - 2.0f) * d};
            render_rounded_rect(ctx->renderer, pill, 3.0f * d, THEME_CODE_BG);
        }
        ui_text_draw_px(ctx->text, run_font, run->text, draw_color, ox + run->x * d, oy + y * d);
        if (run->kind == RICH_RUN_LINK) {
            glyph_atlas_flush(ctx->atlas);
            SDL_FRect ul = {ox + run->x * d, oy + (y + text_h - 1.5f) * d, run->w * d, 1.0f * d};
            render_set_color(ctx->renderer, draw_color);
            SDL_RenderFillRect(ctx->renderer, &ul);
        }
        if ((run->style_flags & RICH_STYLE_STRIKE) != 0u) {
            glyph_atlas_flush(ctx->atlas);
            SDL_FRect st = {ox + run->x * d, oy + (y + text_h * 0.52f) * d, run->w * d, 1.2f * d};
            render_set_color(ctx->renderer, draw_color);
            SDL_RenderFillRect(ctx->renderer, &st);
        }
        return;
    }
    float side = run->glyph_h;
    SDL_FRect dst = {ox + (run->x + (run->w - side) / 2.0f) * d, oy + (run->y + (run->line_h - side) / 2.0f) * d,
                     side * d, side * d};
    if (run->kind == RICH_RUN_EMOJI) {
        render_emoji(ctx, run->text, dst, color);
    } else if (!render_emote(ctx, custom->emotes, (int32_t)run->emote_ref, dst)) {
        glyph_atlas_flush(ctx->atlas);
        render_rounded_rect(ctx->renderer, dst, 4.0f * d, THEME_INPUT_BG);
    }
}

static UiText *g_measure_text = NULL;

static float render_measure(const void *userdata, StrSlice text) {
    (void)userdata;
    return ui_text_width_pt(g_measure_text, FONT_ID_BODY, text);
}

static void render_rich_selection(RenderCtx *ctx, const RichLayout *layout, StrSlice source, size_t start,
                                  size_t end, float ox, float oy) {
    if (start >= end) {
        return;
    }
    RichStyle style = {.measure = render_measure};
    float d = ctx->density;
    glyph_atlas_flush(ctx->atlas);
    render_set_color(ctx->renderer, THEME_SELECTION);
    for (size_t i = 0; i < layout->count; i++) {
        const RichRun *run = &layout->runs[i];
        float x0 = 0.0f;
        float x1 = 0.0f;
        if (rich_text_run_span(run, source, start, end, &style, &x0, &x1)) {
            SDL_FRect r = {ox + x0 * d, oy + run->y * d, (x1 - x0) * d, run->line_h * d};
            SDL_RenderFillRect(ctx->renderer, &r);
        }
    }
}

static void render_rich_layout(RenderCtx *ctx, const UiCustom *custom, const RichLayout *layout, float ox,
                               float oy, uint16_t font_id, Clay_Color color) {
    render_rich_blocks(ctx, layout, ox, oy);
    for (size_t i = 0; i < layout->count; i++) {
        render_rich_run(ctx, custom, &layout->runs[i], ox, oy, font_id, color);
    }
}

static void render_glyph(RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    StrSlice cluster = custom->data.glyph.cluster;
    if (custom->data.glyph.is_text) {
        ui_text_draw_px(ctx->text, FONT_ID_SMALL, cluster, THEME_TEXT_DIM, box.x, box.y);
        return;
    }
    if (custom->data.glyph.emote >= 0) {
        if (!render_emote(ctx, custom->emotes, custom->data.glyph.emote, box)) {
            glyph_atlas_flush(ctx->atlas);
            render_rounded_rect(ctx->renderer, box, 4.0f * ctx->density, THEME_INPUT_BG);
        }
        return;
    }
    render_emoji(ctx, cluster, box, THEME_TEXT);
}

static void render_input_line(RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    const RichLayout *layout = custom->data.input_line.layout;
    float d = ctx->density;
    float line_h_pt = ui_text_line_height_pt(ctx->text, FONT_ID_BODY);
    float line_h = line_h_pt * d;
    float caret_x = custom->data.input_line.caret_x * d;
    float caret_w = THEME_CURSOR_WIDTH * d;
    float scroll_x = render_input_scroll(custom->data.input_line.caret_x, THEME_CURSOR_WIDTH, box.w / d) * d;
    float scroll_y = 0.0f;
    float base_y = box.y + (box.h - line_h) / 2.0f;
    if (custom->data.input_line.multiline) {
        float top_pad = 8.0f * d;
        float avail_h_pt = (box.h - 2.0f * top_pad) / d;
        if (avail_h_pt < line_h_pt) {
            avail_h_pt = line_h_pt;
        }
        scroll_y = render_input_scroll_y(custom->data.input_line.caret_y, line_h_pt, avail_h_pt) * d;
        base_y = box.y + top_pad - scroll_y;
    }

    glyph_atlas_flush(ctx->atlas);
    SDL_Rect previous_clip = {0};
    bool had_clip = SDL_RenderClipEnabled(ctx->renderer);
    SDL_GetRenderClipRect(ctx->renderer, &previous_clip);
    SDL_Rect clip = {(int)box.x, (int)box.y, (int)SDL_ceilf(box.w), (int)SDL_ceilf(box.h)};
    if (!render_clip_within_parent(ctx, &clip)) {
        return;
    }
    SDL_SetRenderClipRect(ctx->renderer, &clip);

    if (layout != NULL) {
        float layout_y = custom->data.input_line.multiline
                             ? base_y
                             : (box.y + (box.h - layout->height * d) / 2.0f);
        render_rich_selection(ctx, layout, custom->data.input_line.text, custom->data.input_line.sel_start,
                              custom->data.input_line.sel_end, box.x - scroll_x, layout_y);
        render_rich_layout(ctx, custom, layout, box.x - scroll_x, layout_y, FONT_ID_BODY, THEME_TEXT);
    } else {
        Clay_Color color = custom->data.input_line.is_placeholder ? THEME_TEXT_DIM : THEME_TEXT;
        ui_text_draw_px(ctx->text, FONT_ID_BODY, custom->data.input_line.text, color, box.x, base_y);
    }
    glyph_atlas_flush(ctx->atlas);
    if (custom->data.input_line.has_focus) {
        float caret_draw_y = custom->data.input_line.multiline
                                 ? (base_y + custom->data.input_line.caret_y * d)
                                 : base_y;
        SDL_FRect caret = {box.x + caret_x - scroll_x, caret_draw_y, caret_w, line_h};
        render_set_color(ctx->renderer, THEME_CURSOR);
        SDL_RenderFillRect(ctx->renderer, &caret);
    }
    SDL_SetRenderClipRect(ctx->renderer, had_clip ? &previous_clip : NULL);
}

static void render_thick_line(SDL_Renderer *renderer, SDL_FPoint a, SDL_FPoint b, float w, SDL_FColor color) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float len = SDL_sqrtf(dx * dx + dy * dy);
    if (len <= 0.0f) {
        return;
    }
    float nx = -dy / len * (w / 2.0f);
    float ny = dx / len * (w / 2.0f);
    SDL_Vertex verts[4] = {
        {.position = {a.x + nx, a.y + ny}, .color = color},
        {.position = {b.x + nx, b.y + ny}, .color = color},
        {.position = {b.x - nx, b.y - ny}, .color = color},
        {.position = {a.x - nx, a.y - ny}, .color = color},
    };
    static const int indices[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(renderer, NULL, verts, 4, indices, 6);
}

static void render_icon_play(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor color) {
    float h = r.h * 0.62f;
    float w = h * 0.88f;
    float x = r.x + (r.w - w) / 2.0f + w * 0.08f;
    float y = r.y + (r.h - h) / 2.0f;
    SDL_Vertex verts[3] = {
        {.position = {x, y}, .color = color},
        {.position = {x + w, y + h / 2.0f}, .color = color},
        {.position = {x, y + h}, .color = color},
    };
    SDL_RenderGeometry(renderer, NULL, verts, 3, NULL, 0);
}

static void render_icon_pause(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float h = r.h * 0.58f;
    float bar = r.w * 0.2f;
    float gap = r.w * 0.16f;
    float x = r.x + (r.w - 2.0f * bar - gap) / 2.0f;
    float y = r.y + (r.h - h) / 2.0f;
    render_rounded_rect(renderer, (SDL_FRect){x, y, bar, h}, bar * 0.25f, color);
    render_rounded_rect(renderer, (SDL_FRect){x + bar + gap, y, bar, h}, bar * 0.25f, color);
}

static void render_icon_corners(SDL_Renderer *renderer, SDL_FRect r, bool is_out, SDL_FColor color) {
    float inset = r.w * 0.16f;
    float arm = r.w * 0.26f;
    float t = SDL_max(1.5f, r.w * 0.11f);
    float x0 = r.x + inset;
    float y0 = r.y + inset;
    float x1 = r.x + r.w - inset;
    float y1 = r.y + r.h - inset;
    const float vx[4] = {x0, x1, x1, x0};
    const float vy[4] = {y0, y0, y1, y1};
    const float sx[4] = {1.0f, -1.0f, -1.0f, 1.0f};
    const float sy[4] = {1.0f, 1.0f, -1.0f, -1.0f};
    for (int i = 0; i < 4; i++) {
        float cx = is_out ? vx[i] : vx[i] + sx[i] * arm;
        float cy = is_out ? vy[i] : vy[i] + sy[i] * arm;
        float ax = is_out ? sx[i] * arm : -sx[i] * arm;
        float ay = is_out ? sy[i] * arm : -sy[i] * arm;
        float ex = (ax > 0.0f ? -t : t) / 2.0f;
        float ey = (ay > 0.0f ? -t : t) / 2.0f;
        render_thick_line(renderer, (SDL_FPoint){cx + ex, cy}, (SDL_FPoint){cx + ax, cy}, t, color);
        render_thick_line(renderer, (SDL_FPoint){cx, cy + ey}, (SDL_FPoint){cx, cy + ay}, t, color);
    }
}

static void render_icon_close(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor color) {
    float inset = r.w * 0.24f;
    float t = SDL_max(1.5f, r.w * 0.1f);
    SDL_FPoint a = {r.x + inset, r.y + inset};
    SDL_FPoint b = {r.x + r.w - inset, r.y + r.h - inset};
    render_thick_line(renderer, a, b, t, color);
    render_thick_line(renderer, (SDL_FPoint){b.x, a.y}, (SDL_FPoint){a.x, b.y}, t, color);
}

static void render_arc(SDL_Renderer *renderer, float cx, float cy, float radius, float a0, float a1,
                       float thickness, int segments, SDL_FColor color) {
    if (segments < 2) {
        segments = 2;
    }
    if (segments > 16) {
        segments = 16;
    }
    float r_out = radius + thickness * 0.5f;
    float r_in = SDL_max(0.0f, radius - thickness * 0.5f);
    SDL_Vertex verts[34];
    int indices[96];
    for (int i = 0; i <= segments; i++) {
        float a = a0 + (a1 - a0) * ((float)i / (float)segments);
        float ca = SDL_cosf(a);
        float sa = SDL_sinf(a);
        verts[i * 2 + 0] = (SDL_Vertex){.position = {cx + ca * r_out, cy + sa * r_out}, .color = color};
        verts[i * 2 + 1] = (SDL_Vertex){.position = {cx + ca * r_in, cy + sa * r_in}, .color = color};
    }
    for (int i = 0; i < segments; i++) {
        int v = i * 2;
        int k = i * 6;
        indices[k + 0] = v + 0;
        indices[k + 1] = v + 2;
        indices[k + 2] = v + 1;
        indices[k + 3] = v + 1;
        indices[k + 4] = v + 2;
        indices[k + 5] = v + 3;
    }
    SDL_RenderGeometry(renderer, NULL, verts, (segments + 1) * 2, indices, segments * 6);
}

static void render_icon_plus(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float span = r.w * 0.56f;
    float t = SDL_max(1.5f, r.w * 0.11f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_rounded_rect(renderer, (SDL_FRect){cx - span * 0.5f, cy - t * 0.5f, span, t}, t * 0.5f, color);
    render_rounded_rect(renderer, (SDL_FRect){cx - t * 0.5f, cy - span * 0.5f, t, span}, t * 0.5f, color);
}

static void render_icon_smile(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float pad = r.w * 0.08f;
    float side = r.w - 2.0f * pad;
    float t = SDL_max(1.4f, r.w * 0.09f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_rounded_border(renderer, (SDL_FRect){r.x + pad, r.y + pad, side, side}, side * 0.5f, t, color);
    float eye = SDL_max(1.6f, side * 0.11f);
    float ex = side * 0.16f;
    float ey = cy - side * 0.09f;
    render_rounded_rect(renderer, (SDL_FRect){cx - ex - eye * 0.5f, ey - eye * 0.5f, eye, eye},
                        eye * 0.5f, color);
    render_rounded_rect(renderer, (SDL_FRect){cx + ex - eye * 0.5f, ey - eye * 0.5f, eye, eye},
                        eye * 0.5f, color);
    render_arc(renderer, cx, cy + side * 0.02f, side * 0.24f, 0.18f * SDL_PI_F, 0.82f * SDL_PI_F,
               t * 0.9f, 10, fc);
}

static void render_icon_video(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    float bx = r.x + r.w * 0.08f;
    float by = r.y + r.h * 0.23f;
    float bw = r.w * 0.54f;
    float bh = r.h * 0.54f;
    float cy = r.y + r.h * 0.5f;
    render_rounded_border(renderer, (SDL_FRect){bx, by, bw, bh}, r.w * 0.12f, t, color);
    float lx0 = bx + bw - t * 0.5f;
    float lx1 = r.x + r.w * 0.91f;
    SDL_FPoint p0 = {lx0, cy - r.h * 0.10f};
    SDL_FPoint p1 = {lx1, cy - r.h * 0.21f};
    SDL_FPoint p2 = {lx1, cy + r.h * 0.21f};
    SDL_FPoint p3 = {lx0, cy + r.h * 0.10f};
    render_thick_line(renderer, p0, p1, t, fc);
    render_thick_line(renderer, p1, p2, t, fc);
    render_thick_line(renderer, p2, p3, t, fc);
}

static void render_icon_mic(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    float cx = r.x + r.w * 0.5f;
    float pw = r.w * 0.30f;
    float ph = r.h * 0.46f;
    render_rounded_border(renderer, (SDL_FRect){cx - pw * 0.5f, r.y + r.h * 0.09f, pw, ph},
                          pw * 0.5f, t, color);
    render_arc(renderer, cx, r.y + r.h * 0.43f, r.w * 0.27f, 0.0f, SDL_PI_F, t, 10, fc);
    float stem_top = r.y + r.h * 0.70f;
    float base_y = r.y + r.h * 0.88f;
    render_thick_line(renderer, (SDL_FPoint){cx, stem_top}, (SDL_FPoint){cx, base_y}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){cx - r.w * 0.17f, base_y},
                      (SDL_FPoint){cx + r.w * 0.17f, base_y}, t, fc);
}

static void render_icon_code(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.09f);
    float cy = r.y + r.h * 0.5f;
    float dy = r.h * 0.26f;
    float lx0 = r.x + r.w * 0.12f;
    float lx1 = r.x + r.w * 0.38f;
    render_thick_line(renderer, (SDL_FPoint){lx0, cy}, (SDL_FPoint){lx1, cy - dy}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){lx0, cy}, (SDL_FPoint){lx1, cy + dy}, t, fc);
    float rx0 = r.x + r.w * 0.88f;
    float rx1 = r.x + r.w * 0.62f;
    render_thick_line(renderer, (SDL_FPoint){rx0, cy}, (SDL_FPoint){rx1, cy - dy}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){rx0, cy}, (SDL_FPoint){rx1, cy + dy}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.45f, r.y + r.h * 0.76f},
                      (SDL_FPoint){r.x + r.w * 0.55f, r.y + r.h * 0.24f}, t, fc);
}

static void render_icon_send(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float cy = r.y + r.h * 0.5f;
    float x_back = r.x + r.w * 0.12f;
    float x_notch = r.x + r.w * 0.24f;
    float x_tip = r.x + r.w * 0.90f;
    SDL_Vertex verts[6] = {
        {.position = {x_back, r.y + r.h * 0.14f}, .color = fc},
        {.position = {x_tip, cy}, .color = fc},
        {.position = {x_notch, cy - r.h * 0.05f}, .color = fc},
        {.position = {x_notch, cy + r.h * 0.05f}, .color = fc},
        {.position = {x_tip, cy}, .color = fc},
        {.position = {x_back, r.y + r.h * 0.86f}, .color = fc},
    };
    SDL_RenderGeometry(renderer, NULL, verts, 6, NULL, 0);
}

static void render_icon_chevron_down(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float scaled = r.w * 0.13f;
    float t = (scaled > 1.3f) ? scaled : 1.3f;
    float mx = r.x + r.w * 0.50f;
    float lx = r.x + r.w * 0.20f;
    float rx = r.x + r.w * 0.80f;
    float ty = r.y + r.h * 0.34f;
    float by = r.y + r.h * 0.68f;
    render_thick_line(renderer, (SDL_FPoint){lx, ty}, (SDL_FPoint){mx, by}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){mx, by}, (SDL_FPoint){rx, ty}, t, fc);
}

static void render_icon_add_reaction(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float face = r.w * 0.84f;
    render_icon_smile(renderer, (SDL_FRect){r.x, r.y + r.h - face, face, face}, color, fc);
    float plus = r.w * 0.44f;
    render_icon_plus(renderer, (SDL_FRect){r.x + r.w - plus, r.y, plus, plus}, color);
}

static void render_icon_thread(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    SDL_FRect bubble = {r.x + r.w * 0.10f, r.y + r.h * 0.14f, r.w * 0.80f, r.h * 0.58f};
    render_rounded_border(renderer, bubble, r.w * 0.16f, t, color);
    float tail_top = bubble.y + bubble.h - t * 0.5f;
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.26f, tail_top},
                      (SDL_FPoint){r.x + r.w * 0.22f, r.y + r.h * 0.90f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.22f, r.y + r.h * 0.90f},
                      (SDL_FPoint){r.x + r.w * 0.46f, tail_top}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.30f, r.y + r.h * 0.36f},
                      (SDL_FPoint){r.x + r.w * 0.70f, r.y + r.h * 0.36f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.30f, r.y + r.h * 0.51f},
                      (SDL_FPoint){r.x + r.w * 0.56f, r.y + r.h * 0.51f}, t, fc);
}

static void render_icon_forward(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.09f);
    float radius = r.w * 0.42f;
    float cx = r.x + r.w * 0.58f;
    float cy = r.y + r.h * 0.80f;
    float top_y = cy - radius;
    render_arc(renderer, cx, cy, radius, SDL_PI_F, 1.5f * SDL_PI_F, t, 10, fc);
    float tip_x = r.x + r.w * 0.88f;
    render_thick_line(renderer, (SDL_FPoint){cx, top_y}, (SDL_FPoint){tip_x, top_y}, t, fc);
    float head = r.w * 0.20f;
    render_thick_line(renderer, (SDL_FPoint){tip_x - head, top_y - head},
                      (SDL_FPoint){tip_x, top_y}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){tip_x - head, top_y + head},
                      (SDL_FPoint){tip_x, top_y}, t, fc);
}

static void render_icon_more_vertical(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float dot = SDL_max(2.0f, r.w * 0.15f);
    float cx = r.x + r.w * 0.5f;
    for (int i = 0; i < 3; i++) {
        float cy = r.y + r.h * (0.20f + 0.30f * (float)i);
        render_rounded_rect(renderer, (SDL_FRect){cx - dot * 0.5f, cy - dot * 0.5f, dot, dot}, dot * 0.5f, color);
    }
}

static void render_polyline(SDL_Renderer *renderer, SDL_FRect r, const SDL_FPoint *pts, int count, bool is_closed,
                            float t, Clay_Color color) {
    SDL_FColor fc = render_fcolor(color);
    for (int i = 0; i < count; i++) {
        SDL_FPoint a = {r.x + r.w * pts[i].x, r.y + r.h * pts[i].y};
        render_rounded_rect(renderer, (SDL_FRect){a.x - t * 0.5f, a.y - t * 0.5f, t, t}, t * 0.5f, color);
        bool has_next = (i + 1 < count) || is_closed;
        if (has_next) {
            int j = (i + 1) % count;
            SDL_FPoint b = {r.x + r.w * pts[j].x, r.y + r.h * pts[j].y};
            render_thick_line(renderer, a, b, t, fc);
        }
    }
}

static void render_icon_bell(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    float cx = r.x + r.w * 0.5f;
    render_arc(renderer, cx, r.y + r.h * 0.42f, r.w * 0.26f, SDL_PI_F, 2.0f * SDL_PI_F, t, 10, fc);
    static const SDL_FPoint body[4] = {{0.24f, 0.42f}, {0.20f, 0.72f}, {0.80f, 0.72f}, {0.76f, 0.42f}};
    render_polyline(renderer, r, body, 4, false, t, color);
    float clapper = SDL_max(2.0f, r.w * 0.16f);
    render_rounded_rect(renderer, (SDL_FRect){cx - clapper * 0.5f, r.y + r.h * 0.78f, clapper, clapper},
                        clapper * 0.5f, color);
}

static void render_icon_bookmark(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    static const SDL_FPoint ribbon[5] = {
        {0.28f, 0.14f}, {0.72f, 0.14f}, {0.72f, 0.86f}, {0.50f, 0.66f}, {0.28f, 0.86f},
    };
    render_polyline(renderer, r, ribbon, 5, true, t, color);
}

static void render_icon_unreads(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    float dot = SDL_max(2.2f, r.w * 0.15f);
    for (int i = 0; i < 3; i++) {
        float cy = r.y + r.h * (0.26f + 0.24f * (float)i);
        render_rounded_rect(renderer, (SDL_FRect){r.x + r.w * 0.18f - dot * 0.5f, cy - dot * 0.5f, dot, dot},
                            dot * 0.5f, color);
        render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.38f, cy}, (SDL_FPoint){r.x + r.w * 0.86f, cy}, t, fc);
    }
}

static void render_icon_plane(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.4f, r.w * 0.085f);
    static const SDL_FPoint outline[4] = {{0.12f, 0.16f}, {0.88f, 0.50f}, {0.12f, 0.84f}, {0.26f, 0.50f}};
    static const SDL_FPoint fold[2] = {{0.26f, 0.50f}, {0.88f, 0.50f}};
    render_polyline(renderer, r, outline, 4, true, t, color);
    render_polyline(renderer, r, fold, 2, false, t, color);
}

static void render_icon_search(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.4f, r.w * 0.09f);
    float cx = r.x + r.w * 0.42f;
    float cy = r.y + r.h * 0.42f;
    float radius = r.w * 0.26f;
    render_arc(renderer, cx, cy, radius, 0.0f, SDL_PI_F, t, 12, fc);
    render_arc(renderer, cx, cy, radius, SDL_PI_F, 2.0f * SDL_PI_F, t, 12, fc);
    float d = radius * 0.7071f + t * 0.3f;
    render_thick_line(renderer, (SDL_FPoint){cx + d, cy + d}, (SDL_FPoint){r.x + r.w * 0.86f, r.y + r.h * 0.86f}, t,
                      fc);
}

static void render_person(SDL_Renderer *renderer, float cx, float top, float scale, float t, SDL_FColor fc) {
    float head = scale * 0.17f;
    render_arc(renderer, cx, top + head, head, 0.0f, SDL_PI_F, t, 8, fc);
    render_arc(renderer, cx, top + head, head, SDL_PI_F, 2.0f * SDL_PI_F, t, 8, fc);
    render_arc(renderer, cx, top + scale * 0.78f, scale * 0.30f, SDL_PI_F, 2.0f * SDL_PI_F, t, 10, fc);
}

static void render_icon_people(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    render_person(renderer, r.x + r.w * 0.64f, r.y + r.h * 0.12f, r.w * 0.80f, t, fc);
    render_person(renderer, r.x + r.w * 0.34f, r.y + r.h * 0.22f, r.w * 0.80f, t, fc);
}

static void render_icon_sections(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    static const SDL_FPoint top[4] = {{0.50f, 0.14f}, {0.88f, 0.34f}, {0.50f, 0.54f}, {0.12f, 0.34f}};
    static const SDL_FPoint mid[3] = {{0.12f, 0.52f}, {0.50f, 0.72f}, {0.88f, 0.52f}};
    static const SDL_FPoint low[3] = {{0.12f, 0.68f}, {0.50f, 0.88f}, {0.88f, 0.68f}};
    render_polyline(renderer, r, top, 4, true, t, color);
    render_polyline(renderer, r, mid, 3, false, t, color);
    render_polyline(renderer, r, low, 3, false, t, color);
}

static void render_circle_outline(SDL_Renderer *renderer, float cx, float cy, float radius, float t, SDL_FColor fc) {
    render_arc(renderer, cx, cy, radius, 0.0f, SDL_PI_F, t, 12, fc);
    render_arc(renderer, cx, cy, radius, SDL_PI_F, 2.0f * SDL_PI_F, t, 12, fc);
}

static void render_icon_phone(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.6f, r.w * 0.11f);
    float cx = r.x + r.w * 0.66f;
    float cy = r.y + r.h * 0.34f;
    float radius = r.w * 0.42f;
    render_arc(renderer, cx, cy, radius, 0.55f * SDL_PI_F, 1.05f * SDL_PI_F, t, 10, fc);
    float pad = t * 1.7f;
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.56f, r.y + r.h * 0.76f},
                      (SDL_FPoint){r.x + r.w * 0.84f, r.y + r.h * 0.80f}, pad, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.24f, r.y + r.h * 0.44f},
                      (SDL_FPoint){r.x + r.w * 0.20f, r.y + r.h * 0.16f}, pad, fc);
}

static void render_icon_sliders(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    float knob = SDL_max(3.5f, r.w * 0.22f);
    static const float KNOB_X[3] = {0.34f, 0.66f, 0.44f};
    for (int i = 0; i < 3; i++) {
        float cy = r.y + r.h * (0.24f + 0.26f * (float)i);
        render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.12f, cy}, (SDL_FPoint){r.x + r.w * 0.88f, cy}, t, fc);
        float kx = r.x + r.w * KNOB_X[i];
        render_rounded_rect(renderer, (SDL_FRect){kx - knob * 0.5f, cy - knob * 0.5f, knob, knob}, knob * 0.5f,
                            color);
    }
}

static void render_icon_star(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, bool is_filled) {
    SDL_FPoint pts[10];
    for (int i = 0; i < 10; i++) {
        float radius = (i % 2 == 0) ? 0.42f : 0.18f;
        float a = -0.5f * SDL_PI_F + (float)i * (SDL_PI_F / 5.0f);
        pts[i] = (SDL_FPoint){0.5f + radius * SDL_cosf(a), 0.54f + radius * SDL_sinf(a)};
    }
    if (!is_filled) {
        render_polyline(renderer, r, pts, 10, true, SDL_max(1.3f, r.w * 0.08f), color);
        return;
    }
    SDL_FColor fc = render_fcolor(color);
    SDL_Vertex verts[11];
    int indices[30];
    verts[0] = (SDL_Vertex){.position = {r.x + r.w * 0.5f, r.y + r.h * 0.54f}, .color = fc};
    for (int i = 0; i < 10; i++) {
        verts[i + 1] = (SDL_Vertex){.position = {r.x + r.w * pts[i].x, r.y + r.h * pts[i].y}, .color = fc};
        indices[i * 3 + 0] = 0;
        indices[i * 3 + 1] = i + 1;
        indices[i * 3 + 2] = (i + 1) % 10 + 1;
    }
    SDL_RenderGeometry(renderer, NULL, verts, 11, indices, 30);
}

static void render_icon_info(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    float cx = r.x + r.w * 0.5f;
    render_circle_outline(renderer, cx, r.y + r.h * 0.5f, r.w * 0.38f, t, fc);
    float dot = SDL_max(2.0f, r.w * 0.12f);
    render_rounded_rect(renderer, (SDL_FRect){cx - dot * 0.5f, r.y + r.h * 0.30f - dot * 0.5f, dot, dot}, dot * 0.5f,
                        color);
    render_thick_line(renderer, (SDL_FPoint){cx, r.y + r.h * 0.44f}, (SDL_FPoint){cx, r.y + r.h * 0.72f}, t, fc);
}

static void render_icon_doc(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    static const SDL_FPoint page[5] = {{0.22f, 0.10f}, {0.60f, 0.10f}, {0.78f, 0.28f}, {0.78f, 0.90f}, {0.22f, 0.90f}};
    render_polyline(renderer, r, page, 5, true, t, color);
    for (int i = 0; i < 3; i++) {
        float y = r.y + r.h * (0.46f + 0.15f * (float)i);
        render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.36f, y}, (SDL_FPoint){r.x + r.w * 0.64f, y}, t, fc);
    }
}

static void render_icon_pin(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    static const SDL_FPoint head[2] = {{0.30f, 0.12f}, {0.70f, 0.12f}};
    static const SDL_FPoint body[6] = {{0.38f, 0.12f}, {0.38f, 0.40f}, {0.24f, 0.56f},
                                       {0.76f, 0.56f}, {0.62f, 0.40f}, {0.62f, 0.12f}};
    static const SDL_FPoint needle[2] = {{0.50f, 0.56f}, {0.50f, 0.90f}};
    render_polyline(renderer, r, head, 2, false, t, color);
    render_polyline(renderer, r, body, 6, false, t, color);
    render_polyline(renderer, r, needle, 2, false, t, color);
}

static void render_icon_gear(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_circle_outline(renderer, cx, cy, r.w * 0.13f, t, fc);
    render_circle_outline(renderer, cx, cy, r.w * 0.28f, t, fc);
    for (int i = 0; i < 8; i++) {
        float a = (float)i * (SDL_PI_F / 4.0f);
        float ca = SDL_cosf(a);
        float sa = SDL_sinf(a);
        render_thick_line(renderer, (SDL_FPoint){cx + ca * r.w * 0.28f, cy + sa * r.h * 0.28f},
                          (SDL_FPoint){cx + ca * r.w * 0.42f, cy + sa * r.h * 0.42f}, t * 1.7f, fc);
    }
}

static void render_icon_chevron_right(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    static const SDL_FPoint pts[3] = {{0.36f, 0.20f}, {0.66f, 0.50f}, {0.36f, 0.80f}};
    render_polyline(renderer, r, pts, 3, false, SDL_max(1.3f, r.w * 0.13f), color);
}

static void render_icon_screen_share(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.085f);
    static const SDL_FPoint frame[4] = {{0.10f, 0.16f}, {0.90f, 0.16f}, {0.90f, 0.72f}, {0.10f, 0.72f}};
    render_polyline(renderer, r, frame, 4, true, t, color);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.72f},
                      (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.86f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.30f, r.y + r.h * 0.86f},
                      (SDL_FPoint){r.x + r.w * 0.70f, r.y + r.h * 0.86f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.60f},
                      (SDL_FPoint){r.x + r.w * 0.50f, r.y + r.h * 0.30f}, t, fc);
    static const SDL_FPoint tip[3] = {{0.36f, 0.43f}, {0.50f, 0.28f}, {0.64f, 0.43f}};
    render_polyline(renderer, r, tip, 3, false, t, color);
}

static void render_icon_record(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.085f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_circle_outline(renderer, cx, cy, r.w * 0.38f, t, fc);
    render_circle_outline(renderer, cx, cy, r.w * 0.14f, r.w * 0.14f, fc);
}

static void render_icon_blur(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.2f, r.w * 0.08f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_circle_outline(renderer, cx, cy, r.w * 0.20f, t, fc);
    for (int i = 0; i < 8; i++) {
        float a = (float)i * (SDL_PI_F / 4.0f);
        float px = cx + SDL_cosf(a) * r.w * 0.38f;
        float py = cy + SDL_sinf(a) * r.h * 0.38f;
        render_thick_line(renderer, (SDL_FPoint){px - t * 0.4f, py}, (SDL_FPoint){px + t * 0.4f, py}, t * 1.1f, fc);
    }
}

static void render_icon_captions(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.085f);
    static const SDL_FPoint box[4] = {{0.10f, 0.22f}, {0.90f, 0.22f}, {0.90f, 0.78f}, {0.10f, 0.78f}};
    render_polyline(renderer, r, box, 4, true, t, color);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.24f, r.y + r.h * 0.44f},
                      (SDL_FPoint){r.x + r.w * 0.54f, r.y + r.h * 0.44f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.62f, r.y + r.h * 0.44f},
                      (SDL_FPoint){r.x + r.w * 0.76f, r.y + r.h * 0.44f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.24f, r.y + r.h * 0.60f},
                      (SDL_FPoint){r.x + r.w * 0.40f, r.y + r.h * 0.60f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){r.x + r.w * 0.48f, r.y + r.h * 0.60f},
                      (SDL_FPoint){r.x + r.w * 0.76f, r.y + r.h * 0.60f}, t, fc);
}

static void render_icon_shield(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.085f);
    static const SDL_FPoint shield[5] = {
        {0.50f, 0.12f}, {0.84f, 0.24f}, {0.78f, 0.62f}, {0.50f, 0.88f}, {0.22f, 0.62f}
    };
    static const SDL_FPoint left[2] = {{0.22f, 0.62f}, {0.16f, 0.24f}};
    static const SDL_FPoint top_l[2] = {{0.16f, 0.24f}, {0.50f, 0.12f}};
    render_polyline(renderer, r, shield, 5, false, t, color);
    render_polyline(renderer, r, left, 2, false, t, color);
    render_polyline(renderer, r, top_l, 2, false, t, color);
}

static void render_icon_clock(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    float cx = r.x + r.w * 0.5f;
    float cy = r.y + r.h * 0.5f;
    render_circle_outline(renderer, cx, cy, r.w * 0.38f, t, fc);
    render_thick_line(renderer, (SDL_FPoint){cx, cy}, (SDL_FPoint){cx, r.y + r.h * 0.26f}, t, fc);
    render_thick_line(renderer, (SDL_FPoint){cx, cy}, (SDL_FPoint){r.x + r.w * 0.68f, cy}, t, fc);
}

static void render_icon_person(SDL_Renderer *renderer, SDL_FRect r, SDL_FColor fc) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    render_person(renderer, r.x + r.w * 0.5f, r.y + r.h * 0.10f, r.w * 0.92f, t, fc);
}

static void render_icon_mail(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    SDL_FRect envelope = {r.x + r.w * 0.12f, r.y + r.h * 0.24f, r.w * 0.76f, r.h * 0.52f};
    render_rounded_border(renderer, envelope, r.w * 0.08f, t, color);
    static const SDL_FPoint flap[3] = {{0.16f, 0.30f}, {0.50f, 0.56f}, {0.84f, 0.30f}};
    render_polyline(renderer, r, flap, 3, false, t, color);
}

static void render_icon_copy(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    SDL_FRect front = {r.x + r.w * 0.34f, r.y + r.h * 0.34f, r.w * 0.54f, r.h * 0.54f};
    render_rounded_border(renderer, front, r.w * 0.10f, t, color);
    static const SDL_FPoint back[5] = {
        {0.24f, 0.66f}, {0.12f, 0.66f}, {0.12f, 0.12f}, {0.66f, 0.12f}, {0.66f, 0.24f}
    };
    render_polyline(renderer, r, back, 5, false, t, color);
}

static void render_icon_checkbox(SDL_Renderer *renderer, SDL_FRect r, bool is_checked, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    SDL_FRect box = {r.x + r.w * 0.12f, r.y + r.h * 0.12f, r.w * 0.76f, r.h * 0.76f};
    render_rounded_border(renderer, box, r.w * 0.14f, t, color);
    if (is_checked) {
        static const SDL_FPoint tick[3] = {{0.28f, 0.52f}, {0.44f, 0.68f}, {0.72f, 0.34f}};
        render_polyline(renderer, r, tick, 3, false, t, color);
    }
}

static void render_icon_pencil(SDL_Renderer *renderer, SDL_FRect r, Clay_Color color) {
    float t = SDL_max(1.3f, r.w * 0.08f);
    static const SDL_FPoint body[5] = {
        {0.12f, 0.88f}, {0.18f, 0.64f}, {0.68f, 0.14f}, {0.86f, 0.32f}, {0.36f, 0.82f}
    };
    render_polyline(renderer, r, body, 5, true, t, color);
}

static void render_icon(RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    glyph_atlas_flush(ctx->atlas);
    Clay_Color color = custom->data.icon.color;
    SDL_FColor fc = render_fcolor(color);
    switch (custom->data.icon.kind) {
    case UI_ICON_PLAY:         render_icon_play(ctx->renderer, box, fc); break;
    case UI_ICON_PAUSE:        render_icon_pause(ctx->renderer, box, color); break;
    case UI_ICON_EXPAND:       render_icon_corners(ctx->renderer, box, true, fc); break;
    case UI_ICON_COLLAPSE:     render_icon_corners(ctx->renderer, box, false, fc); break;
    case UI_ICON_CLOSE:        render_icon_close(ctx->renderer, box, fc); break;
    case UI_ICON_PLUS:         render_icon_plus(ctx->renderer, box, color); break;
    case UI_ICON_SMILE:        render_icon_smile(ctx->renderer, box, color, fc); break;
    case UI_ICON_VIDEO:        render_icon_video(ctx->renderer, box, color, fc); break;
    case UI_ICON_MIC:          render_icon_mic(ctx->renderer, box, color, fc); break;
    case UI_ICON_CODE:         render_icon_code(ctx->renderer, box, fc); break;
    case UI_ICON_SEND:         render_icon_send(ctx->renderer, box, fc); break;
    case UI_ICON_CHEVRON_DOWN: render_icon_chevron_down(ctx->renderer, box, fc); break;
    case UI_ICON_ADD_REACTION:  render_icon_add_reaction(ctx->renderer, box, color, fc); break;
    case UI_ICON_THREAD:        render_icon_thread(ctx->renderer, box, color, fc); break;
    case UI_ICON_FORWARD:       render_icon_forward(ctx->renderer, box, fc); break;
    case UI_ICON_MORE_VERTICAL: render_icon_more_vertical(ctx->renderer, box, color); break;
    case UI_ICON_BELL:          render_icon_bell(ctx->renderer, box, color, fc); break;
    case UI_ICON_BOOKMARK:      render_icon_bookmark(ctx->renderer, box, color); break;
    case UI_ICON_UNREADS:       render_icon_unreads(ctx->renderer, box, color, fc); break;
    case UI_ICON_PLANE:         render_icon_plane(ctx->renderer, box, color); break;
    case UI_ICON_SEARCH:        render_icon_search(ctx->renderer, box, fc); break;
    case UI_ICON_PEOPLE:        render_icon_people(ctx->renderer, box, fc); break;
    case UI_ICON_SECTIONS:      render_icon_sections(ctx->renderer, box, color); break;
    case UI_ICON_PHONE:         render_icon_phone(ctx->renderer, box, fc); break;
    case UI_ICON_SLIDERS:       render_icon_sliders(ctx->renderer, box, color, fc); break;
    case UI_ICON_STAR:          render_icon_star(ctx->renderer, box, color, false); break;
    case UI_ICON_STAR_FILLED:   render_icon_star(ctx->renderer, box, color, true); break;
    case UI_ICON_INFO:          render_icon_info(ctx->renderer, box, color, fc); break;
    case UI_ICON_DOC:           render_icon_doc(ctx->renderer, box, color, fc); break;
    case UI_ICON_PIN:           render_icon_pin(ctx->renderer, box, color); break;
    case UI_ICON_BELL_OFF:
        render_icon_bell(ctx->renderer, box, color, fc);
        render_thick_line(ctx->renderer, (SDL_FPoint){box.x + box.w * 0.12f, box.y + box.h * 0.12f},
                          (SDL_FPoint){box.x + box.w * 0.88f, box.y + box.h * 0.88f}, SDL_max(1.4f, box.w * 0.09f),
                          fc);
        break;
    case UI_ICON_GEAR:          render_icon_gear(ctx->renderer, box, fc); break;
    case UI_ICON_CHEVRON_RIGHT: render_icon_chevron_right(ctx->renderer, box, color); break;
    case UI_ICON_MIC_OFF:
        render_icon_mic(ctx->renderer, box, color, fc);
        render_thick_line(ctx->renderer, (SDL_FPoint){box.x + box.w * 0.14f, box.y + box.h * 0.14f},
                          (SDL_FPoint){box.x + box.w * 0.86f, box.y + box.h * 0.86f}, SDL_max(1.4f, box.w * 0.09f),
                          fc);
        break;
    case UI_ICON_VIDEO_OFF:
        render_icon_video(ctx->renderer, box, color, fc);
        render_thick_line(ctx->renderer, (SDL_FPoint){box.x + box.w * 0.14f, box.y + box.h * 0.14f},
                          (SDL_FPoint){box.x + box.w * 0.86f, box.y + box.h * 0.86f}, SDL_max(1.4f, box.w * 0.09f),
                          fc);
        break;
    case UI_ICON_SCREEN_SHARE:  render_icon_screen_share(ctx->renderer, box, color, fc); break;
    case UI_ICON_RECORD:        render_icon_record(ctx->renderer, box, fc); break;
    case UI_ICON_BLUR:          render_icon_blur(ctx->renderer, box, fc); break;
    case UI_ICON_CAPTIONS:      render_icon_captions(ctx->renderer, box, color, fc); break;
    case UI_ICON_SHIELD:        render_icon_shield(ctx->renderer, box, color); break;
    case UI_ICON_CLOCK:         render_icon_clock(ctx->renderer, box, fc); break;
    case UI_ICON_PERSON:        render_icon_person(ctx->renderer, box, fc); break;
    case UI_ICON_MAIL:          render_icon_mail(ctx->renderer, box, color); break;
    case UI_ICON_COPY:          render_icon_copy(ctx->renderer, box, color); break;
    case UI_ICON_CHECKBOX:      render_icon_checkbox(ctx->renderer, box, false, color); break;
    case UI_ICON_CHECKBOX_CHECKED: render_icon_checkbox(ctx->renderer, box, true, color); break;
    case UI_ICON_PENCIL:        render_icon_pencil(ctx->renderer, box, color); break;
    }
}

static void render_crop_band(SDL_Renderer *renderer, SDL_FRect box, float inner, bool is_to_edge, Clay_Color color) {
    SDL_Vertex verts[CROP_CIRCLE_SEGMENTS * 2];
    int indices[CROP_CIRCLE_SEGMENTS * 6];
    SDL_FColor fc = render_fcolor(color);
    float radius = box.w / 2.0f;
    SDL_FPoint center = {box.x + radius, box.y + radius};
    for (int i = 0; i < CROP_CIRCLE_SEGMENTS; i++) {
        float angle = 2.0f * SDL_PI_F * (float)i / (float)CROP_CIRCLE_SEGMENTS;
        float dx = SDL_cosf(angle);
        float dy = SDL_sinf(angle);
        float outer = is_to_edge ? radius / SDL_max(SDL_fabsf(dx), SDL_fabsf(dy)) : radius;
        verts[i * 2] = (SDL_Vertex){.position = {center.x + dx * inner, center.y + dy * inner}, .color = fc};
        verts[i * 2 + 1] = (SDL_Vertex){.position = {center.x + dx * outer, center.y + dy * outer}, .color = fc};
        int next = ((i + 1) % CROP_CIRCLE_SEGMENTS) * 2;
        const int quad[6] = {i * 2, i * 2 + 1, next + 1, i * 2, next + 1, next};
        SDL_memcpy(&indices[i * 6], quad, sizeof(quad));
    }
    SDL_RenderGeometry(renderer, NULL, verts, CROP_CIRCLE_SEGMENTS * 2, indices, CROP_CIRCLE_SEGMENTS * 6);
}

static void render_avatar_crop(const RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    if (custom->data.avatar_crop.texture == NULL) {
        return;
    }
    float ring = CROP_RING_PT * ctx->density;
    glyph_atlas_flush(ctx->atlas);
    SDL_RenderTexture(ctx->renderer, custom->data.avatar_crop.texture, &custom->data.avatar_crop.source, &box);
    render_crop_band(ctx->renderer, box, box.w / 2.0f, true, custom->data.avatar_crop.scrim);
    render_crop_band(ctx->renderer, box, box.w / 2.0f - ring, false, custom->data.avatar_crop.ring);
}

static SDL_FPoint render_ink_normal(const SDL_FPoint *pts, uint32_t count, uint32_t i) {
    SDL_FPoint from = pts[(i > 0) ? i - 1u : i];
    SDL_FPoint to = pts[(i + 1u < count) ? i + 1u : i];
    float dx = to.x - from.x;
    float dy = to.y - from.y;
    float len = SDL_sqrtf(dx * dx + dy * dy);
    return (len > 0.0f) ? (SDL_FPoint){-dy / len, dx / len} : (SDL_FPoint){0.0f, 1.0f};
}

static void render_ink_stroke(SDL_Renderer *renderer, SDL_FRect box, const UiInkStroke *stroke, float density) {
    uint32_t count = SDL_min(stroke->point_count, UI_INK_MAX_POINTS);
    if (count < 2u) {
        return;
    }
    SDL_FPoint px[UI_INK_MAX_POINTS];
    SDL_Vertex verts[UI_INK_MAX_POINTS * 2u];
    int indices[(UI_INK_MAX_POINTS - 1u) * 6u];
    SDL_FColor color = render_fcolor(stroke->color);
    float half = stroke->width * density * 0.5f;
    for (uint32_t i = 0; i < count; i++) {
        px[i] = (SDL_FPoint){box.x + stroke->points[i].x * box.w, box.y + stroke->points[i].y * box.h};
    }
    for (uint32_t i = 0; i < count; i++) {
        SDL_FPoint n = render_ink_normal(px, count, i);
        verts[i * 2u] = (SDL_Vertex){.position = {px[i].x + n.x * half, px[i].y + n.y * half}, .color = color};
        verts[i * 2u + 1u] = (SDL_Vertex){.position = {px[i].x - n.x * half, px[i].y - n.y * half}, .color = color};
    }
    for (uint32_t i = 0; i + 1u < count; i++) {
        int base = (int)(i * 2u);
        const int quad[6] = {base, base + 1, base + 3, base, base + 3, base + 2};
        SDL_memcpy(&indices[i * 6u], quad, sizeof(quad));
    }
    SDL_RenderGeometry(renderer, NULL, verts, (int)(count * 2u), indices, (int)((count - 1u) * 6u));
}

static void render_shared_screen(const RenderCtx *ctx, SDL_FRect box, const UiCustom *custom) {
    glyph_atlas_flush(ctx->atlas);
    SDL_RenderTexture(ctx->renderer, custom->data.shared_screen.texture, NULL, &box);
    for (uint32_t i = 0; i < custom->data.shared_screen.stroke_count; i++) {
        render_ink_stroke(ctx->renderer, box, &custom->data.shared_screen.strokes[i], ctx->density);
    }
}

static void render_custom(RenderCtx *ctx, const Clay_RenderCommand *cmd) {
    const UiCustom *custom = cmd->renderData.custom.customData;
    if (custom == NULL) {
        return;
    }
    SDL_FRect box = render_to_px(ctx, cmd->boundingBox);
    switch (custom->kind) {
    case UI_CUSTOM_INPUT_LINE:
        render_input_line(ctx, box, custom);
        break;
    case UI_CUSTOM_RICH_TEXT:
        if (custom->data.rich_text.layout != NULL) {
            render_rich_selection(ctx, custom->data.rich_text.layout, custom->data.rich_text.source,
                                  custom->data.rich_text.sel_start, custom->data.rich_text.sel_end, box.x, box.y);
            render_rich_layout(ctx, custom, custom->data.rich_text.layout, box.x, box.y,
                               custom->data.rich_text.font_id, custom->data.rich_text.color);
        }
        break;
    case UI_CUSTOM_GLYPH:
        render_glyph(ctx, box, custom);
        break;
    case UI_CUSTOM_ICON:
        render_icon(ctx, box, custom);
        break;
    case UI_CUSTOM_AVATAR_CROP:
        render_avatar_crop(ctx, box, custom);
        break;
    case UI_CUSTOM_SHARED_SCREEN:
        render_shared_screen(ctx, box, custom);
        break;
    }
}

bool ui_render(SDL_Renderer *renderer, UiText *text, Clay_RenderCommandArray commands,
               bool reduced_motion) {
    RenderCtx ctx = {
        .renderer = renderer,
        .text = text,
        .atlas = ui_text_atlas(text),
        .density = ui_text_density(text),
        .now_ms = SDL_GetTicks(),
        .reduced_motion = reduced_motion,
    };
    glyph_atlas_begin_frame(ctx.atlas);
    g_measure_text = text;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        if (render_should_skip(&ctx, cmd)) {
            continue;
        }
        switch (cmd->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE:     render_rectangle(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_BORDER:        render_border(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_TEXT:          render_text(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: render_scissor_start(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:   render_scissor_end(&ctx); break;
        case CLAY_RENDER_COMMAND_TYPE_CUSTOM:        render_custom(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_IMAGE:         render_image(&ctx, cmd); break;
        case CLAY_RENDER_COMMAND_TYPE_NONE:          break;
        }
    }
    glyph_atlas_flush(ctx.atlas);
    return ctx.needs_frame;
}

void ui_render_focus_ring(SDL_Renderer *renderer, UiText *text, Clay_BoundingBox box, Clay_Color color) {
    float d = ui_text_density(text);
    float inset = 2.0f * d;
    SDL_SetRenderDrawColor(renderer, (Uint8)color.r, (Uint8)color.g, (Uint8)color.b, 255);
    for (int i = 0; i < 2; i++) {
        float grow = inset - (float)i * d;
        SDL_FRect r = {box.x * d - grow, box.y * d - grow, box.width * d + 2.0f * grow, box.height * d + 2.0f * grow};
        SDL_RenderRect(renderer, &r);
    }
}
