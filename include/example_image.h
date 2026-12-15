#ifndef YWYG_EXAMPLE_IMAGE_H
#define YWYG_EXAMPLE_IMAGE_H

#include "lvgl.h"

#define EXAMPLE_PNG_EDGE 64
#define EXAMPLE_PNG_MAX_BYTES (24 * 1024)

/* Only small device-ready PNGs enter the album. Decoding returns an LVGL draw buffer. */
bool example_image_png_size(const uint8_t *data, size_t size);
lv_draw_buf_t *example_image_decode_png(const uint8_t *data, size_t size);

/* Embedded sheets have a known layout and a separate bound from album uploads. */
lv_draw_buf_t *example_image_decode_sheet(const uint8_t *data, size_t size,
                                          unsigned width, unsigned height);

#endif
