/**
 * @file example_lvgl_photo_album.c
 * @brief LVGL touch UI for camera & album: home screen, camera capture, album browse
 *
 * Screens:
 *   - Home:   camera, album, World, and Wi-Fi pairing
 *   - Camera: live preview with red shutter button and back button
 *   - Album:  full-screen photo viewer by default; a toggle button switches to
 *             thumbnail grid view. Tap a thumbnail to jump back to that photo.
 *             Swipe left/right navigates in viewer mode.
 *
 * @version 0.3
 * @copyright Copyright (c) 2021-2025 Tuya Inc. All Rights Reserved.
 */

#include <stdatomic.h>

#include "tal_api.h"
#include "tal_event.h"
#include "tal_network.h"
#include "tal_wifi.h"
#include "tal_kv.h"
#include "camera_wifi_config.h"
#include "tkl_output.h"

#include "lvgl.h"
#include "lv_vendor.h"

#include "tal_image.h"

#include "example_camera.h"
#include "example_album.h"
#include "example_image.h"
#include "example_ui.h"
#include "example_ble_link.h"
#include "example_pairing.h"
#include "character_id.h"
#include "netmgr.h"
#include "photo_spool.h"
#include "receiver_http.h"
#include "world_materials.h"
#include "world_sync.h"

#include "board_com_api.h"

/***********************************************************
************************macro define************************
***********************************************************/
/* Thumbnail size used when generating the grid view */
#define THUMB_WIDTH   80
#define THUMB_HEIGHT  60
#define PHOTO_RESULT_SLOTS 8
#define PHOTO_RESULT_POLL_MS 5000
#define PHOTO_PROBE_TIMEOUT_MS 3000
#define PHOTO_POST_TIMEOUT_MS 15000
#define WIFI_CHECK_MS 1000
#define WIFI_RSSI_INTERVAL_MS 30000

/***********************************************************
***********************variable define**********************
***********************************************************/
static char s_current_photo_name[ALBUM_FILENAME_MAX_LEN + 1];

typedef enum {
    ALBUM_MODE_VIEWER = 0,  /**< Full-screen photo viewer */
    ALBUM_MODE_GRID,        /**< Thumbnail grid */
} ALBUM_MODE_E;

static SEM_HANDLE s_photo_upload_wake;
static THREAD_HANDLE s_result_thread = NULL;
static THREAD_HANDLE s_import_thread = NULL;
static THREAD_HANDLE s_photo_upload_thread = NULL;
static MUTEX_HANDLE s_photo_upload_mutex = NULL;
static bool s_fallback_wifi;
static bool s_photo_review;
static atomic_uint s_wifi_epoch;
/* Result tokens and the flash spool share s_photo_upload_mutex. */
static char s_photo_results[PHOTO_RESULT_SLOTS][33];

static ALBUM_MODE_E s_album_mode = ALBUM_MODE_VIEWER;

/***********************************************************
***********************function define**********************
***********************************************************/

static void __album_show_next(void)
{
    OPERATE_RET rt = OPRT_OK;
    EXAMPLE_ALBUM_PHOTO_T photo;
    uint8_t *jpeg_data = NULL;
    size_t   jpeg_len = 0;

    TUYA_CALL_ERR_LOG(example_album_browse_next(&photo, &jpeg_data, &jpeg_len));
    if (rt != OPRT_OK) {
        return;
    }

    strncpy(s_current_photo_name, photo.name, ALBUM_FILENAME_MAX_LEN);
    s_current_photo_name[ALBUM_FILENAME_MAX_LEN] = '\0';

    example_ui_view_photo(photo.width, photo.height, jpeg_data, jpeg_len, photo.index, photo.format);

    example_album_release_data(jpeg_data);
}

static void __album_show_prev(void)
{
    OPERATE_RET rt = OPRT_OK;
    EXAMPLE_ALBUM_PHOTO_T photo;
    uint8_t *jpeg_data = NULL;
    size_t   jpeg_len = 0;

    TUYA_CALL_ERR_LOG(example_album_browse_prev(&photo, &jpeg_data, &jpeg_len));
    if (rt != OPRT_OK) {
        return;
    }

    strncpy(s_current_photo_name, photo.name, ALBUM_FILENAME_MAX_LEN);
    s_current_photo_name[ALBUM_FILENAME_MAX_LEN] = '\0';

    example_ui_view_photo(photo.width, photo.height, jpeg_data, jpeg_len, photo.index, photo.format);

    example_album_release_data(jpeg_data);
}

/**
 * @brief Load all thumbnails and populate the grid view.
 *
 * Thumbnails are generated in small batches; each batch is freed immediately
 * after the pixels are copied into the UI layer, keeping peak RAM bounded.
 */
static void __load_grid_thumbs(uint32_t count)
{
    ALBUM_THUMB_ITER_HANDLE iter = NULL;
    OPERATE_RET rt;

    example_ui_grid_show(count);

    if (OPRT_OK != example_album_thumb_start(&iter)) {
        return;
    }

    ALBUM_THUMB_CFG_T cfg = {
        .width  = THUMB_WIDTH,
        .height = THUMB_HEIGHT,
        .fmt    = ALBUM_THUMB_FMT_RGB565,
        .fit    = ALBUM_THUMB_FIT_COVER,
    };

    ALBUM_THUMB_BATCH_T batch = {0};
    uint32_t global_idx = 0;

    for (;;) {
        rt = image_album_thumb_iter_next(iter, &cfg, 4, &batch);
        if (rt == OPRT_NOT_FOUND) {
            break; /* exhausted */
        }
        for (uint32_t i = 0; i < batch.count; i++) {
            ALBUM_THUMB_T *t = &batch.items[i].thumb;
            if (t->buf != NULL) {
                example_ui_grid_add_thumb(global_idx, t->width, t->height,
                                          t->buf, t->size);
            } else if (batch.items[i].attr.format == ALBUM_IMAGE_FORMAT_PNG) {
                uint8_t *data = NULL;
                size_t size = 0;
                if (example_album_read(batch.items[i].filename, &data, &size) == OPRT_OK) {
                    example_ui_grid_add_png(global_idx, data, size);
                    example_album_release_data(data);
                }
            }
            global_idx++;
        }
        image_album_thumb_batch_free(&batch);
        if (rt != OPRT_OK && rt != OPRT_COM_ERROR) {
            break;
        }
    }

    example_album_thumb_end(iter);
}

static void __enter_album_mode(void)
{
    OPERATE_RET rt = OPRT_OK;

    s_album_mode = ALBUM_MODE_VIEWER;

    example_camera_preview_enable(FALSE);

    TUYA_CALL_ERR_LOG(example_album_browse_start());
    if (rt != OPRT_OK) {
        return;
    }

    example_ui_view_album_start(example_album_get_count());

    __album_show_next();
}

static void __exit_album_mode(void)
{
    s_album_mode = ALBUM_MODE_VIEWER;
    example_album_browse_end();
    example_ui_view_album_end();
}

static void __enter_camera_mode(bool keep_status, bool show_shutter)
{
    example_ui_video_start(EXAMPLE_CAMERA_WIDTH, EXAMPLE_CAMERA_HEIGHT, keep_status, show_shutter);
    example_camera_preview_enable(TRUE);
}

static void __camera_frame_cb(uint8_t *yuv_data, uint16_t width, uint16_t height)
{
    example_ui_video_flush(width, height, yuv_data);
    example_pairing_frame(yuv_data, width, height);
}

static void __exit_camera_mode(void)
{
    example_pairing_stop();
    example_camera_preview_enable(FALSE);
    example_ui_video_end();
}

static void __wifi_event_cb(WF_EVENT_E event, void *arg)
{
    (void)arg;
    if (event == WFE_CONNECTED) {
        atomic_fetch_add_explicit(&s_wifi_epoch, 1, memory_order_relaxed);
    }
    tal_semaphore_post(s_photo_upload_wake);
}

static int __wifi_link_changed(void *data)
{
    if (data && *(netmgr_status_e *)data == NETMGR_LINK_UP) {
        atomic_fetch_add_explicit(&s_wifi_epoch, 1, memory_order_relaxed);
    }
    tal_semaphore_post(s_photo_upload_wake);
    return OPRT_OK;
}

static bool __wifi_has_ip(WF_STATION_STAT_E *status, NW_IP_S *ip)
{
    *status = WSS_IDLE;
    return tal_wifi_station_get_status(status) == OPRT_OK && *status == WSS_GOT_IP &&
           tal_wifi_get_ip(WF_STATION, ip) == OPRT_OK && ip->ip[0] && strcmp(ip->ip, "0.0.0.0") != 0;
}

static int __send_all(int fd, const void *data, uint32_t length)
{
    const uint8_t *bytes = data;
    uint32_t sent = 0;
    PR_NOTICE("start sending %u bytes", (unsigned)length);
    
    while (sent < length) {
        uint32_t remaining = length - sent;
        uint32_t chunk_size = remaining > 1460 ? 1460 : remaining;
        int result = tal_net_send(fd, bytes + sent, chunk_size);
        if (result <= 0) {
            PR_ERR("send failed: result=%d, sent=%u/%u", result, (unsigned)sent, (unsigned)length);
            return -1;
        }
        sent += (uint32_t)result;
    }

    PR_NOTICE("send complete: %u bytes", (unsigned)sent);
    return 0;
}

static uint32_t __uptime_ms(void)
{
    return (uint32_t)tal_system_get_millisecond();
}

static bool __probe_receiver(void)
{
    const char request[] = "HEAD /photo HTTP/1.0\r\nHost: " PHOTO_RECEIVER_IP "\r\n\r\n";
    uint32_t started = __uptime_ms();
    int fd = receiver_connect(started, PHOTO_PROBE_TIMEOUT_MS);
    if (fd < 0) return false;
    char response[512];
    bool ready = receiver_write(fd, request, sizeof(request) - 1, started, PHOTO_PROBE_TIMEOUT_MS) &&
                 receiver_response(fd, response, sizeof(response), started, PHOTO_PROBE_TIMEOUT_MS) == 200 &&
                 strstr(response, "\r\nX-Photo-Protocol: 1\r\n");
    tal_net_close(fd);
    return ready;
}

static bool __probe_local_receiver(void)
{
    WF_STATION_STAT_E status;
    NW_IP_S ip = {0};
    if (!__wifi_has_ip(&status, &ip)) return false;
    TUYA_IP_ADDR_T mask = tal_net_str2addr(ip.mask);
    return mask != 0 && mask != (TUYA_IP_ADDR_T)-1 &&
           (tal_net_str2addr(ip.ip) & mask) == (tal_net_str2addr(PHOTO_RECEIVER_IP) & mask) &&
           __probe_receiver();
}

/* A positive result is the HTTP status. Only a matching acknowledgement returns OPRT_OK. */
static int __send_photo(const PHOTO_SPOOL_ENTRY_T *entry, char token[33])
{
    const char *id = entry->name + PHOTO_SPOOL_ID_OFFSET;
    lfs_file_t file;
    tal_mutex_lock(s_photo_upload_mutex);
    int open_rt = photo_spool_open(&file);
    tal_mutex_unlock(s_photo_upload_mutex);
    if (open_rt < 0) return open_rt;

    uint32_t started = __uptime_ms();
    int fd = receiver_connect(started, PHOTO_PROBE_TIMEOUT_MS);
    int result = OPRT_COM_ERROR;
    if (fd < 0) goto close_file;
    char header[256];
    int length = snprintf(header, sizeof(header),
                          "POST /photo HTTP/1.0\r\nHost: " PHOTO_RECEIVER_IP "\r\n"
                          "Content-Type: image/jpeg\r\nContent-Length: %u\r\nX-Photo-Id: %s\r\n\r\n",
                          (unsigned)entry->length, id);
    if (length <= 0 || length >= (int)sizeof(header) ||
        !receiver_write(fd, header, length, started, PHOTO_POST_TIMEOUT_MS)) goto close_socket;

    uint8_t chunk[1024];
    uint32_t remaining = entry->length;
    while (remaining) {
        lfs_size_t size = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        tal_mutex_lock(s_photo_upload_mutex);
        lfs_ssize_t count = photo_spool_read(&file, chunk, size);
        tal_mutex_unlock(s_photo_upload_mutex);
        if (count != (lfs_ssize_t)size ||
            !receiver_write(fd, chunk, size, started, PHOTO_POST_TIMEOUT_MS)) goto close_socket;
        remaining -= size;
    }

    char response[512];
    int status = receiver_response(fd, response, sizeof(response), started, PHOTO_POST_TIMEOUT_MS);
    if (status == 200) {
        const char *ack = strstr(response, "\r\nX-Photo-Id: ");
        if (ack) {
            ack += sizeof("\r\nX-Photo-Id: ") - 1;
            if (!strncmp(ack, id, PHOTO_ID_LENGTH) && ack[PHOTO_ID_LENGTH] == '\r') {
                const char *field = strstr(response, "\r\nX-Result-Token: ");
                if (field) {
                    field += sizeof("\r\nX-Result-Token: ") - 1;
                    if (strspn(field, "0123456789abcdef") != 32 || field[32] != '\r') goto close_socket;
                    memcpy(token, field, 32);
                }
                result = OPRT_OK;
            }
        }
    } else if (status > 0) {
        result = status;
    }
close_socket:
    tal_net_close(fd);
close_file:
    tal_mutex_lock(s_photo_upload_mutex);
    photo_spool_close(&file);
    tal_mutex_unlock(s_photo_upload_mutex);
    return result;
}

typedef enum {
    PHOTO_RESULT_READY,
    PHOTO_RESULT_PENDING,
    PHOTO_RESULT_RETRY,
    PHOTO_RESULT_FAILED,
} PHOTO_RESULT_STATUS_E;

/* A capability is passed only in the request path; do not log it. */
static PHOTO_RESULT_STATUS_E __get_result(const char *token, uint8_t **image, uint32_t *image_len,
                                          ALBUM_IMAGE_FORMAT_E *format,
                                          char character_id[CHARACTER_ID_LEN + 1])
{
    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) return PHOTO_RESULT_RETRY;
    tal_net_set_timeout(fd, 40000, TRANS_SEND);
    tal_net_set_timeout(fd, 40000, TRANS_RECV);
    PHOTO_RESULT_STATUS_E result = PHOTO_RESULT_RETRY;
    if (tal_net_connect(fd, tal_net_str2addr(PHOTO_RECEIVER_IP), PHOTO_RECEIVER_PORT) != 0) goto done;
    char request[160];
    int n = snprintf(request, sizeof(request),
                     "GET /result/%s HTTP/1.0\r\nHost: " PHOTO_RECEIVER_IP "\r\n\r\n", token);
    if (n <= 0 || n >= sizeof(request) || __send_all(fd, request, (uint32_t)n) != 0) goto done;
    char header[1024] = {0};
    size_t used = 0;
    while (used < sizeof(header) - 1) {
        if (tal_net_recv(fd, header + used, 1) != 1) goto done;
        used++;
        if (used >= 4 && memcmp(header + used - 4, "\r\n\r\n", 4) == 0) break;
    }
    result = PHOTO_RESULT_FAILED;
    if (used < 4 || memcmp(header + used - 4, "\r\n\r\n", 4) != 0) goto done;
    if (strstr(header, "HTTP/1.0 202 ") == header || strstr(header, "HTTP/1.1 202 ") == header) {
        result = PHOTO_RESULT_PENDING;
        goto done;
    }
    if (strstr(header, "HTTP/1.0 200 ") != header && strstr(header, "HTTP/1.1 200 ") != header) {
        int status = 0;
        if (sscanf(header, "HTTP/1.%*1[01] %3d", &status) == 1) {
            PR_ERR("Image result request failed: HTTP %d", status);
        } else {
            PR_ERR("Image result response has an invalid status line");
        }
        goto done;
    }
    character_id[0] = '\0';
    char *character_field = strstr(header, "\r\nX-Character-Id: ");
    if (character_field) {
        character_field += strlen("\r\nX-Character-Id: ");
        size_t len = strcspn(character_field, "\r\n");
        if (len == 0 || len > CHARACTER_ID_LEN || character_field[len] != '\r') goto done;
        memcpy(character_id, character_field, len);
        character_id[len] = '\0';
        if (!character_id_valid(character_id)) {
            character_id[0] = '\0';
            goto done;
        }
    }
    bool png = strstr(header, "\r\nContent-Type: image/png\r\n") != NULL;
    if (!png && strstr(header, "\r\nContent-Type: image/jpeg\r\n") == NULL) goto done;
    char *field = strstr(header, "\r\nContent-Length: ");
    if (!field) goto done;
    field += strlen("\r\nContent-Length: ");
    char *end = NULL;
    unsigned long length = strtoul(field, &end, 10);
    unsigned long max_size = png ? EXAMPLE_PNG_MAX_BYTES : 256 * 1024;
    if (end == field || *end != '\r' || length < 4 || length > max_size) goto done;
    uint8_t *data = Malloc(length);
    if (!data) goto done;
    uint32_t received = 0;
    while (received < length) {
        int count = tal_net_recv(fd, data + received, (uint32_t)(length - received));
        if (count <= 0) break;
        received += (uint32_t)count;
    }
    if (received != length) {
        PR_WARN("Image result body incomplete: %u/%lu bytes", (unsigned)received, length);
        Free(data);
        result = PHOTO_RESULT_RETRY;
        goto done;
    }
    if (png) {
        lv_vendor_disp_lock();
        lv_draw_buf_t *decoded = example_image_decode_png(data, length);
        bool valid = decoded != NULL;
        if (valid) {
            lv_draw_buf_destroy(decoded);
        }
        lv_vendor_disp_unlock();
        if (!valid) {
            PR_ERR("Image result PNG decode failed: %lu bytes", length);
            Free(data);
            goto done;
        }
    } else if (data[0] != 0xff || data[1] != 0xd8 ||
               data[length - 2] != 0xff || data[length - 1] != 0xd9) {
        Free(data);
        goto done;
    }
    *format = png ? ALBUM_IMAGE_FORMAT_PNG : ALBUM_IMAGE_FORMAT_JPEG;
    *image = data;
    *image_len = (uint32_t)length;
    result = PHOTO_RESULT_READY;
done:
    tal_net_close(fd);
    return result;
}

/* Returns 0 for success, 1 for an empty queue, and -1 for a connection error. */
static int __import_request(const char *path, char token[33])
{
    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) {
        return -1;
    }
    tal_net_set_timeout(fd, 30000, TRANS_SEND);
    tal_net_set_timeout(fd, 30000, TRANS_RECV);
    int result = -1;
    if (tal_net_connect(fd, tal_net_str2addr(PHOTO_RECEIVER_IP), PHOTO_RECEIVER_PORT) != 0) {
        goto done;
    }
    char request[160];
    int len = snprintf(request, sizeof(request),
                       "GET %s HTTP/1.0\r\nHost: " PHOTO_RECEIVER_IP "\r\n\r\n", path);
    if (len <= 0 || len >= sizeof(request)) {
        goto done;
    }
    unsigned sent = 0;
    while (sent < (unsigned)len) {
        int n = tal_net_send(fd, request + sent, (unsigned)len - sent);
        if (n <= 0) {
            goto done;
        }
        sent += (unsigned)n;
    }
    char header[512] = {0};
    size_t used = 0;
    while (used < sizeof(header) - 1) {
        if (tal_net_recv(fd, header + used, 1) != 1) {
            goto done;
        }
        ++used;
        if (used >= 4 && memcmp(header + used - 4, "\r\n\r\n", 4) == 0) {
            break;
        }
    }
    if (used < 4 || memcmp(header + used - 4, "\r\n\r\n", 4) != 0) {
        goto done;
    }
    if (strncmp(header, "HTTP/1.0 204 ", 13) == 0 ||
        strncmp(header, "HTTP/1.1 204 ", 13) == 0) {
        result = 1;
    } else if (strncmp(header, "HTTP/1.0 200 ", 13) == 0 ||
               strncmp(header, "HTTP/1.1 200 ", 13) == 0) {
        if (token != NULL) {
            char *field = strstr(header, "\r\nX-Result-Token: ");
            if (field == NULL) {
                goto done;
            }
            field += strlen("\r\nX-Result-Token: ");
            if (strspn(field, "0123456789abcdef") != 32 || field[32] != '\r') {
                goto done;
            }
            memcpy(token, field, 32);
            token[32] = '\0';
        }
        result = 0;
    }
done:
    tal_net_close(fd);
    return result;
}

static bool s_world_materials_ready;

static void __save_result_material(const char *id)
{
    if (!s_world_materials_ready || !id[0]) return;
    size_t size;
    uint8_t *packet = receiver_get_world_materials(0, WORLD_MATERIAL_MAX_BYTES, &size, 1500);
    if (!packet) {
        PR_WARN("World material archive unavailable for %s", id);
        return;
    }
    OPERATE_RET result = world_materials_save_result(id, packet, size);
    if (result == OPRT_OK) PR_NOTICE("World material saved: %s", id);
    else if (result != OPRT_NOT_FOUND) PR_WARN("Could not save World material %s: %d", id, result);
    Free(packet);
}

static void __import_task(void *arg)
{
    (void)arg;
    char saved_token[33] = {0};
    for (;;) {
        tal_system_sleep(5000);
        char token[33] = {0};
        if (__import_request("/imports/next", token) != 0) {
            continue;
        }
        if (strcmp(token, saved_token) != 0) {
            uint8_t *image = NULL;
            uint32_t len = 0;
            ALBUM_IMAGE_FORMAT_E format;
            char character_id[CHARACTER_ID_LEN + 1];
            if (__get_result(token, &image, &len, &format, character_id) != PHOTO_RESULT_READY) {
                continue;
            }
            __save_result_material(character_id);
            lv_vendor_disp_lock();
            OPERATE_RET rt = character_id[0] ? example_album_save_character(image, len, format, character_id) :
                                               example_album_save_result(image, len, format);
            lv_vendor_disp_unlock();
            Free(image);
            if (rt != OPRT_OK) {
                PR_ERR("Imported image album save failed: %d", rt);
                continue;
            }
            memcpy(saved_token, token, sizeof(saved_token));
            PR_NOTICE("Imported image saved to album");
        }
        char path[64];
        snprintf(path, sizeof(path), "/imports/ack/%s", token);
        if (__import_request(path, NULL) == 0) {
            saved_token[0] = '\0';
        }
    }
}

static void __result_task(void *arg)
{
    (void)arg;
    for (;;) {
        tal_system_sleep(PHOTO_RESULT_POLL_MS);
        for (unsigned slot = 0; slot < PHOTO_RESULT_SLOTS; slot++) {
            char token[33];
            tal_mutex_lock(s_photo_upload_mutex);
            memcpy(token, s_photo_results[slot], sizeof(token));
            tal_mutex_unlock(s_photo_upload_mutex);
            if (!token[0]) continue;

            uint8_t *image = NULL;
            uint32_t len = 0;
            ALBUM_IMAGE_FORMAT_E format;
            char character_id[CHARACTER_ID_LEN + 1];
            PHOTO_RESULT_STATUS_E result = __get_result(token, &image, &len, &format, character_id);
            if (result == PHOTO_RESULT_PENDING || result == PHOTO_RESULT_RETRY) {
                continue;
            }

            if (result == PHOTO_RESULT_READY) {
                PR_NOTICE("Generated image downloaded: %u bytes", (unsigned)len);
                __save_result_material(character_id);
                /* UI callbacks access the album while holding the display lock. */
                lv_vendor_disp_lock();
                OPERATE_RET rt = character_id[0] ? example_album_save_character(image, len, format, character_id) :
                                                   example_album_save_result(image, len, format);
                lv_vendor_disp_unlock();
                Free(image);
                if (rt == OPRT_OK) {
                    PR_NOTICE("Generated image saved to album");
                    example_ui_video_status("Generated image saved");
                } else {
                    PR_ERR("Generated image album save failed: %d", rt);
                    example_ui_video_status("Image save failed");
                }
            } else {
                PR_ERR("Generated image result was rejected");
                example_ui_video_status("Image result failed");
            }
            tal_mutex_lock(s_photo_upload_mutex);
            s_photo_results[slot][0] = '\0';
            tal_mutex_unlock(s_photo_upload_mutex);
            tal_semaphore_post(s_photo_upload_wake);
        }
    }
}

typedef struct {
    uint32_t started;
    uint32_t delay;
} PHOTO_BACKOFF_T;

static uint32_t __backoff_remaining(const PHOTO_BACKOFF_T *retry, uint32_t now)
{
    uint32_t elapsed = now - retry->started;
    return elapsed < retry->delay ? retry->delay - elapsed : 0;
}

static void __backoff_retry(PHOTO_BACKOFF_T *retry)
{
    uint32_t next = retry->delay ? retry->delay * 2 : 2000;
    retry->delay = next < 60000 ? next : 60000;
    retry->started = __uptime_ms();
}

static void __photo_upload_task(void *arg)
{
    (void)arg;
    PHOTO_BACKOFF_T upload_retry = {0};
    PHOTO_BACKOFF_T wifi_retry = {0};
    unsigned observed_epoch = 0;
    NW_IP_S previous_ip = {0};
    uint32_t rssi_at = 0;
    WF_STATION_STAT_E previous_status = WSS_IDLE;

    for (;;) {
        uint32_t now = __uptime_ms();
        unsigned epoch = atomic_load_explicit(&s_wifi_epoch, memory_order_relaxed);
        WF_STATION_STAT_E status;
        NW_IP_S ip = {0};
        bool online = __wifi_has_ip(&status, &ip);
        bool link_changed = status != previous_status || epoch != observed_epoch ||
                            strcmp(previous_ip.ip, ip.ip) != 0;
        previous_status = status;
        if (online) {
            if (link_changed) {
                upload_retry = (PHOTO_BACKOFF_T){0};
                wifi_retry = (PHOTO_BACKOFF_T){0};
                observed_epoch = epoch;
                previous_ip = ip;
            }
            if (link_changed || now - rssi_at >= WIFI_RSSI_INTERVAL_MS) {
                int8_t rssi;
                if (tal_wifi_station_get_conn_ap_rssi(&rssi) == OPRT_OK) {
                    PR_NOTICE("Wi-Fi ready: IP=%s RSSI=%d dBm", ip.ip, (int)rssi);
                } else {
                    PR_NOTICE("Wi-Fi ready: IP=%s (RSSI unavailable)", ip.ip);
                }
                rssi_at = now;
            }
        } else if (link_changed) {
            if (previous_ip.ip[0]) upload_retry = (PHOTO_BACKOFF_T){0};
            previous_ip = (NW_IP_S){0};
            observed_epoch = epoch;
            PR_NOTICE("Wi-Fi awaiting usable IP: station status=%d", status);
        }

        PHOTO_SPOOL_ENTRY_T entry = {0};
        unsigned slot = 0;
        tal_mutex_lock(s_photo_upload_mutex);
        const PHOTO_SPOOL_ENTRY_T *head = photo_spool_head();
        if (head) entry = *head;
        while (slot < PHOTO_RESULT_SLOTS && s_photo_results[slot][0]) ++slot;
        tal_mutex_unlock(s_photo_upload_mutex);

        if (!online) {
            if (entry.length && link_changed) example_ui_video_status("Queued: waiting for Wi-Fi");
            /* QR pairing uses netmgr's reconnect loop. The static-credential
             * path uses TAL directly, so retry only when the station is down. */
            if (s_fallback_wifi && status != WSS_CONNECTING && status != WSS_CONN_SUCCESS &&
                !__backoff_remaining(&wifi_retry, now)) {
                int connect_rt = tal_wifi_station_connect((int8_t *)WIFI_SSID, (int8_t *)WIFI_PSWD);
                if (connect_rt != OPRT_OK) PR_WARN("Wi-Fi connect request failed: %d", connect_rt);
                __backoff_retry(&wifi_retry);
            }
            tal_semaphore_wait(s_photo_upload_wake, WIFI_CHECK_MS);
            continue;
        }

        if (!entry.length) {
            tal_semaphore_wait(s_photo_upload_wake, PHOTO_RESULT_POLL_MS);
            continue;
        }
        uint32_t wait = __backoff_remaining(&upload_retry, now);
        if (slot == PHOTO_RESULT_SLOTS || wait) {
            /* Poll for IP changes too, in case an event is delayed or coalesced. */
            tal_semaphore_wait(s_photo_upload_wake, wait && wait < WIFI_CHECK_MS ? wait : WIFI_CHECK_MS);
            continue;
        }

        char token[33] = {0};
        int rt = __probe_receiver() ? __send_photo(&entry, token) : OPRT_RESOURCE_NOT_READY;
        if (rt == OPRT_OK) {
            tal_mutex_lock(s_photo_upload_mutex);
            rt = photo_spool_remove();
            if (rt == 0 && token[0]) memcpy(s_photo_results[slot], token, sizeof(token));
            tal_mutex_unlock(s_photo_upload_mutex);
            if (rt == 0) {
                upload_retry = (PHOTO_BACKOFF_T){0};
                example_ui_video_status(token[0] ? "Generating image..." : "Upload complete");
                PR_NOTICE("Mac acknowledged photo %s", entry.name + PHOTO_SPOOL_ID_OFFSET);
                continue;
            }
            PR_ERR("Acknowledged photo could not be removed from flash: %d", rt);
        }

        __backoff_retry(&upload_retry);
        PR_WARN("Photo retained: upload outcome=%d, next attempt in %u ms", rt,
                (unsigned)upload_retry.delay);
        NW_IP_S current_ip = {0};
        if (!__wifi_has_ip(&status, &current_ip)) {
            example_ui_video_status("Queued: waiting for Wi-Fi");
        } else if (rt == OPRT_RESOURCE_NOT_READY) {
            example_ui_video_status("Queued: Mac receiver unavailable");
        } else {
            example_ui_video_status("Queued: upload will retry");
        }
    }
}

static void __finish_photo_review(void)
{
    s_photo_review = false;
    example_ui_view_album_end();
    __enter_camera_mode(true, true);
}

static void __camera_take_photo(void)
{
    uint8_t *jpeg_data = NULL;
    uint32_t jpeg_len = 0;

    example_ui_video_status("Capturing...");
    OPERATE_RET rt = example_camera_capture_jpeg(&jpeg_data, &jpeg_len);
    if (rt != OPRT_OK || jpeg_data == NULL) {
        PR_ERR("Capture failed: %d", rt);
        example_ui_video_status("Capture failed");
        return;
    }

    tal_mutex_lock(s_photo_upload_mutex);
    int queued = photo_spool_enqueue(jpeg_data, jpeg_len);
    tal_mutex_unlock(s_photo_upload_mutex);

    lv_vendor_disp_lock();
    rt = example_album_save_photo(jpeg_data, jpeg_len);
    uint32_t count = example_album_get_count();
    lv_vendor_disp_unlock();

    if (queued == 0) {
        example_ui_video_status(rt == OPRT_OK ? "Photo queued" : "Queued; album save failed");
        tal_semaphore_post(s_photo_upload_wake);
    } else {
        PR_ERR("Photo could not be stored for upload: %d", queued);
        example_ui_video_status(rt != OPRT_OK ? "Photo could not be saved" :
                                queued == LFS_ERR_NOSPC ? "Upload queue full; saved to album" :
                                "Upload cache unavailable; saved to album");
    }

    __exit_camera_mode();
    example_ui_view_album_start(count);
    example_ui_view_photo(EXAMPLE_CAMERA_WIDTH, EXAMPLE_CAMERA_HEIGHT, jpeg_data, jpeg_len,
                          count, ALBUM_IMAGE_FORMAT_JPEG);
    example_camera_release_jpeg(jpeg_data);
    s_photo_review = true;
    if (!example_ui_schedule_camera_resume()) __finish_photo_review();
}

static void __example_ui_action(UI_ACTION_EVENT_E event, void *data)
{
    if (s_photo_review) {
        if (event == UI_ACTION_RESUME_CAMERA) __finish_photo_review();
        return;
    }
    switch(event) {
        case UI_ACTION_OPEN_CAMERA: {
            __enter_camera_mode(false, true);
        } break;

        case UI_ACTION_OPEN_PAIRING: {
            __enter_camera_mode(false, false);
            if (!example_pairing_start()) {
                example_ui_video_status("Wi-Fi setup unavailable");
            }
        } break;

        case UI_ACTION_OPEN_BLE_TEST: {
            OPERATE_RET ble_rt = example_ble_link_start();
            if (ble_rt != OPRT_OK) {
                PR_ERR("BLE test start failed: %d", ble_rt);
            }
        } break;

        case UI_ACTION_TAKE_PHOTO: {
            __camera_take_photo();
        } break;

        case UI_ACTION_CLOSE_CAMERA: {
            __exit_camera_mode();
        } break;

        case UI_ACTION_OPEN_ALBUM: {
            __enter_album_mode();
        } break;

        case UI_ACTION_CLOSE_ALBUM: {
            __exit_album_mode();
        } break;

        /* Toggle-grid button: switch between full-screen viewer and thumbnail grid */
        case UI_ACTION_TOGGLE_GRID: {
            if (s_album_mode == ALBUM_MODE_VIEWER) {
                s_album_mode = ALBUM_MODE_GRID;
                __load_grid_thumbs(example_album_get_count());
            } else {
                s_album_mode = ALBUM_MODE_VIEWER;
                example_ui_show_viewer();
            }
        } break;

        /* Thumbnail tapped: seek the browse session to that photo and show it */
        case UI_ACTION_SELECT_PHOTO: {
            uint32_t idx = (uint32_t)(uintptr_t)data;
            s_album_mode = ALBUM_MODE_VIEWER;
            if (OPRT_OK == example_album_browse_seek(idx)) {
                __album_show_next();
            }
        } break;

        /* Swipe navigation: only active in viewer mode */
        case UI_ACTION_VIEW_NEXT_PHOTO: {
            if (s_album_mode == ALBUM_MODE_VIEWER) {
                __album_show_next();
            }
        } break;

        case UI_ACTION_VIEW_PREV_PHOTO: {
            if (s_album_mode == ALBUM_MODE_VIEWER) {
                __album_show_prev();
            }
        } break;

        case UI_ACTION_DELETE_PHOTO: {
            OPERATE_RET rt = example_album_delete_current(s_current_photo_name);
            if (rt != OPRT_OK) {
                break;
            }
            uint32_t count = example_album_get_count();
            if (count == 0) {
                __exit_album_mode();
            } else {
                s_album_mode = ALBUM_MODE_VIEWER;
                example_ui_view_album_update_count(count);
                __album_show_next();
            }
        } break;

        default:
            break;
    }
}

/**
 * @brief Application entry point
 * @return none
 */
void user_main(void)
{
    OPERATE_RET rt = OPRT_OK;

    tal_log_init(TAL_LOG_LEVEL_DEBUG, 1024, (TAL_LOG_OUTPUT_CB)tkl_log_output);
    tal_sw_timer_init();
    tal_workq_init();

    PR_NOTICE("Application information:");
    PR_NOTICE("Project name:        %s", PROJECT_NAME);
    PR_NOTICE("App version:         %s", PROJECT_VERSION);
    PR_NOTICE("Compile time:        %s", __DATE__);
    PR_NOTICE("TuyaOpen version:    %s", OPEN_VERSION);
    PR_NOTICE("TuyaOpen commit-id:  %s", OPEN_COMMIT);
    PR_NOTICE("Platform chip:       %s", PLATFORM_CHIP);
    PR_NOTICE("Platform board:      %s", PLATFORM_BOARD);
    PR_NOTICE("Platform commit-id:  %s", PLATFORM_COMMIT);

    board_register_hardware();

    rt = example_album_init();
    if (rt != OPRT_OK) {
        PR_ERR("album initialization failed: rt=%d", rt);
        return;
    }

    TUYA_CALL_ERR_LOG(example_camera_init());
    example_camera_set_frame_cb(__camera_frame_cb);

    /* Pairing and World share the same on-board KV store. */
    bool storage_ready = tal_kv_init(&(tal_kv_cfg_t){
        .seed = "vmlkasdh93dlvlcy", .key = "dflfuap134ddlduq",
    }) == OPRT_OK;
    if (!storage_ready) {
        PR_ERR("On-board storage initialization failed");
#if defined(CAMERA_PAIRING_CONFIGURED)
        return;
#endif
    }
    rt = tal_mutex_create_init(&s_photo_upload_mutex);
    if (rt != OPRT_OK) {
        PR_ERR("photo upload mutex initialization failed: rt=%d", rt);
        return;
    }
    rt = tal_semaphore_create_init(&s_photo_upload_wake, 0, 1);
    if (rt != OPRT_OK) {
        PR_ERR("photo upload wake initialization failed: rt=%d", rt);
        tal_mutex_release(s_photo_upload_mutex);
        return;
    }
    int spool_rt = photo_spool_init();
    if (spool_rt < 0) PR_ERR("Persistent photo queue unavailable: %d", spool_rt);
    TUYA_CALL_ERR_LOG(example_ui_init(__example_ui_action, storage_ready));
    if (rt != OPRT_OK) return;

    TUYA_CALL_ERR_LOG(tal_event_subscribe(EVENT_LINK_STATUS_CHG, "photo_upload",
                                         __wifi_link_changed, SUBSCRIBE_TYPE_NORMAL));
    OPERATE_RET pairing_rt = example_pairing_init(__probe_local_receiver);
    if (pairing_rt == OPRT_NOT_SUPPORTED) {
        rt = tal_wifi_init(__wifi_event_cb);
        if (rt == OPRT_OK) rt = tal_wifi_set_work_mode(WWM_STATION);
        if (rt == OPRT_OK) s_fallback_wifi = true;
        else PR_ERR("Static Wi-Fi initialization failed: %d", rt);
    } else if (pairing_rt != OPRT_OK) {
        PR_ERR("Pairing initialization failed: %d", pairing_rt);
    }

    if (storage_ready) {
        s_world_materials_ready = world_materials_init() == OPRT_OK;
        if (!s_world_materials_ready) PR_ERR("World materials initialization failed");
        world_sync_start();
    }

    THREAD_CFG_T result_cfg = {
        .thrdname = "photo_result", .stackDepth = 4096, .priority = THREAD_PRIO_2,
    };
    rt = tal_thread_create_and_start(&s_result_thread, NULL, NULL,
                                     __result_task, NULL, &result_cfg);
    if (rt != OPRT_OK) {
        PR_ERR("result worker start failed: rt=%d", rt);
        return;
    }

    THREAD_CFG_T import_cfg = {
        .thrdname = "photo_import", .stackDepth = 4096, .priority = THREAD_PRIO_2,
    };
    rt = tal_thread_create_and_start(&s_import_thread, NULL, NULL,
                                     __import_task, NULL, &import_cfg);
    if (rt != OPRT_OK) {
        PR_ERR("Import worker start failed: %d", rt);
        return;
    }

    THREAD_CFG_T upload_cfg = {
        .thrdname = "photo_upload",
        .stackDepth = 4096,
        .priority = THREAD_PRIO_2,
    };

    rt = tal_thread_create_and_start(&s_photo_upload_thread, NULL, NULL,
                                     __photo_upload_task, NULL, &upload_cfg);
    if (rt != OPRT_OK) {
        PR_ERR("photo upload worker start failed: rt=%d", rt);
        return;
    }
    PR_NOTICE("Mac photo receiver configured at %s:%d", PHOTO_RECEIVER_IP, PHOTO_RECEIVER_PORT);

    while (1) {
        if (pairing_rt == OPRT_OK) {
            example_pairing_yield();
            continue;
        }
#if defined(ENABLE_EXT_RAM) && (ENABLE_EXT_RAM == 1)
        PR_DEBUG("psram free: %d, sram free: %d",
                 tal_psram_get_free_heap_size(), tal_system_get_free_heap_size());
#else
        PR_DEBUG("sram free: %d", tal_system_get_free_heap_size());
#endif
        tal_system_sleep(5000);
    }
}

#if OPERATING_SYSTEM == SYSTEM_LINUX
void main(int argc, char *argv[])
{
    user_main();
}
#else
static THREAD_HANDLE ty_app_thread = NULL;

static void tuya_app_thread(void *arg)
{
    user_main();
    tal_thread_delete(ty_app_thread);
    ty_app_thread = NULL;
}

void tuya_app_main(void)
{
    THREAD_CFG_T thrd_param = {0};
    thrd_param.stackDepth = 1024 * 12;
    thrd_param.priority   = THREAD_PRIO_1;
    thrd_param.thrdname   = "tuya_app_main";
    tal_thread_create_and_start(&ty_app_thread, NULL, NULL, tuya_app_thread, NULL, &thrd_param);
}
#endif
