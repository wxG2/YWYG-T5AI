#include "chat_font.h"
#include "src/misc/lv_text.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned check_glyphs(const char *text, lv_draw_buf_t *bitmap)
{
    unsigned count = 0;
    uint32_t offset = 0;
    uint32_t codepoint;
    while ((codepoint = _lv_text_encoded_next(text, &offset))) {
        if (codepoint == '\n') continue;
        lv_font_glyph_dsc_t glyph;
        if (!lv_font_get_glyph_dsc(&chat_font, &glyph, codepoint, 0) || glyph.is_placeholder ||
            glyph.resolved_font != &chat_font) {
            fprintf(stderr, "Missing chat glyph U+%04lX\n", (unsigned long)codepoint);
            exit(1);
        }
        if (glyph.box_w && glyph.box_h) {
            assert(glyph.box_w <= bitmap->header.w && glyph.box_h <= bitmap->header.h);
            assert(lv_font_get_glyph_bitmap(&glyph, codepoint, bitmap));
        }
        ++count;
    }
    return count;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    lv_init();
    lv_display_t *display = lv_display_create(480, 320);
    lv_draw_buf_t *bitmap = lv_draw_buf_create(32, 32, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    assert(display && bitmap);

    char sample[512];
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t size = fread(sample, 1, sizeof(sample) - 1, file);
    assert(size > 0 && feof(file));
    fclose(file);
    sample[size] = '\0';
    check_glyphs(sample, bitmap);

    char line[512];
    unsigned count = 0;
    file = fopen(argv[2], "rb");
    assert(file);
    while (fgets(line, sizeof(line), file)) {
        if (line[0] != '#') count += check_glyphs(line, bitmap);
    }
    assert(!ferror(file) && count == 8105);
    fclose(file);

    lv_obj_t *ime = lv_ime_pinyin_create(lv_screen_active());
    const lv_pinyin_dict_t *candidate = lv_ime_pinyin_get_dict(ime);
    assert(candidate && candidate->py_mb);
    for (; candidate->py_mb; ++candidate) check_glyphs(candidate->py_mb, bitmap);
    lv_draw_buf_destroy(bitmap);

    static const char ending[] = "尾行已到。";
    char reply[8192];
    size_t used = 0;
    while (used + size + sizeof(ending) <= sizeof(reply)) {
        memcpy(reply + used, sample, size);
        used += size;
    }
    memcpy(reply + used, ending, sizeof(ending));

    lv_obj_t *transcript = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(transcript);
    lv_obj_set_size(transcript, 312, 70);
    lv_obj_set_scroll_dir(transcript, LV_DIR_VER);
    lv_obj_t *label = lv_label_create(transcript);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_font(label, &chat_font, LV_PART_MAIN);
    lv_label_set_text(label, reply);
    lv_obj_update_layout(transcript);
    assert(lv_label_get_long_mode(label) == LV_LABEL_LONG_WRAP);
    assert(strcmp(lv_label_get_text(label), reply) == 0);
    assert(lv_obj_get_height(label) > lv_obj_get_height(transcript));
    lv_obj_scroll_to_y(transcript, LV_COORD_MAX, LV_ANIM_OFF);
    assert(lv_obj_get_scroll_y(transcript) > 0 && lv_obj_get_scroll_bottom(transcript) == 0);
    lv_obj_scroll_to_y(transcript, 0, LV_ANIM_OFF);
    assert(lv_obj_get_scroll_y(transcript) == 0);

    lv_deinit();
    puts("Chat font: fixed text, 8105 standard Hanzi, pinyin dictionary and long reply passed");
    return 0;
}
