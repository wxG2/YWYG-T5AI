#include "world_art.h"
#include "example_image.h"
#include "tal_log.h"
#include <string.h>

#include "ywyg_world_sheets.h"

/* The original fallback artwork uses half the display resolution. */
#define FALLBACK_SCALE 2
#define FALLBACK_TILE (WORLD_TILE_EDGE / FALLBACK_SCALE)

/* Each character is both an art instruction and the terrain rule for its cell. */
static const char s_farm[WORLD_ART_ROWS][WORLD_ART_COLS + 1] = {
    ".HHH.....T",
    ".HHHp.WW..",
    ".HHHp.WWW.",
    "..ppp.WWW.",
    ".FFFF..W..",
    "T.....p...",
    "...p.ppp.T",
    "..pppp....",
    "T........T",
};

char world_cell_terrain(unsigned cell)
{
    if (cell >= WORLD_CELL_COUNT) return '\0';
    unsigned x = cell % WORLD_COLS;
    unsigned y = cell / WORLD_COLS;
    if (x < WORLD_ART_OFFSET_COL || x >= WORLD_ART_OFFSET_COL + WORLD_ART_COLS ||
        y >= WORLD_ART_ROWS) return '.';
    return s_farm[y][x - WORLD_ART_OFFSET_COL];
}

bool world_cell_can_walk(unsigned cell)
{
    char tile = world_cell_terrain(cell);
    return tile == '.' || tile == 'p';
}

bool world_cell_can_place(unsigned cell)
{
    return world_cell_terrain(cell) == '.';
}

static uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)(((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x07e0) | ((rgb >> 3) & 0x001f));
}

static void box(uint16_t *pixels, int x, int y, int w, int h, uint32_t rgb)
{
    uint16_t color = rgb565(rgb);
    for (int j = y * FALLBACK_SCALE; j < (y + h) * FALLBACK_SCALE; ++j) {
        for (int i = x * FALLBACK_SCALE; i < (x + w) * FALLBACK_SCALE; ++i) {
            pixels[j * WORLD_FARM_WIDTH + i] = color;
        }
    }
}

static void copy_tile(uint16_t *pixels, const lv_draw_buf_t *sheet,
                      int col, int row, unsigned tile_col, unsigned tile_row)
{
    for (unsigned y = 0; y < WORLD_TILE_EDGE; ++y) {
        const uint8_t *src = sheet->data + (tile_row * WORLD_TILE_EDGE + y) * sheet->header.stride +
                             tile_col * WORLD_TILE_EDGE * 4;
        uint16_t *dst = pixels + (row * WORLD_TILE_EDGE + y) * WORLD_FARM_WIDTH +
                        col * WORLD_TILE_EDGE;
        for (unsigned x = 0; x < WORLD_TILE_EDGE; ++x, src += 4) {
            dst[x] = rgb565(((uint32_t)src[2] << 16) | ((uint32_t)src[1] << 8) | src[0]);
        }
    }
}

static bool terrain(int col, int row, char tile)
{
    return col >= 0 && col < WORLD_ART_COLS && row >= 0 && row < WORLD_ART_ROWS &&
           s_farm[row][col] == tile;
}

/* A center patch overlaps adjoining patches to make continuous paths and shorelines. */
static void patch(uint16_t *pixels, int col, int row, char tile, int margin, uint32_t rgb)
{
    int left = terrain(col - 1, row, tile) ? 0 : margin;
    int right = terrain(col + 1, row, tile) ? 0 : margin;
    int top = terrain(col, row - 1, tile) ? 0 : margin;
    int bottom = terrain(col, row + 1, tile) ? 0 : margin;
    box(pixels, col * FALLBACK_TILE + left, row * FALLBACK_TILE + top,
        FALLBACK_TILE - left - right, FALLBACK_TILE - top - bottom, rgb);
}

static void fallback_tree(uint16_t *pixels, int x, int y)
{
    box(pixels, x + 2, y + 13, 13, 2, 0x607F44);
    box(pixels, x + 6, y + 9, 4, 5, 0x654733);
    box(pixels, x + 7, y + 10, 1, 4, 0xAA7348);
    box(pixels, x + 2, y + 4, 12, 7, 0x2D5940);
    box(pixels, x + 4, y + 1, 8, 11, 0x2D5940);
    box(pixels, x + 3, y + 4, 9, 5, 0x3B794B);
    box(pixels, x + 5, y + 2, 5, 8, 0x549753);
    box(pixels, x + 5, y + 3, 3, 2, 0x81AF58);
    box(pixels, x + 10, y + 5, 2, 1, 0xBD694C);
    box(pixels, x + 5, y + 7, 1, 1, 0xF1A258);
}

static void fallback_cottage(uint16_t *p)
{
    box(p, 17, 40, 46, 7, 0x607D47);
    box(p, 21, 18, 38, 26, 0x573C32);
    box(p, 23, 24, 34, 17, 0xD4A36C);
    for (int y = 26; y < 41; y += 4) {
        box(p, 24, y, 32, 1, 0xB47D53);
    }
    box(p, 27, 27, 10, 9, 0x654633);
    box(p, 28, 28, 8, 7, 0x7FA8A1);
    box(p, 29, 29, 3, 2, 0xC7E0BD);
    box(p, 31, 28, 1, 7, 0xEEE0AF);
    box(p, 28, 31, 8, 1, 0xEEE0AF);
    box(p, 43, 28, 10, 15, 0x604437);
    box(p, 44, 30, 8, 13, 0x86563A);
    box(p, 50, 36, 1, 2, 0xF8CF75);
    box(p, 42, 43, 12, 2, 0x957458);
    box(p, 41, 45, 14, 2, 0xC8A57D);
    box(p, 48, 3, 6, 12, 0x714C46);
    box(p, 47, 3, 8, 2, 0xAE7764);
    for (int y = 8; y < 22; ++y) {
        int inset = (21 - y) / 2;
        uint32_t color = y == 21 ? 0x583832 : (y % 4 == 0 ? 0xAD5743 : 0xC87452);
        box(p, 18 + inset, y, 44 - inset * 2, 1, color);
        if (y % 4 == 2) {
            for (int x = 23 + inset; x < 59 - inset; x += 7) {
                box(p, x, y, 1, 2, 0xAA5845);
            }
        }
    }
    box(p, 24, 21, 32, 1, 0xF1A369);
    box(p, 18, 22, 44, 2, 0x603D36);
    box(p, 24, 38, 14, 2, 0x775039);
    box(p, 25, 37, 12, 1, 0x9B6946);
    box(p, 27, 36, 2, 1, 0xF0A76F);
    box(p, 33, 36, 2, 1, 0xF1C379);
}

static unsigned tile_seed(int col, int row)
{
    return (unsigned)(col * 37 + row * 61 + col * row * 13);
}

static void draw_grass(uint16_t *pixels, const lv_draw_buf_t *sheet)
{
    if (sheet == NULL) {
        box(pixels, 0, 0, WORLD_FARM_WIDTH / FALLBACK_SCALE,
            WORLD_FARM_HEIGHT / FALLBACK_SCALE, 0x91AA60);
    }

    for (int row = 0; row < WORLD_ART_ROWS; ++row) {
        for (int col = 0; col < WORLD_ART_COLS; ++col) {
            unsigned seed = tile_seed(col, row);
            if (sheet != NULL) {
                /* Keep the bright flowers and stones sparse. */
                static const uint8_t variants[] = {0, 0, 1, 0, 0, 2, 1, 0, 3, 0, 4, 5, 6, 7, 0, 1};
                unsigned variant = variants[seed % sizeof(variants)];
                copy_tile(pixels, sheet, col, row, variant, 0);
                continue;
            }
            int x = col * FALLBACK_TILE;
            int y = row * FALLBACK_TILE;
            box(pixels, x + 2 + seed % 11, y + 4 + seed % 9, 2, 1, 0x789951);
            box(pixels, x + 4 + seed % 7, y + 2 + seed % 5, 1, 2, 0xA9BC6B);
            if (terrain(col, row, '.') && seed % 5 == 0) {
                box(pixels, x + 8, y + 11, 1, 2, 0x568149);
                box(pixels, x + 7, y + 10, 3, 1, 0xF4DC97);
                box(pixels, x + 8, y + 9, 1, 1, 0xF7E6B2);
            }
        }
    }
}

static void draw_features(uint16_t *pixels, const lv_draw_buf_t *roads)
{
    for (int row = 0; row < WORLD_ART_ROWS; ++row) {
        for (int col = 0; col < WORLD_ART_COLS; ++col) {
            int x = col * FALLBACK_TILE;
            int y = row * FALLBACK_TILE;
            unsigned seed = tile_seed(col, row);
            switch (s_farm[row][col]) {
            case 'p':
                if (roads != NULL) {
                    /* The 4x4 sheet is indexed by N/E/S/W connection bits. */
                    unsigned mask = terrain(col, row - 1, 'p') |
                                    ((unsigned)terrain(col + 1, row, 'p') << 1) |
                                    ((unsigned)terrain(col, row + 1, 'p') << 2) |
                                    ((unsigned)terrain(col - 1, row, 'p') << 3);
                    copy_tile(pixels, roads, col, row, mask % 4, mask / 4);
                } else {
                    patch(pixels, col, row, 'p', 3, 0xB5925E);
                    patch(pixels, col, row, 'p', 4, 0xD1AC73);
                    box(pixels, x + 6 + seed % 4, y + 7, 2, 1, 0xBD9868);
                    box(pixels, x + 8, y + 10, 2, 1, 0xE4C487);
                }
                break;
            case 'W':
                patch(pixels, col, row, 'W', 1, 0x647947);
                patch(pixels, col, row, 'W', 2, 0xA7A472);
                patch(pixels, col, row, 'W', 3, 0x739D8E);
                patch(pixels, col, row, 'W', 4, 0x4A8883);
                box(pixels, x + 5 + seed % 5, y + 5 + seed % 6, 4, 1, 0x76AC9D);
                if (seed % 3 == 0) {
                    box(pixels, x + 9, y + 11, 4, 2, 0x426C48);
                    box(pixels, x + 9, y + 10, 3, 1, 0x82A953);
                    box(pixels, x + 11, y + 9, 1, 1, 0xF1BDAC);
                }
                break;
            default:
                break;
            }
        }
    }
}

typedef struct {
    unsigned x, y, width, height;
} ART_RECT_T;

static void blit_prop(uint16_t *pixels, const lv_draw_buf_t *sheet,
                      ART_RECT_T source, ART_RECT_T destination)
{
    for (unsigned y = 0; y < destination.height; ++y) {
        unsigned sy = source.y + (2 * y + 1) * source.height / (2 * destination.height);
        const uint8_t *row = sheet->data + sy * sheet->header.stride;
        uint16_t *out = pixels + (destination.y + y) * WORLD_FARM_WIDTH + destination.x;
        for (unsigned x = 0; x < destination.width; ++x) {
            unsigned sx = source.x + (2 * x + 1) * source.width / (2 * destination.width);
            const uint8_t *bgra = row + sx * 4;
            unsigned alpha = bgra[3];
            if (alpha == 255) {
                out[x] = rgb565(((uint32_t)bgra[2] << 16) | ((uint32_t)bgra[1] << 8) | bgra[0]);
            } else if (alpha != 0) {
                uint16_t background = out[x];
                unsigned red = ((background >> 11) * (255 - alpha) * 255 / 31 + bgra[2] * alpha) / 255;
                unsigned green = (((background >> 5) & 63) * (255 - alpha) * 255 / 63 +
                                  bgra[1] * alpha) / 255;
                unsigned blue = ((background & 31) * (255 - alpha) * 255 / 31 + bgra[0] * alpha) / 255;
                out[x] = rgb565((red << 16) | (green << 8) | blue);
            }
        }
    }
}

static void draw_cottage(uint16_t *pixels, const lv_draw_buf_t *house)
{
    if (house == NULL) {
        fallback_cottage(pixels);
        return;
    }

    blit_prop(pixels, house, (ART_RECT_T){0, 0, 96, 96}, (ART_RECT_T){32, 0, 96, 96}); // （32,0）是屏幕左上角坐标，96,96是图片宽高
    /* graphics/House.png Assemble the wall, window, doorway, step and shingles inside the 3x3 house footprint. */
    // blit_prop(pixels, house, (ART_RECT_T){384, 4, 52, 56}, (ART_RECT_T){42, 48, 76, 38});
    // blit_prop(pixels, house, (ART_RECT_T){64, 4, 64, 56}, (ART_RECT_T){48, 56, 24, 25});
    // blit_prop(pixels, house, (ART_RECT_T){76, 24, 40, 32}, (ART_RECT_T){89, 57, 21, 29});
    // blit_prop(pixels, house, (ART_RECT_T){12, 256, 40, 36}, (ART_RECT_T){87, 84, 25, 10});
    // blit_prop(pixels, house, (ART_RECT_T){236, 36, 104, 120}, (ART_RECT_T){36, 7, 88, 50});
}

static void draw_fences(uint16_t *pixels, const lv_draw_buf_t *fence)
{
    for (int row = 0; row < WORLD_ART_ROWS; ++row) {
        for (int col = 0; col < WORLD_ART_COLS; ++col) {
            if (!terrain(col, row, 'F')) {
                continue;
            }
            if (fence != NULL) {
                bool west = terrain(col - 1, row, 'F');
                bool east = terrain(col + 1, row, 'F');
                unsigned tile = west ? (east ? 2 : 3) : (east ? 1 : 0);
                blit_prop(pixels, fence, (ART_RECT_T){tile * 64, 0, 64, 64},
                          (ART_RECT_T){col * WORLD_TILE_EDGE, row * WORLD_TILE_EDGE, 32, 32});
            } else {
                int x = col * FALLBACK_TILE;
                int y = row * FALLBACK_TILE;
                box(pixels, x, y + 11, 16, 3, 0x758C4E);
                box(pixels, x, y + 5, 16, 3, 0x8E6042);
                box(pixels, x, y + 9, 16, 2, 0x9F7247);
                box(pixels, x, y + 5, 16, 1, 0xD0A36A);
                box(pixels, x + 3, y + 3, 3, 10, 0x634931);
                box(pixels, x + 3, y + 3, 2, 8, 0xC29257);
            }
        }
    }
}

static void draw_trees(uint16_t *pixels, const lv_draw_buf_t *tree)
{
    for (int row = 0; row < WORLD_ART_ROWS; ++row) {
        for (int col = 0; col < WORLD_ART_COLS; ++col) {
            if (!terrain(col, row, 'T')) {
                continue;
            }
            if (tree != NULL) {
                blit_prop(pixels, tree, (ART_RECT_T){0, 0, 96, 124},
                          (ART_RECT_T){col * WORLD_TILE_EDGE + 4, row * WORLD_TILE_EDGE + 1, 24, 30});
            } else {
                fallback_tree(pixels, col * FALLBACK_TILE, row * FALLBACK_TILE);
            }
        }
    }
}

static void sprite_box(WORLD_PLAYER_FRAME_T *sprite, int x, int y, int w, int h, uint32_t argb)
{
    for (int j = y * FALLBACK_SCALE; j < (y + h) * FALLBACK_SCALE; ++j) {
        for (int i = x * FALLBACK_SCALE; i < (x + w) * FALLBACK_SCALE; ++i) {
            uint8_t *p = &sprite->pixels[(j * WORLD_TILE_EDGE + i) * 4];
            p[0] = (uint8_t)argb;
            p[1] = (uint8_t)(argb >> 8);
            p[2] = (uint8_t)(argb >> 16);
            p[3] = (uint8_t)(argb >> 24);
        }
    }
}

static void draw_fallback_player(WORLD_DIRECTION_E direction, WORLD_PLAYER_FRAME_T *sprite)
{
    memset(sprite, 0, sizeof(*sprite));
    sprite_box(sprite, 3, 14, 10, 1, 0x68485C36);
    sprite_box(sprite, 5, 12, 2, 2, 0xFF503C36);
    sprite_box(sprite, 9, 12, 2, 2, 0xFF503C36);
    sprite_box(sprite, 4, 8, 8, 4, 0xFF2E5554);
    sprite_box(sprite, 5, 8, 6, 3, 0xFF467B76);
    sprite_box(sprite, 6, 8, 4, 2, 0xFFB76247);

    if (direction == WORLD_UP) {
        sprite_box(sprite, 4, 4, 8, 4, 0xFF704C39);
    } else {
        int face_x = direction == WORLD_LEFT ? 3 : 5;
        sprite_box(sprite, 4, 4, 8, 4, 0xFF784D38);
        sprite_box(sprite, face_x, 5, 6, 3, 0xFFF0BB84);
        if (direction != WORLD_RIGHT) {
            sprite_box(sprite, face_x + 1, 5, 1, 1, 0xFF49352F);
        }
        if (direction != WORLD_LEFT) {
            sprite_box(sprite, face_x + 4, 5, 1, 1, 0xFF49352F);
        }
    }
    sprite_box(sprite, 2, 3, 12, 1, 0xFFA36F3F);
    sprite_box(sprite, 3, 2, 10, 1, 0xFFF2C478);
    sprite_box(sprite, 5, 0, 6, 2, 0xFFD7AB59);
    sprite_box(sprite, 5, 1, 6, 1, 0xFFBA7E48);
    sprite_box(sprite, 6, 0, 4, 1, 0xFFF4D489);
}


static lv_draw_buf_t *load_sheet(const uint8_t *png, size_t size,
                                 unsigned width, unsigned height, const char *name)
{
    if (size == 1 && png[0] == 0) {
        return NULL; /* CMake emits this byte when the local file is absent. */
    }
    lv_draw_buf_t *sheet = example_image_decode_sheet(png, size, width, height);
    if (sheet == NULL) {
        PR_WARN("Could not decode World sheet: %s", name);
    }
    return sheet;
}

void world_art_load(uint16_t *farm, WORLD_PLAYER_FRAME_T player[WORLD_DIRECTION_COUNT])
{
    static const struct {
        const uint8_t *png;
        size_t length;
        unsigned width, height;
        const char *name;
        void (*draw)(uint16_t *, const lv_draw_buf_t *);
    } layers[] = {
        {s_grass_png, sizeof(s_grass_png), 256, 32, "grass", draw_grass},
        {s_road_png, sizeof(s_road_png), 128, 128, "road", draw_features},
        {s_house_png, sizeof(s_house_png), 96, 96, "house", draw_cottage},
        {s_fence_png, sizeof(s_fence_png), 256, 256, "fence", draw_fences},
        {s_tree_png, sizeof(s_tree_png), 96, 124, "tree", draw_trees},
    };

    /* Composite and release one sheet at a time. The display renders only the RGB565 farm. */
    for (unsigned i = 0; i < sizeof(layers) / sizeof(layers[0]); ++i) {
        lv_draw_buf_t *sheet = load_sheet(layers[i].png, layers[i].length, layers[i].width,
                                          layers[i].height, layers[i].name);
        layers[i].draw(farm, sheet);
        if (sheet != NULL) {
            lv_draw_buf_destroy(sheet);
        }
    }
    world_art_load_player(player);
}

void world_art_load_player(WORLD_PLAYER_FRAME_T player[WORLD_DIRECTION_COUNT])
{
    lv_draw_buf_t *players = load_sheet(s_player_png, sizeof(s_player_png), 128, 32, "player");
    if (players == NULL) {
        for (unsigned i = 0; i < WORLD_DIRECTION_COUNT; ++i) {
            draw_fallback_player((WORLD_DIRECTION_E)i, &player[i]);
        }
        return;
    }

    static const uint8_t frames[WORLD_DIRECTION_COUNT] = {
        [WORLD_UP] = 1, [WORLD_DOWN] = 0, [WORLD_LEFT] = 2, [WORLD_RIGHT] = 3,
    };
    for (unsigned i = 0; i < WORLD_DIRECTION_COUNT; ++i) {
        for (unsigned y = 0; y < WORLD_TILE_EDGE; ++y) {
            const uint8_t *src = players->data + y * players->header.stride +
                                 frames[i] * WORLD_TILE_EDGE * 4;
            memcpy(&player[i].pixels[y * WORLD_TILE_EDGE * 4], src, WORLD_TILE_EDGE * 4);
        }
    }
    lv_draw_buf_destroy(players);
}
