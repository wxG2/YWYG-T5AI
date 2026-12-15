#include "example_portrait.h"
#include "example_image.h"
#include "src/libs/lodepng/lodepng.h"

#define PORTRAIT_MAX_FRAMES 2
#define PORTRAIT_SCALE 2
#define PORTRAIT_DRAW_EDGE (CARD_PORTRAIT_EDGE * PORTRAIT_SCALE)
#define PORTRAIT_INDEXED_FLAG LV_IMAGE_FLAGS_USER1

typedef struct {
    lv_image_dsc_t image;
    const lv_color32_t *palette;
} PORTRAIT_FRAME_T;

struct EXAMPLE_PORTRAIT {
    PORTRAIT_FRAME_T frames[PORTRAIT_MAX_FRAMES];
    lv_draw_buf_t *rgba;
    uint8_t *indices;
    unsigned count;
    lv_color32_t palette[];
};

/* Reuse LodePNG's validated headers, palette and inflate. Its LVGL port allocates
 * a full ARGB8888 draw buffer even for palette PNGs, so only unpack index rows here. */
static uint8_t *inflate_indices(const uint8_t *png, size_t size, LodePNGState *state, size_t expected)
{
    const uint8_t *idat = NULL;
    uint8_t *joined = NULL;
    uint8_t *rows = NULL;
    size_t length = 0;
    bool transparent = false;
    bool idat_closed = false;
    bool finished = false;
    for (size_t offset = 33; size - offset >= 12;) {
        const uint8_t *chunk = png + offset;
        size_t bytes = lodepng_chunk_length(chunk);
        if (bytes > size - offset - 12 || lodepng_chunk_check_crc(chunk)) break;
        if (lodepng_chunk_type_equals(chunk, "IDAT")) {
            if (idat_closed || !state->info_png.color.palettesize) break;
            const uint8_t *data = lodepng_chunk_data_const(chunk);
            if (!idat) {
                idat = data;
            } else {
                if (!joined) {
                    joined = lv_malloc(size);
                    if (!joined) break;
                    memcpy(joined, idat, length);
                    idat = joined;
                }
                memcpy(joined + length, data, bytes);
            }
            length += bytes;
        } else if (lodepng_chunk_type_equals(chunk, "PLTE")) {
            if (idat || state->info_png.color.palettesize ||
                lodepng_inspect_chunk(state, offset, png, size) ||
                state->info_png.color.palettesize > (1U << state->info_png.color.bitdepth)) break;
        } else if (lodepng_chunk_type_equals(chunk, "tRNS")) {
            if (idat || transparent || !state->info_png.color.palettesize ||
                lodepng_inspect_chunk(state, offset, png, size)) break;
            transparent = true;
        } else if (lodepng_chunk_type_equals(chunk, "IEND")) {
            finished = bytes == 0 && length != 0;
            break;
        } else if (!lodepng_chunk_ancillary(chunk)) {
            break;
        } else if (idat) {
            idat_closed = true;
        }
        offset += bytes + 12;
    }

    if (finished) {
        size_t expanded = 0;
        state->decoder.zlibsettings.max_output_size = expected;
        if (lodepng_zlib_decompress(&rows, &expanded, idat, length, &state->decoder.zlibsettings) ||
            expanded != expected) {
            lv_free(rows);
            rows = NULL;
        }
    }
    lv_free(joined);
    return rows;
}

static unsigned paeth(unsigned left, unsigned above, unsigned upper_left)
{
    int delta_left = (int)above - (int)upper_left;
    int delta_above = (int)left - (int)upper_left;
    int a = LV_ABS(delta_left), b = LV_ABS(delta_above), c = LV_ABS(delta_left + delta_above);
    if (a <= b && a <= c) return left;
    return b <= c ? above : upper_left;
}

static bool unfilter_indices(uint8_t *rows, unsigned height, unsigned stride)
{
    for (unsigned y = 0; y < height; ++y) {
        uint8_t *row = rows + y * stride + 1;
        const uint8_t *previous = y ? row - stride : NULL;
        unsigned filter = row[-1];
        if (filter > 4) return false;
        if (!filter) continue;
        for (unsigned x = 0; x < stride - 1; ++x) {
            unsigned left = x ? row[x - 1] : 0;
            unsigned above = previous ? previous[x] : 0;
            unsigned upper_left = x && previous ? previous[x - 1] : 0;
            switch (filter) {
            case 1: row[x] += left; break;
            case 2: row[x] += above; break;
            case 3: row[x] += (left + above) / 2; break;
            case 4: row[x] += paeth(left, above, upper_left); break;
            }
        }
    }
    return true;
}

static EXAMPLE_PORTRAIT_T *decode_indexed(const uint8_t *png, size_t size, LodePNGState *state,
                                          unsigned height)
{
    LodePNGColorMode *color = &state->info_png.color;
    unsigned depth = color->bitdepth;
    unsigned stride = 1 + CARD_PORTRAIT_EDGE * depth / 8;
    uint8_t *rows = inflate_indices(png, size, state, stride * height);
    if (!rows) return NULL;
    EXAMPLE_PORTRAIT_T *portrait = NULL;
    uint8_t *indices = rows;
    if (!unfilter_indices(rows, height, stride)) goto fail;
    if (depth != 8) {
        indices = lv_malloc(CARD_PORTRAIT_EDGE * height);
        if (!indices) goto fail;
    }
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *row = rows + y * stride + 1;
        for (unsigned x = 0; x < CARD_PORTRAIT_EDGE; ++x) {
            unsigned bit = x * depth;
            uint8_t index = (row[bit / 8] >> (8 - depth - bit % 8)) & ((1U << depth) - 1U);
            if (index >= color->palettesize) goto fail;
            indices[y * CARD_PORTRAIT_EDGE + x] = index;
        }
    }
    portrait = lv_malloc_zeroed(sizeof(*portrait) + color->palettesize * sizeof(*portrait->palette));
    if (!portrait) goto fail;
    if (indices != rows) {
        lv_free(rows);
    } else {
        uint8_t *compact = lv_realloc(indices, CARD_PORTRAIT_EDGE * height);
        if (compact) indices = compact;
    }
    portrait->indices = indices;
    for (size_t i = 0; i < color->palettesize; ++i) {
        const uint8_t *rgba = color->palette + 4 * i;
        portrait->palette[i] = (lv_color32_t){.red = rgba[0], .green = rgba[1], .blue = rgba[2], .alpha = rgba[3]};
    }
    return portrait;

fail:
    if (indices != rows) lv_free(indices);
    lv_free(rows);
    return NULL;
}

/* Older cached PNGs can be truecolor even when all pixels fit an exact palette. */
static EXAMPLE_PORTRAIT_T *index_legacy(lv_draw_buf_t *rgba, unsigned height)
{
    EXAMPLE_PORTRAIT_T *portrait = lv_malloc_zeroed(sizeof(*portrait) + 256 * sizeof(*portrait->palette));
    if (!portrait) return NULL;
    uint8_t *indices = lv_malloc(CARD_PORTRAIT_EDGE * height);
    if (!indices) goto fail;

    unsigned colors = 0;
    for (unsigned y = 0; y < height; ++y) {
        const lv_color32_t *row = (const lv_color32_t *)(rgba->data + y * rgba->header.stride);
        for (unsigned x = 0; x < CARD_PORTRAIT_EDGE; ++x) {
            unsigned color = 0;
            while (color < colors && !lv_color32_eq(row[x], portrait->palette[color])) ++color;
            if (color == colors) {
                if (colors == 256) goto fail;
                portrait->palette[colors++] = row[x];
            }
            indices[y * CARD_PORTRAIT_EDGE + x] = color;
        }
    }
    EXAMPLE_PORTRAIT_T *compact = lv_realloc(portrait, sizeof(*portrait) + colors * sizeof(*portrait->palette));
    if (compact) portrait = compact;
    portrait->indices = indices;
    return portrait;

fail:
    lv_free(indices);
    lv_free(portrait);
    return NULL;
}

EXAMPLE_PORTRAIT_T *example_portrait_decode(const uint8_t *png, size_t size)
{
    if (!png) return NULL;
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned width, height;
    unsigned error = lodepng_inspect(&width, &height, &state, png, size);
    if (error || width != CARD_PORTRAIT_EDGE ||
        (height != CARD_PORTRAIT_EDGE && height != PORTRAIT_MAX_FRAMES * CARD_PORTRAIT_EDGE)) {
        lodepng_state_cleanup(&state);
        return NULL;
    }

    bool indexed = state.info_png.color.colortype == LCT_PALETTE && !state.info_png.interlace_method;
    EXAMPLE_PORTRAIT_T *portrait = indexed ? decode_indexed(png, size, &state, height) : NULL;
    lodepng_state_cleanup(&state);
    if (!indexed) {
        lv_draw_buf_t *rgba = example_image_decode_sheet(png, size, width, height);
        if (!rgba) return NULL;
        portrait = index_legacy(rgba, height);
        if (portrait) {
            lv_draw_buf_destroy(rgba);
            indexed = true;
        } else {
            portrait = lv_malloc_zeroed(sizeof(*portrait));
            if (!portrait) {
                lv_draw_buf_destroy(rgba);
                return NULL;
            }
            portrait->rgba = rgba;
        }
    }
    if (!portrait) return NULL;

    portrait->count = height / CARD_PORTRAIT_EDGE;
    unsigned stride = indexed ? CARD_PORTRAIT_EDGE : portrait->rgba->header.stride;
    const uint8_t *data = indexed ? portrait->indices : portrait->rgba->data;
    for (unsigned i = 0; i < portrait->count; ++i) {
        PORTRAIT_FRAME_T *frame = &portrait->frames[i];
        frame->image = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_ARGB8888,
                .flags = indexed ? PORTRAIT_INDEXED_FLAG : 0,
                .w = indexed ? PORTRAIT_DRAW_EDGE : CARD_PORTRAIT_EDGE,
                .h = indexed ? PORTRAIT_DRAW_EDGE : CARD_PORTRAIT_EDGE,
                .stride = indexed ? PORTRAIT_DRAW_EDGE * 4 : stride,
            },
            .data = data + i * CARD_PORTRAIT_EDGE * stride,
            .data_size = CARD_PORTRAIT_EDGE * stride,
        };
        if (indexed) frame->palette = portrait->palette;
    }
    return portrait;
}

static lv_result_t indexed_info(lv_image_decoder_t *decoder, const void *src, lv_image_header_t *header)
{
    (void)decoder;
    if (lv_image_src_get_type(src) != LV_IMAGE_SRC_VARIABLE) return LV_RESULT_INVALID;
    const lv_image_dsc_t *image = src;
    if (!(image->header.flags & PORTRAIT_INDEXED_FLAG)) return LV_RESULT_INVALID;
    *header = image->header;
    return LV_RESULT_OK;
}

static lv_result_t indexed_open(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc)
{
    (void)decoder;
    (void)dsc;
    return LV_RESULT_OK;
}

static lv_result_t indexed_row(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc,
                               const lv_area_t *area, lv_area_t *decoded)
{
    (void)decoder;
    int32_t y = decoded->y1 == LV_COORD_MIN ? area->y1 : decoded->y1 + 1;
    if (y > area->y2 || y < 0 || y >= PORTRAIT_DRAW_EDGE || area->x1 < 0 ||
        area->x2 >= PORTRAIT_DRAW_EDGE || area->x1 > area->x2) return LV_RESULT_INVALID;

    if (decoded->y1 == LV_COORD_MIN) {
        if (dsc->user_data) lv_draw_buf_destroy(dsc->user_data);
        dsc->user_data = lv_draw_buf_create(lv_area_get_width(area), 1, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
        dsc->decoded = dsc->user_data;
        if (!dsc->decoded) return LV_RESULT_INVALID;
    }
    const PORTRAIT_FRAME_T *frame = dsc->src;
    /* Match the old LVGL transform's nearest sample origin and transparent
     * terminal row/column without materializing any of the scaled image. */
    lv_color32_t *pixels = (lv_color32_t *)dsc->decoded->data;
    if (y == PORTRAIT_DRAW_EDGE - 1) {
        memset(pixels, 0, lv_area_get_width(area) * sizeof(*pixels));
    } else {
        const uint8_t *indices = frame->image.data + ((y + 1) / PORTRAIT_SCALE) * CARD_PORTRAIT_EDGE;
        int32_t last_sample = LV_MIN(area->x2, PORTRAIT_DRAW_EDGE - 2);
        for (int32_t x = area->x1; x <= last_sample; ++x) {
            lv_color32_t color = frame->palette[indices[(x + 1) / PORTRAIT_SCALE]];
            if (x == PORTRAIT_DRAW_EDGE - 2 || y == PORTRAIT_DRAW_EDGE - 2) {
                color.alpha = (color.alpha * 127U) >> 7;
            }
            *pixels++ = color;
        }
        if (last_sample < area->x2) *pixels = (lv_color32_t){0};
    }
    *decoded = (lv_area_t){.x1 = area->x1, .y1 = y, .x2 = area->x2, .y2 = y};
    return LV_RESULT_OK;
}

static void indexed_close(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc)
{
    (void)decoder;
    if (dsc->user_data) lv_draw_buf_destroy(dsc->user_data);
}

bool example_portrait_show(lv_obj_t *image, EXAMPLE_PORTRAIT_T *portrait, unsigned frame)
{
    static bool registered;
    if (portrait->indices && !registered) {
        lv_image_decoder_t *decoder = lv_image_decoder_create();
        if (!decoder) return false;
        lv_image_decoder_set_info_cb(decoder, indexed_info);
        lv_image_decoder_set_open_cb(decoder, indexed_open);
        lv_image_decoder_set_get_area_cb(decoder, indexed_row);
        lv_image_decoder_set_close_cb(decoder, indexed_close);
        registered = true;
    }
    lv_image_set_scale(image, portrait->indices ? LV_SCALE_NONE : PORTRAIT_SCALE * LV_SCALE_NONE);
    lv_image_set_src(image, &portrait->frames[portrait->count > 1 ? frame % portrait->count : 0].image);
    return true;
}

bool example_portrait_animated(const EXAMPLE_PORTRAIT_T *portrait)
{
    return portrait && portrait->count > 1;
}

void example_portrait_drop_cache(EXAMPLE_PORTRAIT_T *portrait)
{
    if (!portrait) return;
    for (unsigned i = 0; i < portrait->count; ++i) lv_image_cache_drop(&portrait->frames[i].image);
}

void example_portrait_free(EXAMPLE_PORTRAIT_T *portrait)
{
    if (!portrait) return;
    if (portrait->rgba) lv_draw_buf_destroy(portrait->rgba);
    lv_free(portrait->indices);
    lv_free(portrait);
}
