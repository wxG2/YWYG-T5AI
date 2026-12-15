#ifndef YWYG_WORLD_ART_H
#define YWYG_WORLD_ART_H

#include "world_save.h"
#include <stdbool.h>

#define WORLD_TILE_EDGE 32
#define WORLD_ART_COLS 10
#define WORLD_ART_ROWS 9
#define WORLD_ART_OFFSET_COL 2
#define WORLD_FARM_WIDTH (WORLD_ART_COLS * WORLD_TILE_EDGE)
#define WORLD_FARM_HEIGHT (WORLD_ART_ROWS * WORLD_TILE_EDGE)
#define WORLD_SPAWN_CELL (6 * WORLD_COLS + WORLD_ART_OFFSET_COL + 3)

typedef enum {
    WORLD_UP, WORLD_DOWN, WORLD_LEFT, WORLD_RIGHT,
    WORLD_DIRECTION_COUNT,
} WORLD_DIRECTION_E;

typedef struct {
    uint8_t pixels[WORLD_TILE_EDGE * WORLD_TILE_EDGE * 4];
} WORLD_PLAYER_FRAME_T;

char world_cell_terrain(unsigned cell);
bool world_cell_can_walk(unsigned cell);
bool world_cell_can_place(unsigned cell);
void world_art_load(uint16_t *farm, WORLD_PLAYER_FRAME_T player[WORLD_DIRECTION_COUNT]);

void world_art_load_player(WORLD_PLAYER_FRAME_T player[WORLD_DIRECTION_COUNT]);

#endif
