#include "world_sync.h"
#include "camera_wifi_config.h"
#include "receiver_http.h"
#include "tal_api.h"
#include "tal_wifi.h"
#include <stdatomic.h>

#define WORLD_SYNC_HEARTBEAT_MS 2000
#define WORLD_SYNC_RETRY_MS 1000
#define WORLD_SYNC_TIMEOUT_MS 2500

_Static_assert(WORLD_CELL_COUNT <= 256, "World sync v1 encodes cells in one byte");
_Static_assert(WORLD_TILE_EDGE == WORLD_SPRITE_EDGE, "World sync v1 uses one frame size");

static atomic_uint s_pose = (WORLD_SPAWN_CELL << 8) | WORLD_DOWN;
static atomic_bool s_layout_dirty;
static atomic_bool s_ready;
static SEM_HANDLE s_wake;
static MUTEX_HANDLE s_save_lock;
static THREAD_HANDLE s_thread;

void world_sync_pose(unsigned cell, WORLD_DIRECTION_E facing)
{
    unsigned pose = (cell << 8) | facing;
    if (atomic_exchange(&s_pose, pose) != pose && atomic_load(&s_ready)) {
        tal_semaphore_post(s_wake);
    }
}

OPERATE_RET world_sync_save(WORLD_SAVE_T *world)
{
    /* The sync worker must see both alternating KV keys in the same save revision. */
    bool ready = atomic_load(&s_ready);
    if (ready) tal_mutex_lock(s_save_lock);
    OPERATE_RET result = world_save_write(world);
    if (result == OPRT_OK) atomic_store(&s_layout_dirty, true);
    if (ready) tal_mutex_unlock(s_save_lock);
    if (result == OPRT_OK && atomic_load(&s_ready)) tal_semaphore_post(s_wake);
    return result;
}

static bool write_snapshot(int fd, const WORLD_SAVE_T *world,
                           const WORLD_PLAYER_FRAME_T player[WORLD_DIRECTION_COUNT], uint32_t start)
{
    char terrain[WORLD_CELL_COUNT];
    for (unsigned cell = 0; cell < WORLD_CELL_COUNT; ++cell) terrain[cell] = world_cell_terrain(cell);
    if (!receiver_write(fd, terrain, sizeof(terrain), start, WORLD_SYNC_TIMEOUT_MS) ||
        !receiver_write(fd, world->cells, sizeof(world->cells), start, WORLD_SYNC_TIMEOUT_MS) ||
        !receiver_write(fd, player, WORLD_DIRECTION_COUNT * sizeof(*player), start, WORLD_SYNC_TIMEOUT_MS)) {
        return false;
    }

    uint32_t used = world_save_used_slots(world);
    for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
        if (!(used & (1U << slot))) continue;
        const WORLD_SPRITE_T *sprite = &world->sprites[slot];
        uint8_t count = sprite->animated ? 2 : 1;
        if (!receiver_write(fd, &count, sizeof(count), start, WORLD_SYNC_TIMEOUT_MS) ||
            !receiver_write(fd, world->character_ids[slot], CHARACTER_ID_LEN + 1, start, WORLD_SYNC_TIMEOUT_MS) ||
            !receiver_write(fd, sprite->frames, count * sizeof(sprite->frames[0]), start, WORLD_SYNC_TIMEOUT_MS)) {
            return false;
        }
    }
    return true;
}

static int send_world(int fd, uint32_t start, const WORLD_SAVE_T *world,
                      const WORLD_PLAYER_FRAME_T *player, uint32_t revision, unsigned pose)
{
    /* v1 wire header, independent of the Flash save format and struct padding. */
    const uint8_t wire[] = {
        'Y', 'W', 'G', '1', revision & 0xffU, (revision >> 8) & 0xffU,
        (revision >> 16) & 0xffU, revision >> 24,
        WORLD_COLS, WORLD_ROWS, WORLD_SPRITE_EDGE, pose >> 8, pose & 0xffU,
    };
    size_t size = sizeof(wire);
    if (world != NULL) {
        size += 2 * WORLD_CELL_COUNT + WORLD_DIRECTION_COUNT * sizeof(*player);
        uint32_t used = world_save_used_slots(world);
        for (unsigned slot = 0; slot < WORLD_ASSET_COUNT; ++slot) {
            if (!(used & (1U << slot))) continue;
            const WORLD_SPRITE_T *sprite = &world->sprites[slot];
            size += 1 + CHARACTER_ID_LEN + 1 + (sprite->animated ? 2 : 1) * sizeof(sprite->frames[0]);
        }
    }
    char header[256];
    int bytes = snprintf(header, sizeof(header), "POST /world/sync HTTP/1.0\r\nHost: " PHOTO_RECEIVER_IP
                         "\r\nContent-Type: application/octet-stream\r\nX-YWYG-World: 1"
                         "\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)size);
    if (bytes < 0 || (size_t)bytes >= sizeof(header)) return -1;
    int status = -1;
    if (receiver_write(fd, header, bytes, start, WORLD_SYNC_TIMEOUT_MS) &&
        receiver_write(fd, wire, sizeof(wire), start, WORLD_SYNC_TIMEOUT_MS) &&
        (world == NULL || write_snapshot(fd, world, player, start))) {
        char response[512];
        status = receiver_response(fd, response, sizeof(response), start, WORLD_SYNC_TIMEOUT_MS);
    }
    return status;
}

static int sync_snapshot(int fd, uint32_t start, uint32_t *revision, unsigned *pose)
{
    WORLD_SAVE_T *world = Malloc(sizeof(*world));
    WORLD_PLAYER_FRAME_T *player = Malloc(WORLD_DIRECTION_COUNT * sizeof(*player));
    int status = -1;
    if (world != NULL && player != NULL) {
        tal_mutex_lock(s_save_lock);
        OPERATE_RET result = world_save_load(world);
        *pose = atomic_load(&s_pose);
        tal_mutex_unlock(s_save_lock);
        if (result == OPRT_OK) {
            world_art_load_player(player);
            *revision = world->sequence;
            status = send_world(fd, start, world, player, *revision, *pose);
            if (status == 204) PR_NOTICE("World mirrored: save revision %u", (unsigned)*revision);
        }
    }
    if (player != NULL) Free(player);
    if (world != NULL) Free(world);
    return status;
}

static void sync_task(void *arg)
{
    (void)arg;
    uint32_t revision = 0;
    unsigned sent_pose = 0;
    uint32_t last_send = 0;
    bool needs_layout = true;
    for (;;) {
        WF_STATION_STAT_E wifi;
        if (tal_wifi_station_get_status(&wifi) != OPRT_OK || wifi != WSS_GOT_IP) {
            needs_layout = true;
            tal_system_sleep(WORLD_SYNC_RETRY_MS);
            continue;
        }
        if (atomic_exchange(&s_layout_dirty, false)) needs_layout = true;
        unsigned pose = atomic_load(&s_pose);
        uint32_t elapsed = (uint32_t)tal_system_get_millisecond() - last_send;
        if (!needs_layout && pose == sent_pose && elapsed < WORLD_SYNC_HEARTBEAT_MS) {
            tal_semaphore_wait(s_wake, WORLD_SYNC_HEARTBEAT_MS - elapsed);
            continue;
        }
        uint32_t start = (uint32_t)tal_system_get_millisecond();
        int fd = receiver_connect(start, WORLD_SYNC_TIMEOUT_MS);
        int status = -1;
        if (fd >= 0) {
            status = needs_layout ? sync_snapshot(fd, start, &revision, &pose) :
                                    send_world(fd, start, NULL, NULL, revision, pose);
            tal_net_close(fd);
        }
        if (status == 204) {
            sent_pose = pose;
            last_send = (uint32_t)tal_system_get_millisecond();
            needs_layout = false;
        } else if (status == 409 && !needs_layout) {
            needs_layout = true;
        } else {
            tal_system_sleep(WORLD_SYNC_RETRY_MS);
        }
    }
}

void world_sync_start(void)
{
    OPERATE_RET result = tal_mutex_create_init(&s_save_lock);
    if (result == OPRT_OK) {
        result = tal_semaphore_create_init(&s_wake, 0, 1);
        if (result == OPRT_OK) {
            THREAD_CFG_T config = {.thrdname = "world_sync", .stackDepth = 4096, .priority = THREAD_PRIO_2};
            result = tal_thread_create_and_start(&s_thread, NULL, NULL, sync_task, NULL, &config);
            if (result == OPRT_OK) {
                atomic_store(&s_ready, true);
                return;
            }
            tal_semaphore_release(s_wake);
        }
        tal_mutex_release(s_save_lock);
    }
    PR_WARN("World sync worker unavailable: %d", result);
}
