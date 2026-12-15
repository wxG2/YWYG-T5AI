/* Exercise the World codec with the SDK's LittleFS geometry for the T5 UF partition. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc32i.h"
#include "lfs.h"
#include "src/libs/lodepng/lodepng.h"
#include "tal_kv.h"
#include "tal_log.h"
#include "tal_memory.h"
#include "tal_mutex.h"
#include "world_art.h"
#include "world_materials.h"

#define BLOCK_SIZE 4096
#define BLOCK_COUNT 16

static uint8_t flash[BLOCK_COUNT][BLOCK_SIZE];
static lfs_t fs;
static bool reject_material_write;
static OPERATE_RET material_read_error;
static const char *material_read_error_key;
static bool report_no_space;

static int read_flash(const struct lfs_config *c, lfs_block_t block, lfs_off_t off,
                      void *out, lfs_size_t size)
{
    (void)c;
    memcpy(out, flash[block] + off, size);
    return 0;
}

static int program_flash(const struct lfs_config *c, lfs_block_t block, lfs_off_t off,
                         const void *data, lfs_size_t size)
{
    (void)c;
    for (unsigned i = 0; i < size; ++i) {
        const uint8_t byte = ((const uint8_t *)data)[i];
        assert((flash[block][off + i] & byte) == byte);
        flash[block][off + i] = byte;
    }
    return 0;
}

static int erase_flash(const struct lfs_config *c, lfs_block_t block)
{
    (void)c;
    memset(flash[block], 0xff, BLOCK_SIZE);
    return 0;
}

static int sync_flash(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

static const struct lfs_config config = {
    .read = read_flash, .prog = program_flash, .erase = erase_flash, .sync = sync_flash,
    .read_size = BLOCK_SIZE, .prog_size = BLOCK_SIZE, .block_size = BLOCK_SIZE,
    .block_count = BLOCK_COUNT, .cache_size = BLOCK_SIZE, .lookahead_size = 8,
    .block_cycles = 500,
};

/* Stub encryption while keeping the SDK key files and their AES padding sizes. */
int tal_kv_set(const char *key, const uint8_t *value, size_t length)
{
    if (reject_material_write && !strncmp(key, "ywyg_materials", 14)) return OPRT_KVS_WR_FAIL;
    lfs_file_t file;
    if (lfs_file_open(&fs, &file, key, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) < 0) {
        return OPRT_KVS_WR_FAIL;
    }
    uint8_t padding[16];
    unsigned count = 16 - length % 16;
    memset(padding, count, sizeof(padding));
    lfs_ssize_t written = lfs_file_write(&fs, &file, value, length);
    bool ok = written == (lfs_ssize_t)length &&
              lfs_file_write(&fs, &file, padding, count) == (lfs_ssize_t)count;
    int closed = lfs_file_close(&fs, &file);
    if (report_no_space && (written == LFS_ERR_NOSPC || closed == LFS_ERR_NOSPC)) return OPRT_FILE_IS_FULL;
    return ok && closed == 0 ? OPRT_OK : OPRT_KVS_WR_FAIL;
}

int tal_kv_get(const char *key, uint8_t **value, size_t *length)
{
    if (material_read_error != OPRT_OK && !strncmp(key, "ywyg_materials", 14) &&
        (!material_read_error_key || !strcmp(key, material_read_error_key))) {
        return material_read_error;
    }
    lfs_file_t file;
    int result = lfs_file_open(&fs, &file, key, LFS_O_RDONLY);
    if (result == LFS_ERR_NOENT) return OPRT_NOT_FOUND;
    assert(result == 0);
    lfs_soff_t size = lfs_file_size(&fs, &file);
    assert(size > 0 && size % 16 == 0);
    *value = malloc(size);
    assert(*value && lfs_file_read(&fs, &file, *value, size) == size);
    *length = size - (*value)[size - 1];
    assert(lfs_file_close(&fs, &file) == 0);
    return OPRT_OK;
}

int tal_kv_get_psram(const char *key, uint8_t **value, size_t *length)
{
    return tal_kv_get(key, value, length);
}
int tal_kv_set_psram(const char *key, const uint8_t *value, size_t length)
{
    report_no_space = true;
    int result = tal_kv_set(key, value, length);
    report_no_space = false;
    return result;
}
int tal_kv_get_attr(const char *key, uint8_t type, void *value, size_t length)
{
    lfs_ssize_t size = lfs_getattr(&fs, key, type, value, length);
    if (size == LFS_ERR_NOATTR) return OPRT_NOT_FOUND;
    return size == (lfs_ssize_t)length ? OPRT_OK : OPRT_KVS_RD_FAIL;
}
int tal_kv_set_attr(const char *key, uint8_t type, const void *value, size_t length)
{
    return lfs_setattr(&fs, key, type, value, length) == 0 ? OPRT_OK : OPRT_KVS_WR_FAIL;
}
int tal_kv_del(const char *key) { return lfs_remove(&fs, key); }
int tal_kv_free(uint8_t *value) { free(value); return OPRT_OK; }
void *tal_malloc(size_t size) { return malloc(size); }
void tal_free(void *ptr) { free(ptr); }
void *tal_psram_malloc(size_t size) { return malloc(size); }
void tal_psram_free(void *ptr) { free(ptr); }
void *lv_malloc(size_t size) { return malloc(size); }
void *lv_realloc(void *ptr, size_t size) { return realloc(ptr, size); }
void lv_free(void *ptr) { free(ptr); }
void *lv_memcpy(void *dst, const void *src, size_t size) { return memcpy(dst, src, size); }
void lv_memset(void *dst, uint8_t value, size_t size) { memset(dst, value, size); }
OPERATE_RET tal_mutex_create_init(MUTEX_HANDLE *handle) { *handle = &fs; return OPRT_OK; }
OPERATE_RET tal_mutex_lock(MUTEX_HANDLE handle) { assert(handle == &fs); return OPRT_OK; }
OPERATE_RET tal_mutex_unlock(MUTEX_HANDLE handle) { assert(handle == &fs); return OPRT_OK; }

OPERATE_RET tal_log_print_secure(BOOL_T is_const_fmt, const TAL_LOG_LEVEL_E level,
                                 const char *file, const int line, const char *fmt, ...)
{
    (void)is_const_fmt;
    (void)level;
    (void)file;
    (void)line;
    (void)fmt;
    return OPRT_OK;
}

static void test_empty_save(void)
{
    static WORLD_SAVE_T world;
    assert(world_save_write(&world) == OPRT_OK);
    uint8_t *data;
    size_t size;
    assert(tal_kv_get("ywyg_world1", &data, &size) == OPRT_OK);
    assert(size >= 4 && memcmp(data, "DLW5", 4) == 0);
    tal_kv_free(data);
    assert(world_save_load(&world) == OPRT_OK && world.sequence == 1);
    assert(tal_kv_del("ywyg_world1") == 0);
}

static void le32(uint8_t *dst, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) dst[i] = value >> (8 * i);
}

static void test_old_saves(void)
{
    static WORLD_SAVE_T world;
    for (unsigned version = 1; version <= 4; ++version) {
        const unsigned header_size = version == 1 ? 108 : 168;
        const unsigned pixel_bytes = version == 1 ? 1024 : 4096;
        uint8_t fixture[168 + 4096 + 33] = {0};
        uint8_t original[4096 + 33] = {0};
        le32(fixture, 0x30574c44 + (version << 24));
        le32(fixture + 4, 1);
        le32(fixture + 8, 1U << 15);
        fixture[12] = 16;
        for (unsigned i = 0; i < pixel_bytes; ++i) original[i] = i % 251;
        if (version == 4) memcpy(original + pixel_bytes, "legacy_123", 11);

        uint8_t *payload = original;
        size_t size = pixel_bytes + (version == 4 ? 33 : 0);
        if (version >= 3) {
            size_t compressed_size = 0;
            payload = NULL;
            assert(lodepng_zlib_compress(&payload, &compressed_size, original, size,
                                         &lodepng_default_compress_settings) == 0);
            size = compressed_size;
        }
        assert(size <= sizeof(fixture) - header_size);
        memcpy(fixture + header_size, payload, size);
        unsigned hash = hash_crc32i_update(hash_crc32i_init(), fixture, header_size - 4);
        le32(fixture + header_size - 4, hash_crc32i_finish(hash_crc32i_update(hash, payload, size)));
        if (version >= 3) lv_free(payload);
        assert(tal_kv_set("ywyg_world1", fixture, header_size + size) == OPRT_OK);

        assert(world_save_load(&world) == OPRT_OK && world.sequence == 1);
        assert(world.cells[version == 1 ? 2 : 0] == 16);
        assert(!world.sprites[15].animated);
        uint8_t *pixels = world.sprites[15].frames[0].pixels;
        if (version == 1) {
            for (unsigned y = 0; y < 32; ++y) {
                for (unsigned x = 0; x < 32; ++x) {
                    assert(memcmp(pixels + (y * 32 + x) * 4,
                                  original + (y / 2 * 16 + x / 2) * 4, 4) == 0);
                }
            }
        } else {
            assert(memcmp(pixels, original, pixel_bytes) == 0);
        }
        assert(strcmp(world.character_ids[15], version == 4 ? "legacy_123" : "") == 0);
        if (version == 4) {
            assert(world_save_write(&world) == OPRT_OK);
            assert(world_save_load(&world) == OPRT_OK && world.sequence == 2);
            assert(!world.sprites[15].animated && world.cells[0] == 16);
            assert(memcmp(pixels, original, pixel_bytes) == 0);
            assert(strcmp(world.character_ids[15], "legacy_123") == 0);
            assert(tal_kv_del("ywyg_world0") == 0);
        }
        assert(tal_kv_del("ywyg_world1") == 0);
    }
}

static void test_duplicate_characters(void)
{
    static WORLD_SAVE_T world;
    static WORLD_SPRITE_T sprite = {.animated = true};
    sprite.frames[1].pixels[3] = 255;
    unsigned cells[6];
    for (unsigned cell = 0, i = 0; i < 6; ++cell) {
        if (world_cell_can_place(cell)) cells[i++] = cell;
    }

    assert(world_save_put(&world, cells[0], &sprite, "a_longer_id") == WORLD_PUT_OK);
    assert(world_save_has_character(&world, world_save_used_slots(&world), "a_longer_id"));
    assert(world_save_put(&world, cells[1], &sprite, "a_longer_id") == WORLD_PUT_ALREADY_PLACED);
    assert(world.cells[cells[1]] == 0);
    assert(world_save_put(&world, cells[0], &sprite, "b") == WORLD_PUT_INVALID);
    assert(world_save_put(&world, WORLD_CELL_COUNT, &sprite, "b") == WORLD_PUT_INVALID);
    assert(world_save_put(&world, cells[3], &sprite, "b") == WORLD_PUT_OK);
    assert(world_save_put(&world, cells[4], &sprite, "") == WORLD_PUT_OK);
    assert(world_save_put(&world, cells[5], &sprite, "") == WORLD_PUT_OK);

    /* Simulate the old Put behavior with duplicates in the same and separate slots. */
    world.cells[cells[1]] = world.cells[cells[0]];
    world.cells[cells[2]] = 16;
    strcpy(world.character_ids[15], "a_longer_id");
    assert(world_save_write(&world) == OPRT_OK);
    uint8_t *original;
    size_t original_size;
    assert(tal_kv_get("ywyg_world1", &original, &original_size) == OPRT_OK);

    assert(world_save_load(&world) == OPRT_OK && world.sequence == 1);
    assert(world.cells[cells[0]] == 1 && world.cells[cells[1]] == 0 && world.cells[cells[2]] == 0);
    assert(world.cells[cells[3]] == 2 && world.cells[cells[4]] == 3 && world.cells[cells[5]] == 3);
    assert(world.sprites[0].animated && world.sprites[0].frames[1].pixels[3] == 255);
    sprite.frames[1].pixels[3] = 128;
    assert(world_save_put(&world, cells[2], &sprite, "a_longer_id") == WORLD_PUT_ALREADY_PLACED);
    assert(world_save_used_slots(&world) == 7);

    /* Delete frees the identity. The same ID can then be placed in a new cell and restored. */
    world.cells[cells[0]] = 0;
    assert(!world_save_has_character(&world, world_save_used_slots(&world), "a_longer_id"));
    assert(world_save_put(&world, cells[2], &sprite, "a_longer_id") == WORLD_PUT_OK);
    assert(world_save_write(&world) == OPRT_OK && world.sequence == 2);
    assert(world_save_load(&world) == OPRT_OK && world.sequence == 2);
    assert(world.cells[cells[2]] == 1 && world.sprites[0].frames[1].pixels[3] == 128);
    assert(world_save_has_character(&world, world_save_used_slots(&world), "a_longer_id"));
    assert(world_save_put(&world, cells[1], &sprite, "a_longer_id") == WORLD_PUT_ALREADY_PLACED);

    uint8_t *retained;
    size_t retained_size;
    assert(tal_kv_get("ywyg_world1", &retained, &retained_size) == OPRT_OK);
    assert(retained_size == original_size && memcmp(original, retained, original_size) == 0);
    tal_kv_free(retained);
    tal_kv_free(original);
    assert(tal_kv_del("ywyg_world0") == 0);
    assert(tal_kv_del("ywyg_world1") == 0);
}

static void test_returned_character(void)
{
    static WORLD_SAVE_T world;
    static WORLD_SPRITE_T sprite = {.animated = true};
    sprite.frames[0].pixels[3] = 255;
    sprite.frames[1].pixels[7] = 255;
    assert(world_cell_can_place(0));
    assert(world_save_put(&world, 0, &sprite, "unsynced_123") == WORLD_PUT_OK);
    unsigned slot = world.cells[0] - 1;
    assert(world_save_write(&world) == OPRT_OK);
    assert(world_save_load(&world) == OPRT_OK && world.cells[0] == slot + 1);

    world.cells[0] = 0;
    world.returned_slots |= 1U << slot;
    assert(world_save_write(&world) == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_save_load(&world) == OPRT_OK && world.sequence == 2);
    assert(world.cells[0] == 0 && world_save_used_slots(&world) == 0);
    assert(world.returned_slots == (1U << slot));
    assert(world_save_has_character(&world, world.returned_slots, "unsynced_123"));
    assert(memcmp(world.sprites[slot].frames, sprite.frames, sizeof(sprite.frames)) == 0);
    assert(world.sprites[slot].animated);

    assert(world_save_put(&world, 0, &sprite, "other_123") == WORLD_PUT_OK);
    assert(world.cells[0] != slot + 1);
    world.cells[0] = 0;
    assert(world_save_put(&world, 0, &sprite, "unsynced_123") == WORLD_PUT_OK);
    assert(world.cells[0] == slot + 1 && !world.returned_slots);
    assert(world_save_write(&world) == OPRT_OK);
    assert(world_save_load(&world) == OPRT_OK && world.sequence == 3);
    assert(world.cells[0] == slot + 1 && !world.returned_slots);
    assert(!strcmp(world.character_ids[slot], "unsynced_123"));
    assert(tal_kv_del("ywyg_world0") == OPRT_OK && tal_kv_del("ywyg_world1") == OPRT_OK);
}

static void test_portrait_save(void)
{
    static const uint8_t png[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    assert(world_portrait_write(1, "avatar_a", png, sizeof(png)) == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    size_t size;
    assert(world_portrait_read(1, "avatar_b", &size) == NULL && size == 0);
    uint8_t *restored = world_portrait_read(1, "avatar_a", &size);
    assert(restored && size == sizeof(png) && memcmp(restored, png, size) == 0);
    tal_kv_free(restored);
    restored = world_portrait_read(2, "avatar_a", &size);
    assert(restored && size == sizeof(png) && memcmp(restored, png, size) == 0);
    tal_kv_free(restored);
    assert(world_portrait_remove(1));
    assert(world_portrait_read(1, "avatar_a", &size) == NULL && size == 0);
}

static size_t indexed_png(uint8_t **png, unsigned edge)
{
    LodePNGState state;
    lodepng_state_init(&state);
    state.encoder.auto_convert = 0;
    state.info_raw.colortype = state.info_png.color.colortype = LCT_PALETTE;
    assert(lodepng_palette_add(&state.info_raw, 0, 0, 0, 0) == 0);
    assert(lodepng_palette_add(&state.info_raw, 30, 90, 180, 200) == 0);
    assert(lodepng_color_mode_copy(&state.info_png.color, &state.info_raw) == 0);
    uint8_t pixels[64 * 64];
    for (unsigned i = 0; i < edge * edge; ++i) pixels[i] = (i / 7) % 2;
    size_t size = 0;
    assert(lodepng_encode(png, &size, pixels, edge, edge, &state) == 0);
    lodepng_state_cleanup(&state);
    return size;
}

static void seed_materials(uint32_t sequence, const uint8_t *packet, size_t size)
{
    uint32_t header[] = {sequence, hash_crc32i_finish(hash_crc32i_update(hash_crc32i_init(), packet, size))};
    uint8_t *record = malloc(sizeof(header) + size);
    assert(record);
    memcpy(record, header, sizeof(header));
    memcpy(record + sizeof(header), packet, size);
    assert(tal_kv_set(sequence % 2U ? "ywyg_materials1" : "ywyg_materials0", record,
                      sizeof(header) + size) == OPRT_OK);
    free(record);
}

static void test_recent_materials(void)
{
    uint8_t *sprite, *portrait;
    size_t sprite_size = indexed_png(&sprite, 32);
    size_t portrait_size = indexed_png(&portrait, 64);
    size_t size = 5 + WORLD_MATERIAL_LIMIT * (37 + sprite_size + portrait_size);
    uint8_t *packet = calloc(1, size);
    assert(packet && size < WORLD_MATERIAL_MAX_BYTES);
    memcpy(packet, "YWM1", 4);
    packet[4] = WORLD_MATERIAL_LIMIT;
    uint8_t *entry = packet + 5;
    for (unsigned i = 0; i < WORLD_MATERIAL_LIMIT; ++i) {
        snprintf((char *)entry, 33, "demo_%u", i);
        entry[33] = sprite_size;
        entry[34] = sprite_size >> 8;
        entry[35] = portrait_size;
        entry[36] = portrait_size >> 8;
        memcpy(entry + 37, sprite, sprite_size);
        memcpy(entry + 37 + sprite_size, portrait, portrait_size);
        entry += 37 + sprite_size + portrait_size;
    }

    WORLD_MATERIALS_T materials;
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_NOT_FOUND);
    assert(materials.count == 0);
    world_materials_close(&materials);
    seed_materials(1, packet, size - 1);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_INVALID_PARM);
    world_materials_close(&materials);
    seed_materials(1, packet, size);
    assert(world_materials_init() == OPRT_OK);

    material_read_error = OPRT_MALLOC_FAILED;
    assert(world_materials_open(&materials) == OPRT_MALLOC_FAILED);
    assert(!materials.data && materials.count == 0);
    world_materials_close(&materials);
    material_read_error = OPRT_NOT_FOUND;
    assert(world_materials_open(&materials) == OPRT_KVS_RD_FAIL);
    assert(!materials.data && materials.count == 0);
    world_materials_close(&materials);
    material_read_error = OPRT_OK;

    /* Remove and re-place offline, then remount and recover both PNGs by role ID. */
    static WORLD_SAVE_T world;
    WORLD_SPRITE_T frame = {0};
    unsigned first_cell = 0;
    while (!world_cell_can_place(first_cell)) ++first_cell;
    unsigned next_cell = first_cell + 1;
    while (!world_cell_can_place(next_cell)) ++next_cell;
    assert(world_save_put(&world, first_cell, &frame, "demo_0") == WORLD_PUT_OK);
    assert(world_save_write(&world) == OPRT_OK);
    world.cells[first_cell] = 0;
    assert(world_save_put(&world, first_cell, &frame, "other") == WORLD_PUT_OK);
    assert(world_save_put(&world, next_cell, &frame, "demo_0") == WORLD_PUT_OK);
    assert(world.cells[next_cell] == 2 && world_save_write(&world) == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);

    assert(world_materials_open(&materials) == OPRT_OK);
    assert(materials.count == WORLD_MATERIAL_LIMIT);
    const WORLD_MATERIAL_T *found = world_materials_find(&materials, "demo_0");
    assert(found && found->sprite_size == sprite_size && found->portrait_size == portrait_size);
    assert(memcmp(found->sprite, sprite, sprite_size) == 0);
    assert(memcmp(found->portrait, portrait, portrait_size) == 0);

    const char *removed = "demo_4";
    size_t original_size = materials.size;
    size_t used_before = lfs_fs_size(&fs);
    reject_material_write = true;
    assert(world_materials_remove(removed) == OPRT_KVS_WR_FAIL);
    reject_material_write = false;
    WORLD_MATERIALS_T active;
    assert(world_materials_open(&active) == OPRT_OK && active.size == original_size);
    assert(world_materials_find(&active, removed));
    world_materials_close(&active);
    assert(world_materials_remove(removed) == OPRT_OK);
    assert(world_materials_find(&materials, removed));
    assert(memcmp(found->sprite, sprite, sprite_size) == 0);
    world_materials_close(&materials);
    uint8_t *record;
    size_t record_size;
    assert(tal_kv_get("ywyg_materials1", &record, &record_size) == OPRT_NOT_FOUND);
    assert((size_t)lfs_fs_size(&fs) <= used_before);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_OK);
    assert(materials.count == WORLD_MATERIAL_LIMIT - 1);
    assert(materials.size == original_size - 37 - sprite_size - portrait_size);
    assert(world_materials_find(&materials, "demo_0") && !world_materials_find(&materials, removed));
    assert(!strcmp(materials.entries[4].id, "demo_5"));
    world_materials_close(&materials);
    assert(world_materials_remove(removed) == OPRT_NOT_FOUND);

    static const char profile[] = "{\"name\":\"雾檐\",\"first_greeting\":\"你好\"}";
    uint8_t *compressed;
    size_t profile_size;
    assert(lodepng_zlib_compress(&compressed, &profile_size, (const uint8_t *)profile, sizeof(profile),
                                 &lodepng_default_compress_settings) == 0);
    size_t upgraded_size = 5 + 39 + sprite_size + portrait_size + profile_size;
    uint8_t *upgraded = malloc(upgraded_size);
    assert(upgraded);
    memcpy(upgraded, "YWM2\1", 5);
    memcpy(upgraded + 5, packet + 5, 37);
    upgraded[42] = profile_size;
    upgraded[43] = profile_size >> 8;
    memcpy(upgraded + 44, sprite, sprite_size);
    memcpy(upgraded + 44 + sprite_size, portrait, portrait_size);
    memcpy(upgraded + 44 + sprite_size + portrait_size, compressed, profile_size);

    seed_materials(3, upgraded, upgraded_size);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_OK);
    found = world_materials_find(&materials, "demo_0");
    assert(materials.version == 2 && found);
    char *restored = world_materials_profile(found);
    assert(restored && strcmp(restored, profile) == 0);
    lv_free(restored);
    world_materials_close(&materials);

    /* A corrupt profile can fail independently of the corresponding images. */
    uint8_t *bad_profile = upgraded + 44 + sprite_size + portrait_size;
    bad_profile[0] ^= 0xff;
    assert(!world_materials_profile(&(WORLD_MATERIAL_T){.profile = bad_profile, .profile_size = profile_size}));
    bad_profile[0] ^= 0xff;

    /* The older archive remains readable, but deleting must preserve the newer key. */
    material_read_error = OPRT_MALLOC_FAILED;
    material_read_error_key = "ywyg_materials1";
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_OK && materials.version == 1);
    world_materials_close(&materials);
    assert(world_materials_remove("demo_0") == OPRT_MALLOC_FAILED);
    assert(tal_kv_del("ywyg_materials0") == OPRT_OK);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_MALLOC_FAILED);
    world_materials_close(&materials);
    assert(world_materials_remove("demo_0") == OPRT_MALLOC_FAILED);
    material_read_error = OPRT_OK;
    material_read_error_key = NULL;
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_remove("demo_0") == OPRT_OK);
    /* Simulate power loss before the previous archive could be reclaimed. */
    seed_materials(3, upgraded, upgraded_size);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_NOT_FOUND);
    world_materials_close(&materials);
    assert(tal_kv_del("ywyg_materials1") == OPRT_OK);
    free(upgraded);
    lv_free(compressed);
    assert(tal_kv_get("ywyg_materials0", &record, &record_size) == OPRT_OK);
    record[record_size - 1] ^= 1;
    assert(tal_kv_set("ywyg_materials0", record, record_size) == OPRT_OK);
    tal_kv_free(record);
    assert(world_materials_open(&materials) == OPRT_CRC32_FAILED);
    assert(!materials.data && materials.count == 0);
    world_materials_close(&materials);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_CRC32_FAILED);
    world_materials_close(&materials);
    assert(tal_kv_del("ywyg_materials0") == 0 && world_materials_init() == OPRT_OK);
    assert(world_materials_open(&materials) == OPRT_NOT_FOUND);
    world_materials_close(&materials);
    assert(tal_kv_del("ywyg_world0") == 0 && tal_kv_del("ywyg_world1") == 0);
    lv_free(sprite);
    lv_free(portrait);
    free(packet);
}

static void test_result_persistence(void)
{
    uint8_t *sprite, *portrait;
    size_t sprite_size = indexed_png(&sprite, 32);
    size_t portrait_size = indexed_png(&portrait, 64);
    size_t entry_size = 37 + sprite_size + portrait_size;
    size_t size = 5 + 3 * entry_size;
    uint8_t *packet = calloc(1, size);
    assert(packet);
    memcpy(packet, "YWM1\3", 5);
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t *entry = packet + 5 + i * entry_size;
        snprintf((char *)entry, 33, "photo_%u", i);
        entry[33] = sprite_size;
        entry[34] = sprite_size >> 8;
        entry[35] = portrait_size;
        entry[36] = portrait_size >> 8;
        memcpy(entry + 37, sprite, sprite_size);
        memcpy(entry + 37 + sprite_size, portrait, portrait_size);
    }
    packet[4] = 2;
    seed_materials(1, packet, size - entry_size);
    packet[4] = 3;
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_remove("photo_1") == OPRT_OK);

    reject_material_write = true;
    assert(world_materials_save_result("photo_2", packet, size) == OPRT_KVS_WR_FAIL);
    reject_material_write = false;
    WORLD_MATERIALS_T snapshot;
    assert(world_materials_open(&snapshot) == OPRT_OK && snapshot.count == 1);
    assert(world_materials_find(&snapshot, "photo_0"));
    world_materials_close(&snapshot);

    assert(world_materials_save_result("photo_2", packet, size) == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&snapshot) == OPRT_OK && snapshot.count == 2);
    assert(!strcmp(snapshot.entries[0].id, "photo_2"));
    assert(world_materials_find(&snapshot, "photo_0") && !world_materials_find(&snapshot, "photo_1"));
    assert(snapshot.entries[0].sprite_size == sprite_size);
    assert(memcmp(snapshot.entries[0].sprite, sprite, sprite_size) == 0);
    world_materials_close(&snapshot);
    assert(tal_kv_del("ywyg_materials1") == OPRT_OK);
    assert(world_materials_init() == OPRT_OK);
    free(packet);
    lv_free(sprite);
    lv_free(portrait);
}

static void test_full_save(void)
{
    static WORLD_SAVE_T world, loaded;
    uint8_t other_kv[8192] = {0};
    assert(tal_kv_set("sdk_data", other_kv, sizeof(other_kv)) == OPRT_OK);

    uint32_t rng = 0x23456789;
    unsigned cell = 0;
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        while (!world_cell_can_place(cell)) ++cell;
        world.cells[cell++] = i + 1;
        snprintf(world.character_ids[i], sizeof(world.character_ids[i]), "character_%u", i);
        world.sprites[i].animated = true;
        for (unsigned frame = 0; frame < WORLD_SPRITE_FRAME_COUNT; ++frame) {
            /* 16 colors per frame, arranged in a repeatable, hard-to-compress pattern. */
            uint8_t palette[16][4];
            for (unsigned color = 0; color < 16; ++color) {
                le32(palette[color], (rng + 0xba82fd15U * color));
            }
            uint8_t *pixels = world.sprites[i].frames[frame].pixels;
            for (unsigned p = 0; p < 1024; ++p) {
                rng ^= rng << 13;
                rng ^= rng >> 17;
                rng ^= rng << 5;
                memcpy(pixels + p * 4, palette[rng & 15], 4);
            }
        }
    }
    assert(world_save_used_slots(&world) == 0xffff);
    for (unsigned seq = 1; seq <= 6; ++seq) {
        snprintf(world.character_ids[0], sizeof(world.character_ids[0]), "character_edit_%u", seq);
        assert(world_save_write(&world) == OPRT_OK && world.sequence == seq);
        if (seq == 1) {
            uint8_t png[3000] = {0x89, 'P', 'N', 'G'};
            unsigned stored = 0;
            while (stored < WORLD_ASSET_COUNT &&
                   world_portrait_write(stored, world.character_ids[stored], png, sizeof(png)) == OPRT_OK) ++stored;
            assert(stored > 0 && stored < WORLD_ASSET_COUNT);
        } else if (seq == 2) {
            size_t size;
            assert(world_portrait_read(0, "character_edit_1", &size) == NULL);
            for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) world_portrait_remove(slot);
        }
    }
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_save_load(&loaded) == OPRT_OK && loaded.sequence == 6);
    assert(memcmp(loaded.cells, world.cells, sizeof(world.cells)) == 0);
    assert(memcmp(loaded.sprites, world.sprites, sizeof(world.sprites)) == 0);
    assert(memcmp(loaded.character_ids, world.character_ids, sizeof(world.character_ids)) == 0);

    uint8_t *latest, *previous;
    size_t latest_size, previous_size;
    assert(tal_kv_get("ywyg_world0", &latest, &latest_size) == OPRT_OK);
    assert(tal_kv_get("ywyg_world1", &previous, &previous_size) == OPRT_OK);
    printf("Full World snapshots: %zu and %zu bytes before AES padding\n", latest_size, previous_size);
    latest[latest_size - 1] ^= 1;
    assert(tal_kv_del("ywyg_world0") == 0);
    assert(tal_kv_set("ywyg_world0", latest, latest_size) == OPRT_OK);
    assert(world_save_load(&loaded) == OPRT_OK && loaded.sequence == 5);
    assert(strcmp(loaded.character_ids[0], "character_edit_5") == 0);
    assert(memcmp(loaded.sprites, world.sprites, sizeof(world.sprites)) == 0);
    tal_kv_free(latest);
    tal_kv_free(previous);
}

static void test_material_delete_with_two_free_blocks(void)
{
    assert(lfs_unmount(&fs) == 0 && lfs_format(&fs, &config) == 0 && lfs_mount(&fs, &config) == 0);
    uint8_t *sprite, *portrait, *chunk = NULL;
    size_t sprite_size = indexed_png(&sprite, 32);
    size_t portrait_size = indexed_png(&portrait, 64);
    unsigned char note[1600] = "Note";
    memset(note + sizeof("Note"), 'x', sizeof(note) - sizeof("Note"));
    size_t chunk_size = 0;
    assert(lodepng_chunk_create(&chunk, &chunk_size, sizeof(note), "tEXt", note) == 0);

    enum { roles = 6 };
    size_t padded_portrait_size = portrait_size + chunk_size;
    size_t entry_size = 37 + sprite_size + padded_portrait_size;
    size_t size = 5 + roles * entry_size;
    assert(size - entry_size > 2 * BLOCK_SIZE && size + 32 < 3 * BLOCK_SIZE);
    uint8_t *packet = calloc(1, size);
    assert(packet);
    memcpy(packet, "YWM1", 4);
    packet[4] = roles;
    for (unsigned i = 0; i < roles; ++i) {
        uint8_t *entry = packet + 5 + i * entry_size;
        snprintf((char *)entry, 33, "material_%u", i);
        entry[33] = sprite_size;
        entry[34] = sprite_size >> 8;
        entry[35] = padded_portrait_size;
        entry[36] = padded_portrait_size >> 8;
        memcpy(entry + 37, sprite, sprite_size);
        uint8_t *png = entry + 37 + sprite_size;
        size_t iend = portrait_size - 12;
        memcpy(png, portrait, iend);
        memcpy(png + iend, chunk, chunk_size);
        memcpy(png + iend + chunk_size, portrait + iend, 12);
    }
    seed_materials(1, packet, size);
    free(packet);
    lv_free(sprite);
    lv_free(portrait);
    lv_free(chunk);

    static const uint8_t filler[BLOCK_SIZE - 16];
    unsigned files = 0;
    while (lfs_fs_size(&fs) < BLOCK_COUNT - 2 && files < BLOCK_COUNT) {
        char key[24];
        snprintf(key, sizeof(key), "other_%u", files++);
        assert(tal_kv_set(key, filler, sizeof(filler)) == OPRT_OK);
    }
    assert(lfs_fs_size(&fs) == BLOCK_COUNT - 2);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_remove("material_2") == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);

    WORLD_MATERIALS_T snapshot;
    assert(world_materials_open(&snapshot) == OPRT_OK && snapshot.count == roles - 1);
    assert(!world_materials_find(&snapshot, "material_2"));
    assert(world_materials_find(&snapshot, "material_1") && world_materials_find(&snapshot, "material_3"));
    world_materials_close(&snapshot);
    assert(world_materials_remove("material_2") == OPRT_NOT_FOUND);
    assert(world_materials_remove("material_4") == OPRT_OK);
    assert(lfs_unmount(&fs) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    assert(world_materials_open(&snapshot) == OPRT_OK && snapshot.count == roles - 2);
    assert(!world_materials_find(&snapshot, "material_2") && !world_materials_find(&snapshot, "material_4"));
    assert(world_materials_find(&snapshot, "material_3"));
    assert(snapshot.size == size + 8 - 2 * entry_size);
    assert(lfs_fs_size(&fs) < BLOCK_COUNT - 2);
    world_materials_close(&snapshot);
}

int main(void)
{
    memset(flash, 0xff, sizeof(flash));
    assert(lfs_format(&fs, &config) == 0 && lfs_mount(&fs, &config) == 0);
    assert(world_materials_init() == OPRT_OK);
    test_empty_save();
    test_old_saves();
    test_duplicate_characters();
    test_returned_character();
    test_portrait_save();
    test_recent_materials();
    test_result_persistence();
    test_full_save();
    test_material_delete_with_two_free_blocks();
    assert(lfs_unmount(&fs) == 0);
}
