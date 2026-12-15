/* Compare the portrait paths with the SDK software renderer, without display I/O. */
#include "example_image.h"
#include "example_portrait.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DISPLAY_WIDTH 480
#define DISPLAY_HEIGHT 320
#define PIXELS (DISPLAY_WIDTH * DISPLAY_HEIGHT)
#define FRAME_BYTES (PIXELS * sizeof(uint16_t))
#define ITERATIONS 400

typedef union {
    max_align_t alignment;
    size_t size;
} ALLOCATION;

static size_t heap_bytes, heap_peak, largest_allocation;
static uint16_t display_buffer[PIXELS];
static uint16_t reference_frames[2][PIXELS];
static unsigned flushes;

static void note_allocation(ALLOCATION *allocation, size_t size)
{
    allocation->size = size;
    heap_bytes += size;
    if (heap_bytes > heap_peak) heap_peak = heap_bytes;
    if (size > largest_allocation) largest_allocation = size;
}

void *bench_malloc(size_t size)
{
    ALLOCATION *allocation = malloc(sizeof(*allocation) + size);
    if (!allocation) return NULL;
    note_allocation(allocation, size);
    return allocation + 1;
}

void bench_free(void *data)
{
    if (!data) return;
    ALLOCATION *allocation = (ALLOCATION *)data - 1;
    heap_bytes -= allocation->size;
    free(allocation);
}

void *bench_realloc(void *data, size_t size)
{
    if (!data) return bench_malloc(size);
    ALLOCATION *original = (ALLOCATION *)data - 1;
    size_t previous = original->size;
    ALLOCATION *resized = realloc(original, sizeof(*resized) + size);
    if (!resized) return NULL;
    heap_bytes -= previous;
    note_allocation(resized, size);
    return resized + 1;
}

void *bench_calloc(size_t count, size_t size)
{
    void *data = bench_malloc(count * size);
    if (data) memset(data, 0, count * size);
    return data;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(lv_area_get_width(area) == DISPLAY_WIDTH && lv_area_get_height(area) == DISPLAY_HEIGHT);
    assert(pixels == (uint8_t *)display_buffer);
    ++flushes;
    lv_display_flush_ready(display);
}

static double microseconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000.0 + now.tv_nsec / 1000.0;
}

static void draw_frame(lv_display_t *display, lv_obj_t *image)
{
    unsigned before = flushes;
    lv_obj_invalidate(image);
    lv_refr_now(display);
    assert(flushes == before + 1);
}

static void measure(lv_display_t *display, const uint8_t *png, size_t size, unsigned frames,
                    bool indexed, bool clip)
{
    lv_obj_t *panel = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, 9, 9);
    lv_obj_set_size(panel, clip ? 104 : 134, clip ? 96 : 134);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *image = lv_image_create(panel);
    lv_obj_set_pos(image, clip ? -3 : 2, clip ? -5 : 3);
    lv_image_set_pivot(image, 0, 0);
    lv_image_set_antialias(image, false);
    lv_refr_now(display);

    size_t start = heap_bytes;
    heap_peak = start;
    largest_allocation = 0;
    EXAMPLE_PORTRAIT_T *portrait = NULL;
    lv_draw_buf_t *rgba = NULL;
    lv_image_dsc_t sources[2];
    if (indexed) {
        portrait = example_portrait_decode(png, size);
        assert(portrait && example_portrait_animated(portrait) == (frames == 2));
        if (png[25] == 3) {
            assert(largest_allocation < CARD_PORTRAIT_EDGE * CARD_PORTRAIT_EDGE * frames * 4);
        }
    } else {
        rgba = example_image_decode_sheet(png, size, CARD_PORTRAIT_EDGE, CARD_PORTRAIT_EDGE * frames);
        assert(rgba);
        for (unsigned i = 0; i < frames; ++i) {
            sources[i] = (lv_image_dsc_t){
                .header = {.magic = LV_IMAGE_HEADER_MAGIC, .w = CARD_PORTRAIT_EDGE,
                           .h = CARD_PORTRAIT_EDGE, .cf = LV_COLOR_FORMAT_ARGB8888,
                           .stride = rgba->header.stride},
                .data_size = rgba->header.stride * CARD_PORTRAIT_EDGE,
                .data = rgba->data + i * rgba->header.stride * CARD_PORTRAIT_EDGE,
            };
        }
        lv_image_set_scale(image, 2 * LV_SCALE_NONE);
    }
    size_t retained = heap_bytes - start;
    double elapsed = 0;
    unsigned iterations = clip ? frames : ITERATIONS;
    for (unsigned i = 0; i < iterations; ++i) {
        unsigned frame = i % frames;
        if (indexed) {
            assert(example_portrait_show(image, portrait, frame));
        } else {
            lv_image_set_src(image, &sources[frame]);
        }
        double before = microseconds();
        draw_frame(display, image);
        elapsed += microseconds() - before;
        if (i < frames) {
            if (indexed) {
                assert(memcmp(reference_frames[frame], display_buffer, FRAME_BYTES) == 0);
            } else {
                memcpy(reference_frames[frame], display_buffer, FRAME_BYTES);
            }
        }
    }

    if (!clip) {
        printf("%s: retained=%zu B peak=%zu B draw=%.1f us/frame\n", indexed ? "new" : "RGBA",
               retained, heap_peak - start, elapsed / iterations);
    }
    lv_obj_delete(panel);
    if (indexed) {
        example_portrait_drop_cache(portrait);
        example_portrait_free(portrait);
    } else {
        for (unsigned i = 0; i < frames; ++i) lv_image_cache_drop(&sources[i]);
        lv_draw_buf_destroy(rgba);
    }
}

int main(int argc, char **argv)
{
    assert(argc > 1);
    lv_init();
    lv_display_t *display = lv_display_create(DISPLAY_WIDTH, DISPLAY_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, display_buffer, NULL, FRAME_BYTES, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0xf1deaa), 0);
    lv_refr_now(display);

    for (int file = 1; file < argc; ++file) {
        uint8_t png[36 * 1024];
        FILE *source = fopen(argv[file], "rb");
        assert(source);
        size_t size = fread(png, 1, sizeof(png), source);
        assert(feof(source) && size >= 33);
        fclose(source);
        unsigned frames = png[23] / CARD_PORTRAIT_EDGE;
        assert(frames == 1 || frames == 2);
        printf("%s, %u frame(s)\n", argv[file], frames);
        measure(display, png, size, frames, false, false);
        measure(display, png, size, frames, true, false);
        measure(display, png, size, frames, false, true);
        measure(display, png, size, frames, true, true);
        /* A bad PLTE or IDAT CRC must not reach the renderer. */
        png[37] ^= 1;
        assert(!example_portrait_decode(png, size));
    }
    lv_display_delete(display);
    lv_deinit();
}
