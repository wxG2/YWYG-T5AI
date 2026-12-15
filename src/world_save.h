#ifndef YWYG_WORLD_SAVE_H
#define YWYG_WORLD_SAVE_H

#include "tuya_cloud_types.h"
#include "character_id.h"
#include <stddef.h>
#include <stdint.h>

#define WORLD_COLS 15
#define WORLD_ROWS 10
#define WORLD_CELL_COUNT (WORLD_COLS * WORLD_ROWS)
#define WORLD_SPRITE_EDGE 32
#define WORLD_SPRITE_FRAME_COUNT 2
#define WORLD_ASSET_COUNT 16
#define WORLD_PORTRAIT_MAX_BYTES (36U * 1024U)

/* Little-endian BGRA, matching LVGL's ARGB8888 image data. */
typedef struct {
    uint8_t pixels[WORLD_SPRITE_EDGE * WORLD_SPRITE_EDGE * 4];
} WORLD_SPRITE_FRAME_T;

typedef struct {
    WORLD_SPRITE_FRAME_T frames[WORLD_SPRITE_FRAME_COUNT];
    bool animated; /* Static sprites use frame zero. */
} WORLD_SPRITE_T;

typedef struct {
    uint32_t sequence;
    uint8_t cells[WORLD_CELL_COUNT]; /* 0 = empty, otherwise sprite slot + 1 */
    uint16_t returned_slots; /* Unplaced character sprites retained for the material tray. */
    WORLD_SPRITE_T sprites[WORLD_ASSET_COUNT];
    char character_ids[WORLD_ASSET_COUNT][CHARACTER_ID_LEN + 1];
} WORLD_SAVE_T;

typedef enum {
    WORLD_PUT_OK,
    WORLD_PUT_INVALID,
    WORLD_PUT_ALREADY_PLACED,
    WORLD_PUT_FULL,
} WORLD_PUT_RESULT_E;

uint32_t world_save_used_slots(const WORLD_SAVE_T *world);
bool world_save_has_character(const WORLD_SAVE_T *world, uint32_t used, const char *id);
WORLD_PUT_RESULT_E world_save_put(WORLD_SAVE_T *world, unsigned cell, const WORLD_SPRITE_T *sprite,
                                  const char *character_id);
OPERATE_RET world_save_load(WORLD_SAVE_T *world);
OPERATE_RET world_save_write(WORLD_SAVE_T *world);
/* Returned PNG data is released with tal_kv_free. */
uint8_t *world_portrait_read(unsigned slot, const char *id, size_t *size);
OPERATE_RET world_portrait_write(unsigned slot, const char *id, const uint8_t *png, size_t size);
bool world_portrait_remove(unsigned slot);

#endif
