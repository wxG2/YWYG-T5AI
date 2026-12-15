/**
 * @file example_album.c
 * @brief Album management: save, trim, and browse photos using scan iterator
 * @version 0.3
 * @copyright Copyright (c) 2021-2025 Tuya Inc. All Rights Reserved.
 */

#include "example_album.h"
#include "image_album_scan.h"
#include "image_album_thumb.h"
#include "tal_api.h"
#include "character_id.h"

/* ---------------------------------------------------------------------------
 * File scope variables
 * --------------------------------------------------------------------------- */
static IMAGE_ALBUM_HANDLE      s_album_hdl    = NULL;
static IMAGE_ALBUM_SCAN_HANDLE s_scan_hdl     = NULL;
static uint32_t                s_browse_total  = 0;
static int32_t                 s_browse_index  = -1;
static uint32_t                s_save_serial;

#if defined(ENABLE_IMAGE_ALBUM_STORAGE_SD) && (ENABLE_IMAGE_ALBUM_STORAGE_SD)
#define ALBUM_BACKEND IMAGE_ALBUM_STORAGE_TP_SD
#else
#define ALBUM_BACKEND IMAGE_ALBUM_STORAGE_TP_MEMORY
#endif

/* ---------------------------------------------------------------------------
 * Function implementations
 * --------------------------------------------------------------------------- */

/**
 * @brief Initialize image album with memory storage
 * @return OPRT_OK on success
 */
OPERATE_RET example_album_init(void)
{
    IMAGE_ALBUM_INIT_CFG_T cfg = {
        .storage_mask = IMAGE_ALBUM_STORAGE_TP_ALL,

#if defined(ENABLE_IMAGE_ALBUM_STORAGE_SD) && (ENABLE_IMAGE_ALBUM_STORAGE_SD)
        .recover_tp   = IMAGE_ALBUM_STORAGE_TP_SD,
#else 
        .recover_tp   = 0,      
#endif
    };

    return image_album_init(EXAMPLE_ALBUM_NAME, &cfg, &s_album_hdl);
}

/**
 * @brief Delete oldest images when album exceeds max count
 * @return none
 */
static void __trim_oldest(void)
{
    uint32_t count = 0;

    if (OPRT_OK != image_album_get_committed_count(s_album_hdl, &count)) {
        return;
    }

    while (count > EXAMPLE_ALBUM_MAX_PHOTOS) {
        ALBUM_IMAGE_ITEM_T oldest;
        memset(&oldest, 0, sizeof(ALBUM_IMAGE_ITEM_T));
        if (OPRT_OK != image_album_get_next_item(s_album_hdl, NULL,
                                                  ALBUM_BACKEND, &oldest)) {
            break;
        }
        if (image_album_delete(s_album_hdl, oldest.filename) != OPRT_OK) {
            break;
        }
        count--;
    }
}

/**
 * @brief Save a JPEG photo to the album, auto-trim oldest if full
 * @param[in] jpeg_data JPEG file bytes
 * @param[in] jpeg_len JPEG data length
 * @return OPRT_OK on success
 */
static OPERATE_RET __save_image(uint8_t *data, uint32_t len, ALBUM_IMAGE_FORMAT_E format,
                                const char *prefix, const char *character_id)
{
    OPERATE_RET rt = OPRT_OK;

    if (data == NULL || len == 0 || s_album_hdl == NULL) {
        return OPRT_INVALID_PARM;
    }

    char filename[ALBUM_FILENAME_MAX_LEN] = {0};
    SYS_TICK_T ts = tal_time_get_posix_ms();
    if (character_id && character_id_valid(character_id))
        snprintf(filename, sizeof(filename), "c_%s.%s", character_id, format == ALBUM_IMAGE_FORMAT_PNG ? "png" : "jpeg");
    else if (character_id) return OPRT_INVALID_PARM;
    else
        snprintf(filename, sizeof(filename), "%s_%llu_%u.%s", prefix, ts,
                 (unsigned)++s_save_serial, format == ALBUM_IMAGE_FORMAT_PNG ? "png" : "jpeg");

    ALBUM_IMAGE_SAVE_INFO_T info = {
        .filename  = filename,
        .format    = format,
        .file_data = data,
        .file_size = len,
        .timestamp = ts,
    };

    rt = image_album_save(s_album_hdl, &info);
    if (rt != OPRT_OK) {
        PR_ERR("album save failed, rt=%d", rt);
        return rt;
    }

    __trim_oldest();

    PR_NOTICE("photo saved: %s (%u bytes)", filename, len);

    return OPRT_OK;
}

OPERATE_RET example_album_save_photo(uint8_t *jpeg_data, uint32_t jpeg_len)
{
    return __save_image(jpeg_data, jpeg_len, ALBUM_IMAGE_FORMAT_JPEG, "pic", NULL);
}

OPERATE_RET example_album_save_result(uint8_t *data, uint32_t len, ALBUM_IMAGE_FORMAT_E format)
{
    return __save_image(data, len, format, "result", NULL);
}

OPERATE_RET example_album_save_character(uint8_t *data, uint32_t len, ALBUM_IMAGE_FORMAT_E format,
                                          const char *character_id)
{
    if (!character_id) return OPRT_INVALID_PARM;
    return __save_image(data, len, format, "character", character_id);
}

static void __copy_item(const ALBUM_IMAGE_ITEM_T *item, EXAMPLE_ALBUM_PHOTO_T *photo)
{
    memset(photo, 0, sizeof(*photo));
    snprintf(photo->name, sizeof(photo->name), "%s", item->filename);
    photo->width = item->attr.width;
    photo->height = item->attr.height;
    photo->file_size = item->attr.file_size;
    photo->format = item->attr.format;
}

OPERATE_RET example_album_list(EXAMPLE_ALBUM_PHOTO_T *photos, uint32_t capacity, uint32_t *count)
{
    IMAGE_ALBUM_SCAN_HANDLE scan;
    *count = 0;
    OPERATE_RET rt = image_album_scan_init(EXAMPLE_ALBUM_NAME, ALBUM_BACKEND, &scan);
    if (rt != OPRT_OK) {
        return rt;
    }

    const IMAGE_ALBUM_SORT_OPT_T sort = {
        .key = IMAGE_ALBUM_SORT_SAVE_SEQ, .order = IMAGE_ALBUM_SORT_DESC,
    };
    rt = image_album_scan_set_sort(scan, &sort);
    if (rt == OPRT_OK) {
        ALBUM_IMAGE_ITEM_T item;
        while (*count < capacity && image_album_scan_next(scan, &item) == OPRT_OK) {
            __copy_item(&item, &photos[*count]);
            ++*count;
        }
    }
    image_album_scan_deinit(scan);
    return rt;
}

OPERATE_RET example_album_read(const char *name, uint8_t **data, size_t *len)
{
    return image_album_read(s_album_hdl, name, ALBUM_BACKEND, data, len);
}

OPERATE_RET example_album_jpeg_thumb(const char *name, const ALBUM_THUMB_CFG_T *cfg,
                                    ALBUM_THUMB_T *thumb)
{
    return album_thumb_get(s_album_hdl, name, ALBUM_BACKEND, cfg, thumb);
}

/**
 * @brief Get current photo count in album
 * @return count Photo count
 */
uint32_t example_album_get_count(void)
{
    uint32_t count = 0;
    OPERATE_RET rt = OPRT_OK;

    rt = image_album_get_committed_count(s_album_hdl, &count);
    if(rt != OPRT_OK) {
        PR_ERR("get commit count :%d", rt);
        return 0;
    }

    return count;
}

/**
 * @brief Re-init scan iterator from the beginning
 * @return OPRT_OK on success
 */
static OPERATE_RET __scan_reinit(void)
{
    IMAGE_ALBUM_STORAGE_TP_E storage_tp = IMAGE_ALBUM_STORAGE_TP_MEMORY;

    if (s_scan_hdl) {
        image_album_scan_deinit(s_scan_hdl);
        s_scan_hdl = NULL;
    }

#if defined(ENABLE_IMAGE_ALBUM_STORAGE_SD) && (ENABLE_IMAGE_ALBUM_STORAGE_SD)
    storage_tp = IMAGE_ALBUM_STORAGE_TP_SD;
#endif

    return image_album_scan_init(EXAMPLE_ALBUM_NAME, storage_tp, &s_scan_hdl);
}

/**
 * @brief Fill photo output from scan item and read JPEG data
 * @param[in] item Scan item with filename and attributes
 * @param[out] photo Photo metadata
 * @param[out] jpeg_data Receives Malloc'd JPEG buffer
 * @param[out] jpeg_len JPEG data length
 * @return OPRT_OK on success
 */
static OPERATE_RET __browse_read_item(const ALBUM_IMAGE_ITEM_T *item,
                                      EXAMPLE_ALBUM_PHOTO_T *photo,
                                      uint8_t **jpeg_data, size_t *jpeg_len)
{
    __copy_item(item, photo);
    photo->index = (uint32_t)s_browse_index + 1;
    photo->total = s_browse_total;
    return example_album_read(photo->name, jpeg_data, jpeg_len);
}

/**
 * @brief Start album browse session using scan iterator
 * @return OPRT_OK on success, OPRT_NOT_FOUND if album is empty
 */
OPERATE_RET example_album_browse_start(void)
{
    OPERATE_RET rt = OPRT_OK;
    IMAGE_ALBUM_STORAGE_TP_E storage_tp = IMAGE_ALBUM_STORAGE_TP_MEMORY;

    s_browse_total = 0;
    s_browse_index = -1;

#if defined(ENABLE_IMAGE_ALBUM_STORAGE_SD) && (ENABLE_IMAGE_ALBUM_STORAGE_SD)
    storage_tp = IMAGE_ALBUM_STORAGE_TP_SD;
#endif

    rt = image_album_scan_init(EXAMPLE_ALBUM_NAME, storage_tp, &s_scan_hdl);
    if (rt != OPRT_OK) {
        return rt;
    }

    s_browse_total = image_album_scan_get_count(s_scan_hdl);
    PR_NOTICE("album img num:%d", s_browse_total);

    return OPRT_OK;
}

/**
 * @brief Get the next photo in browse session (wraps to first)
 * @param[out] photo Photo metadata
 * @param[out] jpeg_data Receives Malloc'd JPEG buffer (caller must call image_album_free_file_data)
 * @param[out] jpeg_len JPEG data length
 * @return OPRT_OK on success, OPRT_NOT_FOUND when album is empty
 */
OPERATE_RET example_album_browse_next(EXAMPLE_ALBUM_PHOTO_T *photo,
                                      uint8_t **jpeg_data, size_t *jpeg_len)
{
    if (photo == NULL || jpeg_data == NULL || jpeg_len == NULL || s_browse_total == 0) {
        return OPRT_INVALID_PARM;
    }

    ALBUM_IMAGE_ITEM_T item;
    OPERATE_RET rt = OPRT_OK;

    s_browse_index++;
    if ((uint32_t)s_browse_index >= s_browse_total) {
        s_browse_index = 0;
        rt = __scan_reinit();
        if (rt != OPRT_OK) {
            return rt;
        }
    }

    rt = image_album_scan_next(s_scan_hdl, &item);
    if (rt != OPRT_OK) {
        return rt;
    }

    return __browse_read_item(&item, photo, jpeg_data, jpeg_len);
}

/**
 * @brief Get the previous photo in browse session (wraps to last)
 * @param[out] photo Photo metadata
 * @param[out] jpeg_data Receives Malloc'd JPEG buffer (caller must call image_album_free_file_data)
 * @param[out] jpeg_len JPEG data length
 * @return OPRT_OK on success, OPRT_NOT_FOUND when album is empty
 */
OPERATE_RET example_album_browse_prev(EXAMPLE_ALBUM_PHOTO_T *photo,
                                      uint8_t **jpeg_data, size_t *jpeg_len)
{
    if (photo == NULL || jpeg_data == NULL || jpeg_len == NULL || s_browse_total == 0) {
        return OPRT_INVALID_PARM;
    }

    ALBUM_IMAGE_ITEM_T item;
    OPERATE_RET rt = OPRT_OK;

    s_browse_index--;
    if (s_browse_index < 0) {
        s_browse_index = (int32_t)s_browse_total - 1;
        rt = __scan_reinit();
        if (rt != OPRT_OK) {
            return rt;
        }
        for (uint32_t i = 0; i < s_browse_total; i++) {
            rt = image_album_scan_next(s_scan_hdl, &item);
            if (rt != OPRT_OK) {
                return rt;
            }
        }
        return __browse_read_item(&item, photo, jpeg_data, jpeg_len);
    }

    rt = image_album_scan_prev(s_scan_hdl, &item);
    if (rt != OPRT_OK) {
        return rt;
    }

    return __browse_read_item(&item, photo, jpeg_data, jpeg_len);
}

void example_album_release_data(uint8_t *jpeg_data)
{
    image_album_free_file_data(jpeg_data);
}

OPERATE_RET example_album_delete(const char *filename)
{
    return image_album_delete(s_album_hdl, filename);
}

OPERATE_RET example_album_delete_current(const char *filename)
{
    if (s_album_hdl == NULL || filename == NULL || s_scan_hdl == NULL) {
        return OPRT_INVALID_PARM;
    }

    uint32_t deleted_index = (uint32_t)s_browse_index;

    /* Release scan lock before deleting */
    image_album_scan_deinit(s_scan_hdl);
    s_scan_hdl = NULL;

    OPERATE_RET rt = example_album_delete(filename);
    if (rt != OPRT_OK) {
        PR_ERR("delete %s failed: %d", filename, rt);
    }

    s_browse_total = (s_browse_total > 0) ? s_browse_total - 1 : 0;

    if (s_browse_total == 0) {
        s_browse_index = -1;
        return rt;
    }

    rt = __scan_reinit();
    if (rt != OPRT_OK) {
        return rt;
    }

    /* Seek to the position we want to show: same index, or last if we deleted the last */
    uint32_t seek_to = (deleted_index >= s_browse_total) ? s_browse_total - 1 : deleted_index;

    ALBUM_IMAGE_ITEM_T tmp;
    for (uint32_t i = 0; i < seek_to; i++) {
        image_album_scan_next(s_scan_hdl, &tmp);
    }
    s_browse_index = (int32_t)seek_to - 1;

    return OPRT_OK;
}

/**
 * @brief End album browse session, release scan iterator
 * @return none
 */
void example_album_browse_end(void)
{
    if (s_scan_hdl) {
        image_album_scan_deinit(s_scan_hdl);
        s_scan_hdl = NULL;
    }
    s_browse_total = 0;
    s_browse_index = -1;
}

OPERATE_RET example_album_browse_seek(uint32_t idx)
{
    if (s_scan_hdl == NULL) {
        return OPRT_INVALID_PARM;
    }
    /* Set index so that after the ++ in browse_next, s_browse_index == idx */
    s_browse_index = (int32_t)idx - 1;
    return image_album_scan_seek(s_scan_hdl, idx);
}

OPERATE_RET example_album_thumb_start(ALBUM_THUMB_ITER_HANDLE *iter)
{
    IMAGE_ALBUM_STORAGE_TP_E storage_tp = IMAGE_ALBUM_STORAGE_TP_MEMORY;

#if defined(ENABLE_IMAGE_ALBUM_STORAGE_SD) && (ENABLE_IMAGE_ALBUM_STORAGE_SD)
    storage_tp = IMAGE_ALBUM_STORAGE_TP_SD;
#endif

    return image_album_thumb_iter_init(EXAMPLE_ALBUM_NAME, storage_tp, NULL, iter);
}

void example_album_thumb_end(ALBUM_THUMB_ITER_HANDLE iter)
{
    if (iter != NULL) {
        image_album_thumb_iter_deinit(iter);
    }
}
