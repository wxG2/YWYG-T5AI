#include "example_image.h"
#include "src/libs/lodepng/lodepng.h"

static bool png_dimensions(const uint8_t *data, size_t size, unsigned *width, unsigned *height)
{
    static const uint8_t header[] = {
        0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
    };
    if (data == NULL || size < 33 || memcmp(data, header, sizeof(header)) != 0 ||
        data[16] != 0 || data[17] != 0 || data[20] != 0 || data[21] != 0) {
        return false;
    }
    *width = ((unsigned)data[18] << 8) | data[19];
    *height = ((unsigned)data[22] << 8) | data[23];
    return *width != 0 && *height != 0;
}

bool example_image_png_size(const uint8_t *data, size_t size)
{
    unsigned width, height;
    return size <= EXAMPLE_PNG_MAX_BYTES && png_dimensions(data, size, &width, &height) &&
           width <= EXAMPLE_PNG_EDGE && height <= EXAMPLE_PNG_EDGE;
}

static lv_draw_buf_t *decode_png(const uint8_t *data, size_t size, size_t max_output)
{
    LodePNGState state;
    lodepng_state_init(&state);
    state.info_raw.colortype = LCT_RGBA;
    state.info_raw.bitdepth = 8;
    state.decoder.read_text_chunks = 0;
    state.decoder.max_icc_size = 8 * 1024;
    state.decoder.zlibsettings.max_output_size = max_output;
    unsigned char *output = NULL;
    unsigned width, height;
    /* TuyaOpen's LodePNG port returns a draw buffer, containing tightly packed RGBA. */
    unsigned error = lodepng_decode(&output, &width, &height, &state, data, size);
    lodepng_state_cleanup(&state);
    lv_draw_buf_t *buffer = (lv_draw_buf_t *)output;
    if (error || buffer == NULL) {
        if (buffer != NULL) {
            lv_draw_buf_destroy(buffer);
        }
        return NULL;
    }
    for (unsigned y = 0; y < height; ++y) {
        uint8_t *pixel = buffer->data + y * buffer->header.stride;
        for (unsigned x = 0; x < width; ++x, pixel += 4) {
            uint8_t red = pixel[0];
            pixel[0] = pixel[2];
            pixel[2] = red;
        }
    }
    return buffer;
}


lv_draw_buf_t *example_image_decode_png(const uint8_t *data, size_t size)
{
    if (!example_image_png_size(data, size)) {
        return NULL;
    }
    return decode_png(data, size, EXAMPLE_PNG_EDGE * (EXAMPLE_PNG_EDGE * 8 + 8));
}

lv_draw_buf_t *example_image_decode_sheet(const uint8_t *data, size_t size,
                                          unsigned width, unsigned height)
{
    unsigned png_width, png_height;
    if (!png_dimensions(data, size, &png_width, &png_height) ||
        png_width != width || png_height != height) {
        return NULL;
    }
    return decode_png(data, size, (size_t)height * ((size_t)width * 8 + 8));
}
