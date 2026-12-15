#include "character_ui_art.h"
#include "ywyg_character_ui_art.h"

/* Flash-resident LVGL images: BGRA palette followed by packed pixel indices.
 * The T5 SDK decodes indexed images a scanline at a time. */
#define ART_STRIDE(w, bpp) (((w) * (bpp) + 7) / 8)
#define ART_SIZE(w, h, bpp) ((4U << (bpp)) + ART_STRIDE(w, bpp) * (h))
#define ART(name, width, height) \
    enum { name##_bpp = sizeof(s_##name##_data) == ART_SIZE(width, height, 1) ? 1 : \
                        sizeof(s_##name##_data) == ART_SIZE(width, height, 2) ? 2 : 4 }; \
    _Static_assert(sizeof(s_##name##_data) == ART_SIZE(width, height, name##_bpp), \
                   "Wrong indexed asset size: " #name); \
    const lv_image_dsc_t character_ui_##name = { \
        .header = { \
            .magic = LV_IMAGE_HEADER_MAGIC, \
            .cf = name##_bpp == 1 ? LV_COLOR_FORMAT_I1 : name##_bpp == 2 ? LV_COLOR_FORMAT_I2 : LV_COLOR_FORMAT_I4, \
            .w = (width), .h = (height), .stride = ART_STRIDE(width, name##_bpp), \
        }, \
        .data_size = sizeof(s_##name##_data), .data = s_##name##_data, \
    }

ART(card_panel, 444, 284);
ART(card_start, 270, 48);
ART(card_back, 130, 48);
ART(chat_background, 480, 320);
ART(chat_back_arrow, 44, 44);
ART(chat_idle, 124, 48);
ART(chat_recording, 124, 48);
ART(chat_playing, 124, 48);
ART(chat_question, 306, 36);
ART(volume_icon, 16, 16);
ART(wave_0, 100, 52);
ART(wave_1, 100, 52);
ART(wave_2, 100, 52);
