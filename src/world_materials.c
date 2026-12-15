#include "world_materials.h"
#include "crc32i.h"
#include "tal_kv.h"
#include "tal_log.h"
#include "tal_memory.h"
#include "tal_mutex.h"
#include "src/libs/lodepng/lodepng.h"
#include <string.h>

/* Provided by the TuyaOpen KV patch in this build. Free the read buffer with Free(). */
int tal_kv_get_psram(const char *key, uint8_t **value, size_t *length);
int tal_kv_set_psram(const char *key, const uint8_t *value, size_t length);
int tal_kv_get_attr(const char *key, uint8_t type, void *value, size_t length);
int tal_kv_set_attr(const char *key, uint8_t type, const void *value, size_t length);

#define PACK_HEADER_SIZE 5
#define ENTRY_ID_SIZE (CHARACTER_ID_LEN + 1)
#define ENTRY_HEADER_SIZE (ENTRY_ID_SIZE + 4)
#define FLASH_HEADER_SIZE (2 * sizeof(uint32_t))
#define PROFILE_MAX_BYTES (6U * 1024U)
#define ARCHIVE_DELETIONS_ATTR 0x59

static const char *const s_keys[] = {"ywyg_materials0", "ywyg_materials1"};
static MUTEX_HANDLE s_lock;
static uint32_t s_sequence;
static uint32_t s_revision;
static OPERATE_RET s_open_error;

static uint32_t checksum(const uint8_t *data, size_t size)
{
    return hash_crc32i_finish(hash_crc32i_update(hash_crc32i_init(), data, size));
}

const WORLD_MATERIAL_T *world_materials_find(const WORLD_MATERIALS_T *materials, const char *id)
{
    for (unsigned i = 0; i < materials->count; ++i) {
        if (!strcmp(id, materials->entries[i].id)) return &materials->entries[i];
    }
    return NULL;
}

static unsigned indexed_height(const uint8_t *png, size_t size, unsigned width)
{
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned w, h;
    unsigned error = lodepng_inspect(&w, &h, &state, png, size);
    bool indexed = !error && w == width && state.info_png.color.colortype == LCT_PALETTE &&
                   !state.info_png.interlace_method;
    lodepng_state_cleanup(&state);
    return indexed ? h : 0;
}

/* YWM1 carries the two PNGs. YWM2 adds one length and a zlib-compressed card profile. */
static bool parse_pack(WORLD_MATERIALS_T *materials, const uint8_t *data, size_t size)
{
    if (!data || size < PACK_HEADER_SIZE || size > WORLD_MATERIAL_MAX_BYTES || memcmp(data, "YWM", 3) ||
        (data[3] != '1' && data[3] != '2') ||
        data[4] > WORLD_MATERIAL_LIMIT) return false;

    bool with_profile = data[3] == '2';
    size_t header_size = ENTRY_HEADER_SIZE + (with_profile ? 2 : 0);
    const uint8_t *entry = data + PACK_HEADER_SIZE;
    size_t remaining = size - PACK_HEADER_SIZE;
    for (unsigned i = 0; i < data[4]; ++i) {
        if (remaining < header_size || entry[ENTRY_ID_SIZE - 1] != 0) return false;
        const char *id = (const char *)entry;
        if (!character_id_valid(id) || world_materials_find(materials, id)) return false;
        uint16_t sprite_size = entry[ENTRY_ID_SIZE] | (entry[ENTRY_ID_SIZE + 1] << 8);
        uint16_t portrait_size = entry[ENTRY_ID_SIZE + 2] | (entry[ENTRY_ID_SIZE + 3] << 8);
        uint16_t profile_size = with_profile ? entry[ENTRY_HEADER_SIZE] | (entry[ENTRY_HEADER_SIZE + 1] << 8) : 0;
        if (with_profile && (profile_size < 8 || profile_size > PROFILE_MAX_BYTES)) return false;
        size_t payload_size = (size_t)sprite_size + portrait_size + profile_size;
        if (payload_size > remaining - header_size) return false;
        const uint8_t *sprite = entry + header_size;
        const uint8_t *portrait = sprite + sprite_size;
        unsigned card_height = indexed_height(portrait, portrait_size, 64);
        unsigned sprite_height = indexed_height(sprite, sprite_size, 64);
        bool static_sprite = sprite_height == 64 || indexed_height(sprite, sprite_size, 32) == 32;
        if (!((card_height == 64 && static_sprite) || (card_height == 128 && sprite_height == 32))) {
            return false;
        }
        materials->entries[materials->count++] = (WORLD_MATERIAL_T){
            .id = id, .sprite = sprite, .portrait = portrait,
            .sprite_size = sprite_size, .portrait_size = portrait_size,
            .profile = with_profile ? portrait + portrait_size : NULL,
            .profile_size = profile_size,
        };
        entry += header_size + payload_size;
        remaining -= header_size + payload_size;
    }
    materials->version = data[3] - '0';
    return remaining == 0;
}

char *world_materials_profile(const WORLD_MATERIAL_T *entry)
{
    if (!entry || !entry->profile_size) return NULL;
    unsigned char *data = NULL;
    size_t size = 0;
    LodePNGDecompressSettings settings = lodepng_default_decompress_settings;
    settings.max_output_size = PROFILE_MAX_BYTES;
    if (lodepng_zlib_decompress(&data, &size, entry->profile, entry->profile_size, &settings) ||
        size <= 1 || size > PROFILE_MAX_BYTES || data[size - 1] || memchr(data, 0, size - 1)) {
        lv_free(data);
        return NULL;
    }
    return (char *)data;
}

static OPERATE_RET open_slot(unsigned slot, WORLD_MATERIALS_T *materials, uint32_t header[2])
{
    size_t size;
    uint8_t *data;
    OPERATE_RET result = tal_kv_get_psram(s_keys[slot], &data, &size);
    if (result != OPRT_OK) return result;
    result = OPRT_INVALID_PARM;
    if (size >= FLASH_HEADER_SIZE) {
        memcpy(header, data, FLASH_HEADER_SIZE);
        const uint8_t *packet = data + FLASH_HEADER_SIZE;
        size_t length = size - FLASH_HEADER_SIZE;
        if (header[0] && length <= WORLD_MATERIAL_MAX_BYTES) {
            if (header[1] != checksum(packet, length)) {
                result = OPRT_CRC32_FAILED;
            } else if (parse_pack(materials, packet, length)) {
                materials->data = data;
                materials->size = size;
                return OPRT_OK;
            }
        }
    }
    Free(data);
    *materials = (WORLD_MATERIALS_T){0};
    return result;
}

OPERATE_RET world_materials_init(void)
{
    if (!s_lock) {
        OPERATE_RET result = tal_mutex_create_init(&s_lock);
        if (result != OPRT_OK) {
            s_open_error = result;
            return result;
        }
    }

    s_sequence = 0;
    s_revision = 0;
    s_open_error = OPRT_OK;
    for (unsigned i = 0; i < 2; ++i) {
        WORLD_MATERIALS_T materials = {0};
        uint32_t header[2];
        OPERATE_RET result = open_slot(i, &materials, header);
        if (result == OPRT_OK && header[0] > s_sequence) {
            s_sequence = header[0];
            s_revision = header[1];
        } else if (result != OPRT_OK && result != OPRT_NOT_FOUND) {
            s_open_error = result;
            PR_WARN("World materials probe failed: slot=%u result=%d", i, result);
        }
        world_materials_close(&materials);
    }
    return OPRT_OK;
}

static OPERATE_RET open_active(WORLD_MATERIALS_T *materials, uint32_t *deleted)
{
    *deleted = 0;
    OPERATE_RET result = s_open_error;
    if (s_sequence) {
        unsigned slot = s_sequence % 2U;
        uint32_t header[2];
        result = open_slot(slot, materials, header);
        if (result == OPRT_OK && (header[0] != s_sequence || header[1] != s_revision)) {
            result = OPRT_KVS_RD_FAIL;
        }
        if (result == OPRT_OK && materials->count) {
            uint32_t record[3];
            OPERATE_RET read = tal_kv_get_attr(s_keys[slot], ARCHIVE_DELETIONS_ATTR, record, sizeof(record));
            if (read != OPRT_OK && read != OPRT_NOT_FOUND) {
                result = read;
            } else if (read == OPRT_OK && record[0] == s_sequence && record[1] == s_revision) {
                if (record[2] >> materials->count) result = OPRT_KVS_RD_FAIL;
                else *deleted = record[2];
            }
        }
        if (result != OPRT_OK) {
            PR_WARN("World materials read failed: slot=%u revision=%08lx result=%d",
                    slot, (unsigned long)s_revision, result);
            world_materials_close(materials);
            if (result == OPRT_NOT_FOUND) result = OPRT_KVS_RD_FAIL;
        } else if (materials->count == 0) {
            world_materials_close(materials);
            result = OPRT_NOT_FOUND;
        }
    } else if (result == OPRT_OK) {
        result = OPRT_NOT_FOUND;
    }
    return result;
}

OPERATE_RET world_materials_open(WORLD_MATERIALS_T *materials)
{
    *materials = (WORLD_MATERIALS_T){0};
    if (s_lock) tal_mutex_lock(s_lock);
    uint32_t deleted;
    OPERATE_RET result = open_active(materials, &deleted);
    if (result == OPRT_OK && deleted) {
        unsigned count = 0;
        for (unsigned i = 0; i < materials->count; ++i) {
            if (!(deleted & (1U << i))) materials->entries[count++] = materials->entries[i];
        }
        materials->count = count;
        if (!count) {
            world_materials_close(materials);
            result = OPRT_NOT_FOUND;
        }
    }
    if (s_lock) tal_mutex_unlock(s_lock);
    return result;
}

/* The caller holds the archive lock. The previous record survives every failed write. */
static OPERATE_RET commit_archive(uint8_t *record, size_t size)
{
    if (s_open_error != OPRT_OK && s_open_error != OPRT_CRC32_FAILED &&
        s_open_error != OPRT_INVALID_PARM) return s_open_error;
    if (s_sequence == UINT32_MAX) return OPRT_KVS_WR_FAIL;

    uint32_t header[] = {s_sequence + 1, checksum(record + FLASH_HEADER_SIZE, size - FLASH_HEADER_SIZE)};
    memcpy(record, header, FLASH_HEADER_SIZE);
    unsigned old_slot = s_sequence % 2U;
    unsigned slot = 1U - old_slot;
    tal_kv_del(s_keys[slot]);
    OPERATE_RET result = tal_kv_set_psram(s_keys[slot], record, size);
    if (result == OPRT_OK) {
        if (s_sequence && tal_kv_del(s_keys[old_slot]) != OPRT_OK) {
            PR_WARN("Could not reclaim previous World materials archive");
        }
        s_sequence = header[0];
        s_revision = header[1];
        s_open_error = OPRT_OK;
    } else {
        tal_kv_del(s_keys[slot]);
    }
    return result;
}

static OPERATE_RET commit_removal(WORLD_MATERIALS_T *materials, uint32_t deleted)
{
    uint8_t *record = materials->data;
    uint8_t *packet = record + FLASH_HEADER_SIZE;
    uint8_t *write = packet + PACK_HEADER_SIZE;
    packet[4] = 0;
    for (unsigned i = 0; i < materials->count; ++i) {
        if (deleted & (1U << i)) continue;
        const WORLD_MATERIAL_T *entry = &materials->entries[i];
        const uint8_t *start = (const uint8_t *)entry->id;
        const uint8_t *end = entry->portrait + entry->portrait_size + entry->profile_size;
        size_t length = end - start;
        memmove(write, start, length);
        write += length;
        ++packet[4];
    }
    OPERATE_RET result = commit_archive(record, write - record);
    if (result == OPRT_FILE_IS_FULL) {
        /* LittleFS commits this small attribute with directory metadata. The next
         * deletion can reclaim the marked entries together if the new pack fits. */
        const uint32_t pending[] = {s_sequence, s_revision, deleted};
        result = tal_kv_set_attr(s_keys[s_sequence % 2U], ARCHIVE_DELETIONS_ATTR, pending, sizeof(pending));
        if (result == OPRT_OK) PR_NOTICE("World material deleted; archive compaction pending");
    }
    return result;
}

OPERATE_RET world_materials_remove(const char *id)
{
    if (!character_id_valid(id)) return OPRT_INVALID_PARM;
    if (!s_lock) return s_open_error != OPRT_OK ? s_open_error : OPRT_RESOURCE_NOT_READY;

    WORLD_MATERIALS_T materials = {0};
    tal_mutex_lock(s_lock);
    if (s_open_error != OPRT_OK && s_open_error != OPRT_CRC32_FAILED &&
        s_open_error != OPRT_INVALID_PARM) {
        /* The unreadable key may contain a newer archive than the readable one. */
        tal_mutex_unlock(s_lock);
        return s_open_error;
    }
    uint32_t deleted;
    OPERATE_RET result = open_active(&materials, &deleted);
    if (result == OPRT_OK) {
        const WORLD_MATERIAL_T *entry = world_materials_find(&materials, id);
        if (!entry) {
            result = OPRT_NOT_FOUND;
        } else {
            uint32_t bit = 1U << (entry - materials.entries);
            if (deleted & bit) result = OPRT_NOT_FOUND;
            else if (s_sequence == UINT32_MAX) result = OPRT_KVS_WR_FAIL;
            else result = commit_removal(&materials, deleted | bit);
        }
    }
    world_materials_close(&materials);
    tal_mutex_unlock(s_lock);
    return result;
}

static size_t append_entry(uint8_t *out, size_t capacity, const WORLD_MATERIAL_T *entry, bool with_profiles)
{
    /* Upgrading YWM1 preserves its online profile fallback. This is zlib("null\0"). */
    static const uint8_t absent_profile[] = {0x78, 0x9c, 0xcb, 0x2b, 0xcd, 0xc9, 0x61, 0, 0, 6, 0x1b, 1, 0xbc};
    const uint8_t *start = (const uint8_t *)entry->id;
    size_t bytes = entry->portrait + entry->portrait_size + entry->profile_size - start;
    bool upgrade = with_profiles && !entry->profile_size;
    size_t added = upgrade ? 2 + sizeof(absent_profile) : 0;
    if (bytes + added > capacity) return 0;
    if (upgrade) {
        memcpy(out, start, ENTRY_HEADER_SIZE);
        out[ENTRY_HEADER_SIZE] = sizeof(absent_profile);
        out[ENTRY_HEADER_SIZE + 1] = 0;
        memcpy(out + ENTRY_HEADER_SIZE + 2, entry->sprite, bytes - ENTRY_HEADER_SIZE);
        memcpy(out + bytes + 2, absent_profile, sizeof(absent_profile));
    } else {
        memcpy(out, start, bytes);
    }
    return bytes + added;
}

OPERATE_RET world_materials_save_result(const char *id, const uint8_t *packet, size_t size)
{
    if (!character_id_valid(id)) return OPRT_INVALID_PARM;
    if (!s_lock) return OPRT_RESOURCE_NOT_READY;
    WORLD_MATERIALS_T incoming = {0};
    if (!parse_pack(&incoming, packet, size)) return OPRT_INVALID_PARM;
    const WORLD_MATERIAL_T *entry = world_materials_find(&incoming, id);
    if (!entry) return OPRT_NOT_FOUND;

    WORLD_MATERIALS_T current = {0};
    tal_mutex_lock(s_lock);
    uint32_t deleted;
    OPERATE_RET result = open_active(&current, &deleted);
    if (result == OPRT_OK || result == OPRT_NOT_FOUND) {
        const WORLD_MATERIAL_T *existing = world_materials_find(&current, id);
        if (existing && !(deleted & (1U << (existing - current.entries)))) {
            result = OPRT_OK;
        } else {
            uint8_t *record = Malloc(FLASH_HEADER_SIZE + WORLD_MATERIAL_MAX_BYTES);
            if (record) {
                uint8_t *merged = record + FLASH_HEADER_SIZE;
                bool profiles = incoming.version == 2 || current.version == 2;
                memcpy(merged, profiles ? "YWM2\1" : "YWM1\1", PACK_HEADER_SIZE);
                size_t cursor = PACK_HEADER_SIZE;
                size_t first = append_entry(merged + cursor, WORLD_MATERIAL_MAX_BYTES - cursor, entry, profiles);
                if (first) {
                    cursor += first;
                    for (unsigned i = 0; i < current.count && merged[4] < WORLD_MATERIAL_LIMIT; ++i) {
                        if ((deleted & (1U << i)) || &current.entries[i] == existing) continue;
                        size_t copied = append_entry(merged + cursor, WORLD_MATERIAL_MAX_BYTES - cursor,
                                                     &current.entries[i], profiles);
                        if (!copied) break;
                        cursor += copied;
                        ++merged[4];
                    }
                    result = commit_archive(record, FLASH_HEADER_SIZE + cursor);
                } else {
                    result = OPRT_FILE_IS_FULL;
                }
                Free(record);
            } else {
                result = OPRT_MALLOC_FAILED;
            }
        }
    }
    world_materials_close(&current);
    tal_mutex_unlock(s_lock);
    return result;
}

void world_materials_close(WORLD_MATERIALS_T *materials)
{
    if (materials->data) Free(materials->data);
    *materials = (WORLD_MATERIALS_T){0};
}
