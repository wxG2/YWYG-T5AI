#include "photo_spool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tal_system.h"
#include "tkl_flash.h"

#define CACHE_SIZE 256
#define STAGING_FILE "staging"

static lfs_t s_lfs;
static struct lfs_config s_config;
static uint32_t s_flash_base;
static uint8_t s_read_cache[CACHE_SIZE];
static uint8_t s_write_cache[CACHE_SIZE];
static uint8_t s_lookahead[8];
static bool s_ready;
static PHOTO_SPOOL_ENTRY_T s_entries[PHOTO_SPOOL_CAPACITY];
static unsigned s_count;
static const char s_hex[] = "0123456789abcdef";

static int flash_read(const struct lfs_config *cfg, lfs_block_t block, lfs_off_t off,
                      void *data, lfs_size_t length)
{
    return tkl_flash_read(s_flash_base + block * cfg->block_size + off, data, length) == OPRT_OK ?
           0 : LFS_ERR_IO;
}

static int flash_write(const struct lfs_config *cfg, lfs_block_t block, lfs_off_t off,
                       const void *data, lfs_size_t length)
{
    return tkl_flash_write(s_flash_base + block * cfg->block_size + off, data, length) == OPRT_OK ?
           0 : LFS_ERR_IO;
}

static int flash_erase(const struct lfs_config *cfg, lfs_block_t block)
{
    return tkl_flash_erase(s_flash_base + block * cfg->block_size, cfg->block_size) == OPRT_OK ?
           0 : LFS_ERR_IO;
}

static int flash_sync(const struct lfs_config *cfg)
{
    (void)cfg;
    /* T5 flash writes and erases complete synchronously. */
    return 0;
}

static bool flash_is_erased(void)
{
    uint8_t data[CACHE_SIZE];
    for (lfs_block_t block = 0; block < s_config.block_count; ++block) {
        for (lfs_off_t off = 0; off < s_config.block_size; off += sizeof(data)) {
            if (flash_read(&s_config, block, off, data, sizeof(data)) != 0) return false;
            for (size_t i = 0; i < sizeof(data); ++i) {
                if (data[i] != 0xff) return false;
            }
        }
    }
    return true;
}

static int recover_entries(void)
{
    int rc = lfs_remove(&s_lfs, STAGING_FILE);
    if (rc < 0 && rc != LFS_ERR_NOENT) return rc;

    lfs_dir_t dir;
    rc = lfs_dir_open(&s_lfs, &dir, "/");
    if (rc < 0) return rc;
    struct lfs_info info;
    while ((rc = lfs_dir_read(&s_lfs, &dir, &info)) > 0) {
        if (info.type == LFS_TYPE_DIR && (!strcmp(info.name, ".") || !strcmp(info.name, ".."))) continue;
        if (s_count == PHOTO_SPOOL_CAPACITY || info.type != LFS_TYPE_REG || info.size < 4 ||
            strspn(info.name, s_hex) != PHOTO_SPOOL_ID_OFFSET - 1 ||
            info.name[PHOTO_SPOOL_ID_OFFSET - 1] != '_' ||
            strlen(info.name + PHOTO_SPOOL_ID_OFFSET) != PHOTO_ID_LENGTH ||
            strspn(info.name + PHOTO_SPOOL_ID_OFFSET, s_hex) != PHOTO_ID_LENGTH) {
            rc = LFS_ERR_CORRUPT;
            break;
        }
        unsigned index = s_count++;
        while (index > 0 && strcmp(s_entries[index - 1].name, info.name) > 0) {
            s_entries[index] = s_entries[index - 1];
            --index;
        }
        memcpy(s_entries[index].name, info.name, sizeof(s_entries[index].name));
        s_entries[index].length = info.size;
    }
    int close_rc = lfs_dir_close(&s_lfs, &dir);
    return rc < 0 ? rc : close_rc;
}

int photo_spool_init(void)
{
    /* The T5's reserved user partition keeps photos away from World and pairing KV. */
    TUYA_FLASH_BASE_INFO_T info = {0};
    if (tkl_flash_get_one_type_info(TUYA_FLASH_TYPE_USER0, &info) != OPRT_OK ||
        info.partition_num != 1) return LFS_ERR_IO;
    uint32_t block_size = info.partition[0].block_size;
    if (block_size == 0 || block_size % CACHE_SIZE || info.partition[0].size % block_size ||
        info.partition[0].size / block_size < 4 || info.partition[0].start_addr % block_size) {
        return LFS_ERR_INVAL;
    }

    s_flash_base = info.partition[0].start_addr;
    s_config = (struct lfs_config){
        .read = flash_read, .prog = flash_write, .erase = flash_erase, .sync = flash_sync,
        .read_size = 16, .prog_size = 16, .cache_size = CACHE_SIZE,
        .block_size = block_size, .block_count = info.partition[0].size / block_size,
        .lookahead_size = sizeof(s_lookahead), .block_cycles = 500,
        .read_buffer = s_read_cache, .prog_buffer = s_write_cache, .lookahead_buffer = s_lookahead,
    };
    int rc = lfs_mount(&s_lfs, &s_config);
    if (rc == LFS_ERR_CORRUPT && flash_is_erased()) {
        rc = lfs_format(&s_lfs, &s_config);
        if (rc == 0) rc = lfs_mount(&s_lfs, &s_config);
    }
    if (rc < 0) return rc;

    rc = recover_entries();
    if (rc < 0) lfs_unmount(&s_lfs);
    s_ready = rc == 0;
    return rc;
}

int photo_spool_enqueue(const uint8_t *jpeg, uint32_t length)
{
    if (!s_ready) return LFS_ERR_IO;
    if (!jpeg || length < 4 || jpeg[0] != 0xff || jpeg[1] != 0xd8 ||
        jpeg[length - 2] != 0xff || jpeg[length - 1] != 0xd9) return LFS_ERR_INVAL;
    if (s_count == PHOTO_SPOOL_CAPACITY) return LFS_ERR_NOSPC;

    uint32_t sequence = s_count ? strtoul(s_entries[s_count - 1].name, NULL, 16) : 0;
    if (sequence == UINT32_MAX) return LFS_ERR_NOSPC;
    PHOTO_SPOOL_ENTRY_T entry = {.length = length};
    snprintf(entry.name, sizeof(entry.name), "%08lx_", (unsigned long)(sequence + 1));
    for (unsigned i = PHOTO_SPOOL_ID_OFFSET; i < sizeof(entry.name) - 1; i += 2) {
        unsigned byte = (unsigned)tal_system_get_random(256) & 0xff;
        entry.name[i] = s_hex[byte >> 4];
        entry.name[i + 1] = s_hex[byte & 0x0f];
    }

    lfs_file_t file;
    int rc = lfs_file_open(&s_lfs, &file, STAGING_FILE, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (rc < 0) return rc;
    lfs_ssize_t written = lfs_file_write(&s_lfs, &file, jpeg, length);
    rc = lfs_file_close(&s_lfs, &file);
    if (written != (lfs_ssize_t)length) rc = written < 0 ? written : LFS_ERR_IO;
    if (rc == 0) rc = lfs_rename(&s_lfs, STAGING_FILE, entry.name);
    if (rc < 0) {
        lfs_remove(&s_lfs, STAGING_FILE);
        return rc;
    }
    s_entries[s_count++] = entry;
    return 0;
}

const PHOTO_SPOOL_ENTRY_T *photo_spool_head(void)
{
    return s_ready && s_count ? &s_entries[0] : NULL;
}

int photo_spool_open(lfs_file_t *file)
{
    const PHOTO_SPOOL_ENTRY_T *head = photo_spool_head();
    return head ? lfs_file_open(&s_lfs, file, head->name, LFS_O_RDONLY) : LFS_ERR_NOENT;
}

lfs_ssize_t photo_spool_read(lfs_file_t *file, uint8_t *data, lfs_size_t length)
{
    return lfs_file_read(&s_lfs, file, data, length);
}

int photo_spool_close(lfs_file_t *file)
{
    return lfs_file_close(&s_lfs, file);
}

int photo_spool_remove(void)
{
    const PHOTO_SPOOL_ENTRY_T *head = photo_spool_head();
    if (!head) return LFS_ERR_NOENT;
    int rc = lfs_remove(&s_lfs, head->name);
    if (rc == 0) {
        --s_count;
        memmove(s_entries, s_entries + 1, s_count * sizeof(*s_entries));
    }
    return rc;
}
