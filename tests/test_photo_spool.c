/* Host test using TuyaOpen's LittleFS and a file-backed T5 flash partition.
 * Run seed, recover, interrupt, then verify against the same flash image.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "photo_spool.h"
#include "tkl_flash.h"

#define FLASH_BLOCK 4096
#define FLASH_SIZE (60 * 1024)

static FILE *flash;
static unsigned writes_until_power_loss;

OPERATE_RET tkl_flash_get_one_type_info(TUYA_FLASH_TYPE_E type, TUYA_FLASH_BASE_INFO_T *info)
{
    assert(type == TUYA_FLASH_TYPE_USER0);
    info->partition_num = 1;
    info->partition[0].start_addr = 0;
    info->partition[0].size = FLASH_SIZE;
    info->partition[0].block_size = FLASH_BLOCK;
    return OPRT_OK;
}

OPERATE_RET tkl_flash_read(uint32_t addr, uint8_t *data, uint32_t size)
{
    assert(addr + size <= FLASH_SIZE);
    assert(fseek(flash, addr, SEEK_SET) == 0);
    assert(fread(data, 1, size, flash) == size);
    return OPRT_OK;
}

OPERATE_RET tkl_flash_write(uint32_t addr, const uint8_t *data, uint32_t size)
{
    assert(addr + size <= FLASH_SIZE);
    assert(fseek(flash, addr, SEEK_SET) == 0);
    assert(fwrite(data, 1, size, flash) == size);
    assert(fflush(flash) == 0);
    if (writes_until_power_loss && --writes_until_power_loss == 0) exit(0);
    return OPRT_OK;
}

OPERATE_RET tkl_flash_erase(uint32_t addr, uint32_t size)
{
    uint8_t erased[FLASH_BLOCK];
    assert(size == sizeof(erased) && addr % FLASH_BLOCK == 0);
    memset(erased, 0xff, sizeof(erased));
    return tkl_flash_write(addr, erased, size);
}

int tal_system_get_random(uint32_t range)
{
    static unsigned next_byte;
    return next_byte++ % range;
}

static void expect_head(uint8_t value, const char *expected_id)
{
    const PHOTO_SPOOL_ENTRY_T *head = photo_spool_head();
    assert(head != NULL && head->length == 12000);
    if (expected_id) assert(strcmp(head->name + PHOTO_SPOOL_ID_OFFSET, expected_id) == 0);
    lfs_file_t file;
    assert(photo_spool_open(&file) == 0);
    uint8_t chunk[800];
    for (unsigned offset = 0; offset < head->length; offset += sizeof(chunk)) {
        assert(photo_spool_read(&file, chunk, sizeof(chunk)) == (int)sizeof(chunk));
        for (unsigned i = 0; i < sizeof(chunk); ++i) {
            unsigned pos = offset + i;
            uint8_t expected = pos == 1 ? 0xd8 : pos == head->length - 1 ? 0xd9 :
                               pos == 0 || pos == head->length - 2 ? 0xff : value;
            assert(chunk[i] == expected);
        }
    }
    assert(photo_spool_close(&file) == 0);
}

static void make_jpeg(uint8_t *jpeg, size_t size, uint8_t fill)
{
    memset(jpeg, fill, size);
    jpeg[0] = jpeg[size - 2] = 0xff;
    jpeg[1] = 0xd8;
    jpeg[size - 1] = 0xd9;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    bool seed = strcmp(argv[1], "seed") == 0;
    flash = fopen(argv[2], seed ? "w+b" : "r+b");
    assert(flash != NULL);
    if (seed) {
        for (unsigned addr = 0; addr < FLASH_SIZE; addr += FLASH_BLOCK) {
            assert(tkl_flash_erase(addr, FLASH_BLOCK) == OPRT_OK);
        }
    }
    assert(photo_spool_init() == 0);
    static uint8_t jpeg[30000];
    if (seed) {
        for (unsigned i = 1; i <= 3; ++i) {
            make_jpeg(jpeg, 12000, i);
            assert(photo_spool_enqueue(jpeg, 12000) == 0);
        }
        assert(photo_spool_enqueue(jpeg, 12000) == LFS_ERR_NOSPC);
    } else if (strcmp(argv[1], "recover") == 0) {
        expect_head(1, "000102030405060708090a0b0c0d0e0f");
        assert(photo_spool_remove() == 0);
        make_jpeg(jpeg, sizeof(jpeg), 4);
        assert(photo_spool_enqueue(jpeg, sizeof(jpeg)) == LFS_ERR_NOSPC);
        expect_head(2, "101112131415161718191a1b1c1d1e1f");
    } else if (strcmp(argv[1], "interrupt") == 0) {
        make_jpeg(jpeg, 12000, 4);
        writes_until_power_loss = 3;
        photo_spool_enqueue(jpeg, 12000);
        abort();
    } else {
        expect_head(2, "101112131415161718191a1b1c1d1e1f");
        assert(photo_spool_remove() == 0);
        expect_head(3, "202122232425262728292a2b2c2d2e2f");
        assert(photo_spool_remove() == 0);
        assert(photo_spool_head() == NULL);
    }
    fclose(flash);
    return 0;
}
