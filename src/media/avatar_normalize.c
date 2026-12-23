#include "media/avatar_normalize.h"

#include <png.h>
#include <stdbool.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/profile.h"

#define RGBA_BYTES 4u

static const uint8_t PNG_SIGNATURE[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

typedef struct {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
} RgbaImage;

typedef struct {
    const RgbaImage *image;
    uint32_t left;
    uint32_t top;
    uint32_t side;
} SquareView;

typedef struct {
    uint32_t start;
    uint32_t end;
} PixelSpan;

static ErrCode avatar_check_source(ByteSlice source) {
    if (source.ptr == NULL || source.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (source.len > AVATAR_MAX_SOURCE_BYTES) {
        return ERR_TOO_LARGE;
    }
    bool is_png = source.len > sizeof(PNG_SIGNATURE) &&
                  memcmp(source.ptr, PNG_SIGNATURE, sizeof(PNG_SIGNATURE)) == 0;
    return is_png ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
}

static ErrCode avatar_read_pixels(png_image *png, RgbaImage *out) {
    if (png->width == 0 || png->height == 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    if (png->width > AVATAR_MAX_SOURCE_SIDE || png->height > AVATAR_MAX_SOURCE_SIDE) {
        return ERR_TOO_LARGE;
    }
    png->format = PNG_FORMAT_RGBA;
    uint8_t *pixels = bigbuf_alloc((size_t)png->width * (size_t)png->height * RGBA_BYTES);
    if (pixels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (png_image_finish_read(png, NULL, pixels, 0, NULL) == 0) {
        bigbuf_free(pixels);
        return ERR_UNSUPPORTED_FORMAT;
    }
    *out = (RgbaImage){.pixels = pixels, .width = png->width, .height = png->height};
    return ERR_OK;
}

static ErrCode avatar_decode(ByteSlice source, RgbaImage *out) {
    ErrCode err = avatar_check_source(source);
    if (err != ERR_OK) {
        return err;
    }
    png_image png = {0};
    png.version = PNG_IMAGE_VERSION;
    err = ERR_UNSUPPORTED_FORMAT;
    if (png_image_begin_read_from_memory(&png, source.ptr, source.len) != 0) {
        err = avatar_read_pixels(&png, out);
    }
    png_image_free(&png);
    return err;
}

static SquareView avatar_center_square(const RgbaImage *image) {
    uint32_t side = (image->width < image->height) ? image->width : image->height;
    return (SquareView){
        .image = image,
        .left = (image->width - side) / 2u,
        .top = (image->height - side) / 2u,
        .side = side,
    };
}

static PixelSpan avatar_source_span(uint32_t out_index, uint32_t out_px, uint32_t side) {
    PixelSpan span = {.start = out_index * side / out_px, .end = (out_index + 1u) * side / out_px};
    if (span.end <= span.start) {
        span.end = span.start + 1u;
    }
    return span;
}

static void avatar_average(const SquareView *view, PixelSpan cols, PixelSpan rows, uint8_t out[RGBA_BYTES]) {
    uint64_t color[3] = {0};
    uint64_t alpha = 0;
    for (uint32_t y = rows.start; y < rows.end; y++) {
        size_t row = (size_t)(view->top + y) * view->image->width;
        for (uint32_t x = cols.start; x < cols.end; x++) {
            const uint8_t *px = &view->image->pixels[(row + view->left + x) * RGBA_BYTES];
            for (size_t c = 0; c < 3u; c++) {
                color[c] += (uint64_t)px[c] * px[3];
            }
            alpha += px[3];
        }
    }
    uint64_t count = (uint64_t)(cols.end - cols.start) * (rows.end - rows.start);
    uint64_t weight = (alpha > 0) ? alpha : 1u;
    for (size_t c = 0; c < 3u; c++) {
        out[c] = (uint8_t)((color[c] + weight / 2u) / weight);
    }
    out[3] = (uint8_t)((alpha + count / 2u) / count);
}

static ErrCode avatar_encode(const uint8_t *pixels, uint32_t px, uint8_t **out_bytes, size_t *out_len) {
    uint8_t *bytes = bigbuf_alloc(AVATAR_MAX_BYTES);
    if (bytes == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    png_image png = {0};
    png.version = PNG_IMAGE_VERSION;
    png.width = px;
    png.height = px;
    png.format = PNG_FORMAT_RGBA;
    png_alloc_size_t len = AVATAR_MAX_BYTES;
    if (png_image_write_to_memory(&png, bytes, &len, 0, pixels, 0, NULL) == 0) {
        png_image_free(&png);
        bigbuf_free(bytes);
        return ERR_TOO_LARGE;
    }
    *out_bytes = bytes;
    *out_len = len;
    return ERR_OK;
}

static ErrCode avatar_rendition(const SquareView *view, uint32_t px, uint8_t **out_bytes, size_t *out_len) {
    uint8_t *pixels = bigbuf_alloc((size_t)px * (size_t)px * RGBA_BYTES);
    if (pixels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (uint32_t y = 0; y < px; y++) {
        PixelSpan rows = avatar_source_span(y, px, view->side);
        for (uint32_t x = 0; x < px; x++) {
            size_t offset = ((size_t)y * px + x) * RGBA_BYTES;
            avatar_average(view, avatar_source_span(x, px, view->side), rows, &pixels[offset]);
        }
    }
    ErrCode err = avatar_encode(pixels, px, out_bytes, out_len);
    bigbuf_free(pixels);
    return err;
}

ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out) {
    if (out == NULL) {
        return ERR_INVALID_ARG;
    }
    *out = (AvatarRenditions){0};
    RgbaImage image = {0};
    ErrCode err = avatar_decode(source, &image);
    if (err != ERR_OK) {
        return err;
    }
    SquareView square = avatar_center_square(&image);
    err = avatar_rendition(&square, AVATAR_LARGE_PX, &out->large, &out->large_len);
    if (err == ERR_OK) {
        err = avatar_rendition(&square, AVATAR_SMALL_PX, &out->small, &out->small_len);
    }
    bigbuf_free(image.pixels);
    if (err != ERR_OK) {
        media_avatar_renditions_free(out);
    }
    return err;
}

void media_avatar_renditions_free(AvatarRenditions *renditions) {
    if (renditions == NULL) {
        return;
    }
    bigbuf_free(renditions->large);
    bigbuf_free(renditions->small);
    *renditions = (AvatarRenditions){0};
}
