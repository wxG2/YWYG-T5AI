#ifndef YWYG_WORLD_MATERIALS_H
#define YWYG_WORLD_MATERIALS_H

#include "world_save.h"

#define WORLD_MATERIAL_LIMIT 10
#define WORLD_MATERIAL_MAX_BYTES (20U * 1024U)

typedef struct {
    const char *id;
    const uint8_t *sprite;
    const uint8_t *portrait;
    const uint8_t *profile;
    uint16_t sprite_size;
    uint16_t portrait_size;
    uint16_t profile_size;
} WORLD_MATERIAL_T;

typedef struct {
    uint8_t *data;
    size_t size;
    unsigned count;
    unsigned version;
    WORLD_MATERIAL_T entries[WORLD_MATERIAL_LIMIT];
} WORLD_MATERIALS_T;

OPERATE_RET world_materials_init(void);
/* Persists a deletion, compacting the archive when space permits. */
OPERATE_RET world_materials_remove(const char *id);
/* Merge only the requested result from a receiver archive into the local archive. */
OPERATE_RET world_materials_save_result(const char *id, const uint8_t *packet, size_t size);
/* OPRT_OK owns a snapshot, OPRT_NOT_FOUND means no cache, other codes are read failures.
 * Always close the result. */
OPERATE_RET world_materials_open(WORLD_MATERIALS_T *materials);
void world_materials_close(WORLD_MATERIALS_T *materials);
const WORLD_MATERIAL_T *world_materials_find(const WORLD_MATERIALS_T *materials, const char *id);
/* Returns bounded, NUL-terminated display JSON. Release it with lv_free. */
char *world_materials_profile(const WORLD_MATERIAL_T *entry);
#endif
