#include "world_save.h"
#include "world_art.h"
#include "crc32i.h"
#include "tal_kv.h"
#include "tal_log.h"
#include "tal_memory.h"
#include "src/libs/lodepng/lodepng.h"
#include <stddef.h>
#include <stdio.h>

#define WORLD_SAVE_MAGIC_V1 0x31574C44U
#define WORLD_SAVE_MAGIC_V2 0x32574C44U
#define WORLD_SAVE_MAGIC_V3 0x33574C44U
#define WORLD_SAVE_MAGIC_V4 0x34574C44U
#define WORLD_SAVE_MAGIC_V5 0x35574C44U
#define WORLD_SAVE_MAGIC_V6 0x36574C44U
#define LEGACY_COLS 10
#define LEGACY_ROWS 9
#define LEGACY_EDGE 16
#define WORLD_ASSET_MASK ((1U << WORLD_ASSET_COUNT) - 1U)
#define FRAME_PIXELS (WORLD_SPRITE_EDGE * WORLD_SPRITE_EDGE)
#define PALETTE_COLORS 16
#define PIXEL_BYTES 4
#define PALETTE_BYTES (PALETTE_COLORS * PIXEL_BYTES)
#define INDEXED_FRAME_BYTES (PALETTE_BYTES + FRAME_PIXELS / 2)
#define WORLD_V5_ZLIB 1

_Static_assert(WORLD_ASSET_COUNT <= 16, "v5 masks have 16 slots");

typedef struct {
    uint32_t magic;
    uint32_t sequence;
    uint32_t used_slots;
    uint8_t cells[WORLD_CELL_COUNT];
    uint8_t reserved[2];
    uint32_t checksum;
} WORLD_SAVE_HEADER_T;

/* V5 adds these masks before the optionally compressed frame data. The
 * payload packs frame-zero data, frame-one data, then IDs in slot order. */
typedef struct {
    uint16_t animated_slots;
    uint16_t indexed_frames[WORLD_SPRITE_FRAME_COUNT];
} WORLD_SAVE_V5_LAYOUT_T;

typedef struct {
    uint32_t magic;
    uint32_t sequence;
    uint32_t used_slots;
    uint8_t cells[LEGACY_COLS * LEGACY_ROWS];
    uint8_t reserved[2];
    uint32_t checksum;
} LEGACY_HEADER_T;

static const char *const s_keys[] = {"ywyg_world0", "ywyg_world1"};

static bool portrait_key(unsigned slot, char key[24])
{
    if (slot >= WORLD_ASSET_COUNT) return false;
    snprintf(key, 24, "ywyg_portrait_%u", slot);
    return true;
}

static uint8_t *read_portrait_slot(unsigned slot, const char *id, size_t *size)
{
    char key[24];
    *size = 0;
    if (!portrait_key(slot, key) || !character_id_valid(id)) return NULL;

    uint8_t *data = NULL;
    size_t length = 0;
    if (tal_kv_get(key, &data, &length) != OPRT_OK) return NULL;
    size_t id_bytes = strlen(id) + 1;
    if (length <= id_bytes || length - id_bytes > WORLD_PORTRAIT_MAX_BYTES ||
        memcmp(data, id, id_bytes) != 0) {
        tal_kv_free(data);
        return NULL;
    }

    *size = length - id_bytes;
    memmove(data, data + id_bytes, *size);
    return data;
}

uint8_t *world_portrait_read(unsigned slot, const char *id, size_t *size)
{
    *size = 0;
    if (slot >= WORLD_ASSET_COUNT || !character_id_valid(id)) return NULL;
    /* Legacy portraits remain reusable when a character takes a different World slot. */
    for (unsigned offset = 0; offset < WORLD_ASSET_COUNT; ++offset) {
        uint8_t *png = read_portrait_slot((slot + offset) % WORLD_ASSET_COUNT, id, size);
        if (png) return png;
    }
    return NULL;
}

OPERATE_RET world_portrait_write(unsigned slot, const char *id, const uint8_t *png, size_t size)
{
    char key[24];
    if (!portrait_key(slot, key) || !character_id_valid(id) || !png || !size ||
        size > WORLD_PORTRAIT_MAX_BYTES) return OPRT_INVALID_PARM;

    size_t id_bytes = strlen(id) + 1;
    uint8_t *data = Malloc(id_bytes + size);
    if (!data) return OPRT_MALLOC_FAILED;
    memcpy(data, id, id_bytes);
    memcpy(data + id_bytes, png, size);
    /* The previous entry was missing, stale, or invalid. Reclaim its space first. */
    tal_kv_del(key);
    OPERATE_RET result = tal_kv_set(key, data, id_bytes + size);
    Free(data);
    if (result != OPRT_OK) tal_kv_del(key);
    return result;
}

bool world_portrait_remove(unsigned slot)
{
    char key[24];
    return portrait_key(slot, key) && tal_kv_del(key) == OPRT_OK;
}

uint32_t world_save_used_slots(const WORLD_SAVE_T *world)
{
    uint32_t used = 0;
    for (unsigned i = 0; i < WORLD_CELL_COUNT; ++i) {
        if (world->cells[i] != 0) {
            used |= 1U << (world->cells[i] - 1U);
        }
    }
    return used;
}

bool world_save_has_character(const WORLD_SAVE_T *world, uint32_t used, const char *id)
{
    if (!id[0]) return false;
    for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
        if ((used & (1U << slot)) && strcmp(world->character_ids[slot], id) == 0) return true;
    }
    return false;
}

WORLD_PUT_RESULT_E world_save_put(WORLD_SAVE_T *world, unsigned cell, const WORLD_SPRITE_T *sprite,
                                  const char *character_id)
{
    if (!world_cell_can_place(cell) || world->cells[cell] != 0 ||
        (character_id[0] && !character_id_valid(character_id))) {
        return WORLD_PUT_INVALID;
    }

    uint32_t used = world_save_used_slots(world);
    if (world_save_has_character(world, used, character_id)) return WORLD_PUT_ALREADY_PLACED;

    unsigned free_slot = WORLD_ASSET_COUNT;
    size_t frame_bytes = sizeof(sprite->frames[0]) * (sprite->animated ? 2 : 1);
    for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
        unsigned bit = 1U << slot;
        if (world->returned_slots & bit) {
            if (strcmp(world->character_ids[slot], character_id) == 0) {
                world->returned_slots &= ~bit;
                world->cells[cell] = slot + 1;
                return WORLD_PUT_OK;
            }
        } else if (!(used & bit)) {
            if (free_slot == WORLD_ASSET_COUNT) free_slot = slot;
        } else if (!character_id[0] && !world->character_ids[slot][0] &&
                   world->sprites[slot].animated == sprite->animated &&
                   memcmp(world->sprites[slot].frames, sprite->frames, frame_bytes) == 0) {
            /* Unbound PNGs have no character ID and can still share a sprite slot. */
            world->cells[cell] = slot + 1;
            return WORLD_PUT_OK;
        }
    }
    if (free_slot == WORLD_ASSET_COUNT) return WORLD_PUT_FULL;

    world->sprites[free_slot] = *sprite;
    strncpy(world->character_ids[free_slot], character_id, sizeof(world->character_ids[free_slot]));
    world->cells[cell] = free_slot + 1;
    return WORLD_PUT_OK;
}

static void deduplicate_characters(WORLD_SAVE_T *world)
{
    uint32_t kept = 0;
    unsigned duplicates = 0;
    for (unsigned cell = 0; cell < WORLD_CELL_COUNT; ++cell) {
        if (!world->cells[cell]) continue;
        unsigned slot = world->cells[cell] - 1;
        if (world_save_has_character(world, kept, world->character_ids[slot])) {
            world->cells[cell] = 0;
            ++duplicates;
        } else {
            kept |= 1U << slot;
        }
    }
    if (duplicates) PR_WARN("World save revision %u: ignored %u duplicate character placements",
                            (unsigned)world->sequence, duplicates);
}

static uint32_t checksum(const void *header, size_t header_size, const uint8_t *sprites, size_t size)
{
    unsigned hash = hash_crc32i_init();
    hash = hash_crc32i_update(hash, header, header_size);
    return hash_crc32i_finish(hash_crc32i_update(hash, sprites, size));
}

static size_t packed_size(uint32_t slots, uint32_t indexed)
{
    return (size_t)__builtin_popcount(slots & ~indexed) * sizeof(WORLD_SPRITE_FRAME_T) +
           (size_t)__builtin_popcount(indexed) * INDEXED_FRAME_BYTES;
}

/* Store colors verbatim. Inputs with more colors keep their original BGRA. */
static bool pack_indexed_frame(uint8_t *out, const WORLD_SPRITE_FRAME_T *frame)
{
    unsigned colors = 0;
    for (unsigned pixel = 0; pixel < FRAME_PIXELS; ++pixel) {
        const uint8_t *color = frame->pixels + pixel * PIXEL_BYTES;
        unsigned index = 0;
        while (index < colors && memcmp(out + index * PIXEL_BYTES, color, PIXEL_BYTES) != 0) {
            ++index;
        }
        if (index == colors) {
            if (colors == PALETTE_COLORS) return false;
            memcpy(out + colors * PIXEL_BYTES, color, PIXEL_BYTES);
            ++colors;
        }
        uint8_t *pair = out + PALETTE_BYTES + pixel / 2;
        if (pixel % 2 == 0) *pair = index;
        else *pair |= index << 4;
    }
    memset(out + colors * PIXEL_BYTES, 0, PALETTE_BYTES - colors * PIXEL_BYTES);
    return true;
}

static const uint8_t *unpack_frame(WORLD_SPRITE_FRAME_T *frame, const uint8_t *data, bool indexed)
{
    if (!indexed) {
        memcpy(frame->pixels, data, sizeof(frame->pixels));
        return data + sizeof(frame->pixels);
    }
    for (unsigned pixel = 0; pixel < FRAME_PIXELS; ++pixel) {
        unsigned pair = data[PALETTE_BYTES + pixel / 2];
        unsigned index = (pair >> (4 * (pixel % 2))) & 0x0f;
        memcpy(frame->pixels + pixel * PIXEL_BYTES, data + index * PIXEL_BYTES, PIXEL_BYTES);
    }
    return data + INDEXED_FRAME_BYTES;
}

static bool unpack(WORLD_SAVE_T *world, const uint8_t *data, size_t size, unsigned slot)
{
    WORLD_SAVE_HEADER_T header;
    if (size < sizeof(header)) {
        return false;
    }
    memcpy(&header, data, sizeof(header));
    const uint8_t *sprite = data + sizeof(header);
    size_t sprite_size = size - sizeof(header);
    bool has_returns = header.magic == WORLD_SAVE_MAGIC_V6;
    bool has_layout = has_returns || header.magic == WORLD_SAVE_MAGIC_V5;
    if ((header.magic != WORLD_SAVE_MAGIC_V2 && header.magic != WORLD_SAVE_MAGIC_V3 &&
         header.magic != WORLD_SAVE_MAGIC_V4 && !has_layout) ||
        header.sequence == 0 ||
        header.sequence % 2U != slot || header.sequence <= world->sequence ||
        (header.used_slots & ~WORLD_ASSET_MASK) != 0 ||
        header.checksum != checksum(&header, offsetof(WORLD_SAVE_HEADER_T, checksum), sprite, sprite_size)) {
        return false;
    }
    uint32_t referenced = 0;
    for (unsigned i = 0; i < WORLD_CELL_COUNT; ++i) {
        unsigned id = header.cells[i];
        if (id > WORLD_ASSET_COUNT || (id != 0 && !world_cell_can_place(i))) {
            return false;
        }
        if (id != 0) {
            referenced |= 1U << (id - 1);
        }
    }
    uint32_t stored = header.used_slots;
    if ((referenced & ~stored) || (!has_returns && referenced != stored)) {
        return false;
    }
    /* V6 uses the existing frame layout and also stores unplaced character slots. */
    uint32_t returned = stored & ~referenced;

    bool has_ids = header.magic == WORLD_SAVE_MAGIC_V4 || has_layout;
    bool compressed = header.magic == WORLD_SAVE_MAGIC_V3 || header.magic == WORLD_SAVE_MAGIC_V4;
    WORLD_SAVE_V5_LAYOUT_T layout = {0};
    if (has_layout) {
        if (sprite_size < sizeof(layout) || header.reserved[0] > WORLD_V5_ZLIB ||
            header.reserved[1] != 0) return false;
        memcpy(&layout, sprite, sizeof(layout));
        if ((layout.animated_slots & ~stored) || (layout.indexed_frames[0] & ~stored) ||
            (layout.indexed_frames[1] & ~layout.animated_slots)) return false;
        sprite += sizeof(layout);
        sprite_size -= sizeof(layout);
        compressed = header.reserved[0] == WORLD_V5_ZLIB;
    }

    uint32_t frame_slots[] = {stored, layout.animated_slots};
    size_t frames_size = packed_size(frame_slots[0], layout.indexed_frames[0]) +
                         packed_size(frame_slots[1], layout.indexed_frames[1]);
    size_t expected_size = frames_size;
    if (has_ids) expected_size += (size_t)__builtin_popcount(stored) * (CHARACTER_ID_LEN + 1);

    unsigned char *expanded = NULL;
    if (compressed && expected_size != 0) {
        LodePNGDecompressSettings settings;
        lodepng_decompress_settings_init(&settings);
        settings.max_output_size = expected_size;
        size_t expanded_size = 0;
        unsigned error = lodepng_zlib_decompress(&expanded, &expanded_size, sprite, sprite_size, &settings);
        if (error || expanded_size != expected_size) {
            lv_free(expanded);
            return false;
        }
        sprite = expanded;
    } else if (sprite_size != expected_size) {
        return false;
    }
    if (has_ids) {
        const uint8_t *ids = sprite + frames_size;
        for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
            if (!(stored & (1U << i))) continue;
            if (ids[CHARACTER_ID_LEN] != 0 ||
                (!ids[0] && (returned & (1U << i))) ||
                (ids[0] && !character_id_valid((const char *)ids))) {
                lv_free(expanded);
                return false;
            }
            ids += CHARACTER_ID_LEN + 1;
        }
    }
    memset(world->character_ids, 0, sizeof(world->character_ids));
    world->sequence = header.sequence;
    world->returned_slots = returned;
    memcpy(world->cells, header.cells, sizeof(world->cells));
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        world->sprites[i].animated = (layout.animated_slots & (1U << i)) != 0;
    }
    for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
        for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
            uint32_t bit = 1U << i;
            if (frame_slots[frame] & bit) {
                sprite = unpack_frame(&world->sprites[i].frames[frame], sprite,
                                      (layout.indexed_frames[frame] & bit) != 0);
            }
        }
    }
    if (has_ids) {
        for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
            if (stored & (1U << i)) {
                memcpy(world->character_ids[i], sprite, CHARACTER_ID_LEN + 1);
                sprite += CHARACTER_ID_LEN + 1;
            }
        }
    }
    lv_free(expanded);
    return true;
}

/* V1 stored a 10x9 map and 16x16 sprites. Preserve its layout and appearance. */
static bool unpack_legacy(WORLD_SAVE_T *world, const uint8_t *data, size_t size, unsigned slot)
{
    LEGACY_HEADER_T header;
    if (size < sizeof(header)) return false;
    memcpy(&header, data, sizeof(header));
    const uint8_t *sprite = data + sizeof(header);
    size_t sprite_size = size - sizeof(header);
    if (header.magic != WORLD_SAVE_MAGIC_V1 || header.sequence == 0 ||
        header.sequence % 2U != slot || header.sequence <= world->sequence ||
        (header.used_slots & ~WORLD_ASSET_MASK) != 0 ||
        sprite_size != (size_t)__builtin_popcount(header.used_slots) * LEGACY_EDGE * LEGACY_EDGE * 4U ||
        header.checksum != checksum(&header, offsetof(LEGACY_HEADER_T, checksum), sprite, sprite_size)) {
        return false;
    }
    uint32_t referenced = 0;
    for (unsigned i = 0; i < LEGACY_COLS * LEGACY_ROWS; ++i) {
        unsigned id = header.cells[i];
        unsigned cell = (i / LEGACY_COLS) * WORLD_COLS + i % LEGACY_COLS + WORLD_ART_OFFSET_COL;
        if (id > WORLD_ASSET_COUNT || (id != 0 && !world_cell_can_place(cell))) return false;
        if (id != 0) referenced |= 1U << (id - 1);
    }
    if (referenced != header.used_slots) return false;
    memset(world->character_ids, 0, sizeof(world->character_ids));
    memset(world->cells, 0, sizeof(world->cells));
    for (unsigned i = 0; i < LEGACY_COLS * LEGACY_ROWS; ++i) {
        unsigned cell = (i / LEGACY_COLS) * WORLD_COLS + i % LEGACY_COLS + WORLD_ART_OFFSET_COL;
        world->cells[cell] = header.cells[i];
    }
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        if ((referenced & (1U << i)) == 0) continue;
        world->sprites[i].animated = false;
        for (unsigned y = 0; y < WORLD_SPRITE_EDGE; ++y) {
            for (unsigned x = 0; x < WORLD_SPRITE_EDGE; ++x) {
                memcpy(&world->sprites[i].frames[0].pixels[(y * WORLD_SPRITE_EDGE + x) * 4],
                       &sprite[((y / 2) * LEGACY_EDGE + x / 2) * 4], 4);
            }
        }
        sprite += LEGACY_EDGE * LEGACY_EDGE * 4U;
    }
    world->sequence = header.sequence;
    world->returned_slots = 0;
    return true;
}

OPERATE_RET world_save_load(WORLD_SAVE_T *world)
{
    memset(world, 0, sizeof(*world));
    bool corrupt = false;
    for (unsigned slot = 0; slot < 2; ++slot) {
        uint8_t *data = NULL;
        size_t size = 0;
        OPERATE_RET rt = tal_kv_get(s_keys[slot], &data, &size);
        if (rt == OPRT_OK) {
            if (!unpack(world, data, size, slot) && !unpack_legacy(world, data, size, slot)) {
                corrupt = true;
            }
            tal_kv_free(data);
        } else if (rt != OPRT_NOT_FOUND) {
            corrupt = true;
        }
    }
    /* Keep the first placement in map order. Loading never rewrites either KV key. */
    deduplicate_characters(world);
    return corrupt && world->sequence == 0 ? OPRT_KVS_RD_FAIL : OPRT_OK;
}

OPERATE_RET world_save_write(WORLD_SAVE_T *world)
{
    if (world->sequence == UINT32_MAX) {
        return OPRT_KVS_WR_FAIL;
    }
    WORLD_SAVE_HEADER_T header = {
        .magic = world->returned_slots ? WORLD_SAVE_MAGIC_V6 : WORLD_SAVE_MAGIC_V5,
        .sequence = world->sequence + 1,
        .used_slots = world_save_used_slots(world) | world->returned_slots,
    };
    memcpy(header.cells, world->cells, sizeof(header.cells));
    WORLD_SAVE_V5_LAYOUT_T layout = {0};
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        if ((header.used_slots & (1U << i)) && world->sprites[i].animated) {
            layout.animated_slots |= 1U << i;
        }
    }
    uint32_t frame_slots[] = {header.used_slots, layout.animated_slots};
    size_t ids_size = (size_t)__builtin_popcount(header.used_slots) * (CHARACTER_ID_LEN + 1);
    size_t max_payload_size = packed_size(frame_slots[0], 0) + packed_size(frame_slots[1], 0) + ids_size;
    size_t prefix_size = sizeof(header) + sizeof(layout);
    uint8_t *data = Malloc(prefix_size + max_payload_size);
    if (data == NULL) return OPRT_MALLOC_FAILED;

    uint8_t *payload = data + prefix_size;
    uint8_t *sprite = payload;
    for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
        for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
            uint32_t bit = 1U << i;
            if (!(frame_slots[frame] & bit)) continue;
            const WORLD_SPRITE_FRAME_T *source = &world->sprites[i].frames[frame];
            if (pack_indexed_frame(sprite, source)) {
                layout.indexed_frames[frame] |= bit;
                sprite += INDEXED_FRAME_BYTES;
            } else {
                memcpy(sprite, source->pixels, sizeof(source->pixels));
                sprite += sizeof(source->pixels);
            }
        }
    }
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        if (header.used_slots & (1U << i)) {
            memcpy(sprite, world->character_ids[i], CHARACTER_ID_LEN + 1);
            sprite += CHARACTER_ID_LEN + 1;
        }
    }
    size_t payload_size = sprite - payload;
    if (payload_size) {
        unsigned char *compressed = NULL;
        size_t compressed_size = 0;
        LodePNGCompressSettings settings;
        lodepng_compress_settings_init(&settings);
        unsigned error = lodepng_zlib_compress(&compressed, &compressed_size, payload, payload_size, &settings);
        if (error) {
            PR_WARN("World compression unavailable: %u", error);
        } else if (compressed_size < payload_size) {
            memcpy(payload, compressed, compressed_size);
            payload_size = compressed_size;
            header.reserved[0] = WORLD_V5_ZLIB;
        }
        lv_free(compressed);
    }
    memcpy(data + sizeof(header), &layout, sizeof(layout));
    size_t size = prefix_size + payload_size;
    header.checksum = checksum(&header, offsetof(WORLD_SAVE_HEADER_T, checksum), data + sizeof(header),
                               size - sizeof(header));
    memcpy(data, &header, sizeof(header));

    const char *key = s_keys[header.sequence % 2U];
    /* The other key holds the last committed layout while the reclaimed slot is written. */
    tal_kv_del(key);
    OPERATE_RET rt = tal_kv_set(key, data, size);
    /* Avatars share the KV volume. Reclaim only rebuildable data if the map cannot fit. */
    for (unsigned slot = 0; slot < WORLD_ASSET_COUNT &&
         (rt == OPRT_KVS_WR_FAIL || rt == OPRT_FILE_OPEN_FAILED); ++slot) {
        if (world_portrait_remove(slot)) {
            tal_kv_del(key);
            rt = tal_kv_set(key, data, size);
        }
    }
    Free(data);
    if (rt == OPRT_OK) {
        world->sequence = header.sequence;
        PR_DEBUG("World saved: %s, %u bytes", key, (unsigned)size);
    } else {
        tal_kv_del(key);
    }
    return rt;
}
