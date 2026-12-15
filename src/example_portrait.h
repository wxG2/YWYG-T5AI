#ifndef YWYG_EXAMPLE_PORTRAIT_H
#define YWYG_EXAMPLE_PORTRAIT_H

#include "lvgl.h"

#define CARD_PORTRAIT_EDGE 64

typedef struct EXAMPLE_PORTRAIT EXAMPLE_PORTRAIT_T;

EXAMPLE_PORTRAIT_T *example_portrait_decode(const uint8_t *png, size_t size);
void example_portrait_free(EXAMPLE_PORTRAIT_T *portrait);
bool example_portrait_animated(const EXAMPLE_PORTRAIT_T *portrait);
/* Display calls run under the LVGL lock. Delete the image before dropping the cache. */
bool example_portrait_show(lv_obj_t *image, EXAMPLE_PORTRAIT_T *portrait, unsigned frame);
void example_portrait_drop_cache(EXAMPLE_PORTRAIT_T *portrait);

#endif
