
/**
 * @file example_ui.c
 * @brief example_ui module is used to
 * @version 0.1
 * @copyright Copyright (c) 2021-2026 Tuya Inc. All Rights Reserved.
 */

#include "tal_api.h"
#include "lvgl.h"
#include "lv_vendor.h"
#include "example_ui.h"
#include "example_image.h"
#include "example_world.h"
#include "example_chat.h"
#include "tal_image.h"

/***********************************************************
************************macro define************************
***********************************************************/
#define SHUTTER_BTN_RADIUS   30
#define BACK_BTN_SIZE        40
#define ALBUM_BTN_SIZE       52  /**< Larger touch target for delete / grid-toggle buttons */

/* Thumbnail grid layout */
#define GRID_THUMB_GAP       4   /**< Gap between cells and between cells and edge (px) */

/***********************************************************
***********************typedef define***********************
***********************************************************/
typedef struct {
    lv_obj_t *home;
    lv_obj_t *camera;
    lv_obj_t *album;

    lv_obj_t *camera_canvas;
    lv_obj_t *lbl_camera_status;
    lv_obj_t *btn_shutter;

    lv_obj_t *lbl_album_info;
    lv_obj_t *album_viewer;
    lv_obj_t *btn_delete;

    /* Thumbnail grid — lives on the album screen, hidden by default */
    lv_obj_t *grid_container;   /**< Scrollable flex-wrap container */
    lv_obj_t *btn_grid_toggle;  /**< Switches between viewer and grid mode */
    lv_obj_t *lbl_grid_toggle;  /**< Label inside btn_grid_toggle (icon text) */
}EXAMPLE_UI_OBJ_T;

typedef struct {
    UI_ACTION_EVENT_E action;
    void             *data;
} UI_ACTION_MSG_T;

/***********************************************************
***********************variable define**********************
***********************************************************/
static EXAMPLE_UI_OBJ_T     sg_ui_obj;
static EXAMPLE_UI_ACTION_CB sg_action_cb;
static QUEUE_HANDLE         sg_action_queue_hdl;
static THREAD_HANDLE        sg_action_thrd_hdl;

static uint8_t             *sg_camera_canvas_buf = NULL;

static lv_image_dsc_t       sg_viewer_dsc;
static uint8_t             *sg_viewer_rgb565_buf = NULL;
static lv_draw_buf_t       *sg_viewer_png;
static bool                sg_storage_ready;
static uint32_t             sg_album_img_count = 0;
/***********************************************************
***********************function define**********************
***********************************************************/
static bool __ui_notify_action(UI_ACTION_EVENT_E action, void *data);


/**
 * @brief "Take Photo" button click on home screen
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_camera_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_OPEN_CAMERA, NULL);
}

static void __btn_pairing_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_OPEN_PAIRING, NULL);
}

static void __btn_ble_test_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_OPEN_BLE_TEST, NULL);
}

/**
 * @brief "View Album" button click on home screen
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_album_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_OPEN_ALBUM, NULL);
}

/**
 * @brief Shutter button click on camera screen
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_shutter_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_TAKE_PHOTO, NULL);
}

/**
 * @brief Delete button click on album screen
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_delete_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_DELETE_PHOTO, NULL);
}

/**
 * @brief Grid-toggle button click on album screen
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_grid_toggle_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_TOGGLE_GRID, NULL);
}

/**
 * @param[in] e LVGL event
 * @return none
 */
static void __btn_back_cb(lv_event_t *e)
{
    lv_obj_t *target = lv_event_get_target(e);
    lv_obj_t *parent = (lv_obj_t *)lv_obj_get_user_data(target);

    if (parent == sg_ui_obj.camera) {
        __ui_notify_action(UI_ACTION_CLOSE_CAMERA, NULL);
    } else {
        __ui_notify_action(UI_ACTION_CLOSE_ALBUM, NULL);
    }
}

/**
 * @brief Gesture handler for album screen: swipe left = next, swipe right = prev
 * @param[in] e LVGL event
 * @return none
 */
static void __album_gesture_cb(lv_event_t *e)
{
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());

    if (dir == LV_DIR_LEFT) {
        __ui_notify_action(UI_ACTION_VIEW_NEXT_PHOTO, NULL);
    } else if (dir == LV_DIR_RIGHT) {
        __ui_notify_action(UI_ACTION_VIEW_PREV_PHOTO, NULL);
    }
}

/**
 * @brief Thumbnail cell click: fire UI_ACTION_SELECT_PHOTO with the 0-based index.
 */
static void __thumb_click_cb(lv_event_t *e)
{
    uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);
    __ui_notify_action(UI_ACTION_SELECT_PHOTO, (void *)idx);
}

/**
 * @brief Cell delete event: free the lv_image_dsc_t and its pixel buffer that
 *        were allocated in example_ui_grid_add_thumb().
 */
static void __cell_delete_cb(lv_event_t *e)
{
    lv_obj_t *cell = lv_event_get_target(e);
    lv_image_dsc_t *dsc = (lv_image_dsc_t *)lv_obj_get_user_data(cell);
    if (dsc != NULL) {
        if (dsc->data != NULL) {
            lv_image_cache_drop(dsc);
        Free((void *)dsc->data);
        }
        Free(dsc);
        lv_obj_set_user_data(cell, NULL);
    }
}

static lv_obj_t *__create_back_btn(lv_obj_t *parent)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, BACK_BTN_SIZE, BACK_BTN_SIZE);
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, 6, 6);
    lv_obj_set_style_radius(btn, BACK_BTN_SIZE / 2, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x333333), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
    lv_obj_center(lbl);

    lv_obj_set_user_data(btn, (void *)parent);
    lv_obj_add_event_cb(btn, __btn_back_cb, LV_EVENT_CLICKED, NULL);

    return btn;
}

static void __btn_world_cb(lv_event_t *e)
{
    (void)e;
    __ui_notify_action(UI_ACTION_OPEN_WORLD, NULL);
}

static bool __queue_world_command(WORLD_COMMAND_E command)
{
    return __ui_notify_action(UI_ACTION_WORLD_COMMAND, (void *)(uintptr_t)command);
}

static void __create_home_screen(void)
{
    sg_ui_obj.home = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(sg_ui_obj.home, lv_color_hex(0x1A1A2E), LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(sg_ui_obj.home);
    lv_label_set_text(title, LV_SYMBOL_IMAGE " Photo Album");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, LV_VER_RES / 8);

    static const struct {
        const char *label;
        uint32_t color;
        lv_event_cb_t callback;
    } actions[] = {
        {LV_SYMBOL_IMAGE "  Take Photo", 0xB93050, __btn_camera_cb},
        {LV_SYMBOL_DIRECTORY "  View Album", 0x224B78, __btn_album_cb},
        {"World", 0x725033, __btn_world_cb},
        {"Scan Wi-Fi QR", 0x245C57, __btn_pairing_cb},
        {"BLE Connect Test", 0x4B5378, __btn_ble_test_cb},
    };
    int32_t button_height = LV_VER_RES / 8;
    int32_t gap = LV_VER_RES / 40;
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        lv_obj_t *button = lv_btn_create(sg_ui_obj.home);
        lv_obj_set_size(button, LV_HOR_RES * 2 / 3, button_height);
        lv_obj_align(button, LV_ALIGN_TOP_MID, 0, LV_VER_RES / 4 + i * (button_height + gap));
        lv_obj_set_style_bg_color(button, lv_color_hex(actions[i].color), 0);
        lv_obj_set_style_radius(button, 10, 0);
        lv_obj_t *label = lv_label_create(button);
        lv_label_set_text(label, actions[i].label);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_center(label);
        lv_obj_add_event_cb(button, actions[i].callback, LV_EVENT_CLICKED, NULL);
    }
}

static void __create_camera_screen(void)
{
    sg_ui_obj.camera = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(sg_ui_obj.camera, lv_color_hex(0x000000), LV_PART_MAIN);

    sg_ui_obj.camera_canvas = lv_canvas_create(sg_ui_obj.camera);
    lv_obj_set_size(sg_ui_obj.camera_canvas, LV_HOR_RES, LV_VER_RES);
    lv_obj_align(sg_ui_obj.camera_canvas, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(sg_ui_obj.camera_canvas, LV_OBJ_FLAG_HIDDEN);

    __create_back_btn(sg_ui_obj.camera);

    lv_obj_t *btn_shutter = lv_btn_create(sg_ui_obj.camera);
    sg_ui_obj.btn_shutter = btn_shutter;
    lv_obj_set_size(btn_shutter, SHUTTER_BTN_RADIUS * 2, SHUTTER_BTN_RADIUS * 2);
    lv_obj_align(btn_shutter, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_radius(btn_shutter, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn_shutter, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_bg_color(btn_shutter, lv_color_hex(0xCC0000), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_shutter, lv_color_white(), 0);
    lv_obj_set_style_border_width(btn_shutter, 3, 0);
    lv_obj_set_style_shadow_width(btn_shutter, 12, 0);
    lv_obj_set_style_shadow_color(btn_shutter, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_shadow_opa(btn_shutter, LV_OPA_50, 0);

    lv_obj_t *lbl_shutter = lv_label_create(btn_shutter);
    lv_label_set_text(lbl_shutter, LV_SYMBOL_OK);
    lv_obj_set_style_text_color(lbl_shutter, lv_color_white(), 0);
    lv_obj_center(lbl_shutter);

    lv_obj_add_event_cb(btn_shutter, __btn_shutter_cb, LV_EVENT_CLICKED, NULL);

    sg_ui_obj.lbl_camera_status = lv_label_create(sg_ui_obj.camera);
    lv_obj_set_style_text_color(sg_ui_obj.lbl_camera_status, lv_color_hex(0x00FF00), 0);
    lv_obj_set_style_bg_color(sg_ui_obj.lbl_camera_status, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(sg_ui_obj.lbl_camera_status, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(sg_ui_obj.lbl_camera_status, 4, 0);
    lv_label_set_text(sg_ui_obj.lbl_camera_status, "");
    lv_obj_align(sg_ui_obj.lbl_camera_status, LV_ALIGN_TOP_MID, 0, 6);
}

static void __create_album_screen(void)
{
    sg_ui_obj.album = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(sg_ui_obj.album, lv_color_hex(0x000000), LV_PART_MAIN);

    /* ---- Full-screen photo viewer (shown by default) ---- */
    sg_ui_obj.album_viewer = lv_image_create(sg_ui_obj.album);
    lv_obj_set_size(sg_ui_obj.album_viewer, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(sg_ui_obj.album_viewer, 0, 0);
    lv_obj_add_flag(sg_ui_obj.album_viewer, LV_OBJ_FLAG_HIDDEN);

    /* ---- Thumbnail grid container (hidden by default) ---- */
    sg_ui_obj.grid_container = lv_obj_create(sg_ui_obj.album);
    lv_obj_set_size(sg_ui_obj.grid_container, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(sg_ui_obj.grid_container, 0, 0);
    lv_obj_set_style_bg_color(sg_ui_obj.grid_container, lv_color_hex(0x111111), LV_PART_MAIN);
    lv_obj_set_style_border_width(sg_ui_obj.grid_container, 0, 0);
    /* Pad top so cells don't go under the back button; pad bottom for info label */
    lv_obj_set_style_pad_top(sg_ui_obj.grid_container, BACK_BTN_SIZE + 12, 0);
    lv_obj_set_style_pad_bottom(sg_ui_obj.grid_container, BACK_BTN_SIZE + 12, 0);
    lv_obj_set_style_pad_left(sg_ui_obj.grid_container, GRID_THUMB_GAP, 0);
    lv_obj_set_style_pad_right(sg_ui_obj.grid_container, GRID_THUMB_GAP, 0);
    lv_obj_set_style_pad_row(sg_ui_obj.grid_container, GRID_THUMB_GAP, 0);
    lv_obj_set_style_pad_column(sg_ui_obj.grid_container, GRID_THUMB_GAP, 0);
    lv_obj_set_flex_flow(sg_ui_obj.grid_container, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_add_flag(sg_ui_obj.grid_container, LV_OBJ_FLAG_HIDDEN);

    /* ---- Swipe gestures (on the album background, for viewer navigation) ---- */
    lv_obj_add_event_cb(sg_ui_obj.album, __album_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* ---- Overlay buttons and labels (rendered above viewer and grid) ---- */
    __create_back_btn(sg_ui_obj.album);

    sg_ui_obj.btn_delete = lv_btn_create(sg_ui_obj.album);
    lv_obj_set_size(sg_ui_obj.btn_delete, ALBUM_BTN_SIZE, ALBUM_BTN_SIZE);
    lv_obj_align(sg_ui_obj.btn_delete, LV_ALIGN_BOTTOM_RIGHT, -6, -6);
    lv_obj_set_style_radius(sg_ui_obj.btn_delete, ALBUM_BTN_SIZE / 2, 0);
    lv_obj_set_style_bg_color(sg_ui_obj.btn_delete, lv_color_hex(0xCC2222), 0);
    lv_obj_set_style_bg_opa(sg_ui_obj.btn_delete, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(sg_ui_obj.btn_delete, 0, 0);
    lv_obj_add_flag(sg_ui_obj.btn_delete, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *lbl_del = lv_label_create(sg_ui_obj.btn_delete);
    lv_label_set_text(lbl_del, LV_SYMBOL_TRASH);
    lv_obj_set_style_text_color(lbl_del, lv_color_white(), 0);
    lv_obj_center(lbl_del);

    lv_obj_add_event_cb(sg_ui_obj.btn_delete, __btn_delete_cb, LV_EVENT_CLICKED, NULL);

    /* View-toggle button: top-right corner */
    sg_ui_obj.btn_grid_toggle = lv_btn_create(sg_ui_obj.album);
    lv_obj_set_size(sg_ui_obj.btn_grid_toggle, ALBUM_BTN_SIZE, ALBUM_BTN_SIZE);
    lv_obj_align(sg_ui_obj.btn_grid_toggle, LV_ALIGN_TOP_RIGHT, -6, 6);
    lv_obj_set_style_radius(sg_ui_obj.btn_grid_toggle, ALBUM_BTN_SIZE / 2, 0);
    lv_obj_set_style_bg_color(sg_ui_obj.btn_grid_toggle, lv_color_hex(0x333333), 0);
    lv_obj_set_style_bg_opa(sg_ui_obj.btn_grid_toggle, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(sg_ui_obj.btn_grid_toggle, 0, 0);

    sg_ui_obj.lbl_grid_toggle = lv_label_create(sg_ui_obj.btn_grid_toggle);
    /* LV_SYMBOL_LIST = show-grid icon; LV_SYMBOL_IMAGE = show-viewer icon */
    lv_label_set_text(sg_ui_obj.lbl_grid_toggle, LV_SYMBOL_LIST);
    lv_obj_set_style_text_color(sg_ui_obj.lbl_grid_toggle, lv_color_white(), 0);
    lv_obj_center(sg_ui_obj.lbl_grid_toggle);

    lv_obj_add_event_cb(sg_ui_obj.btn_grid_toggle, __btn_grid_toggle_cb, LV_EVENT_CLICKED, NULL);

    sg_ui_obj.lbl_album_info = lv_label_create(sg_ui_obj.album);
    lv_obj_set_style_text_color(sg_ui_obj.lbl_album_info, lv_color_white(), 0);
    lv_obj_set_style_bg_color(sg_ui_obj.lbl_album_info, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(sg_ui_obj.lbl_album_info, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(sg_ui_obj.lbl_album_info, 4, 0);
    lv_label_set_text(sg_ui_obj.lbl_album_info, "0 / 0");
    lv_obj_align(sg_ui_obj.lbl_album_info, LV_ALIGN_BOTTOM_MID, 0, -6);
}

static void __ui_aciton_task(void *args)
{
    UI_ACTION_MSG_T msg_data = {0};

    (void)args;

    for (;;) {
        memset(&msg_data, 0, sizeof(UI_ACTION_MSG_T));
        tal_queue_fetch(sg_action_queue_hdl, &msg_data, SEM_WAIT_FOREVER);

        /* Ignore queued home taps if an earlier tap already switched screens. */
        if (msg_data.action == UI_ACTION_OPEN_CAMERA || msg_data.action == UI_ACTION_OPEN_ALBUM ||
            msg_data.action == UI_ACTION_OPEN_PAIRING || msg_data.action == UI_ACTION_OPEN_WORLD) {
            lv_vendor_disp_lock();
            bool at_home = lv_screen_active() == sg_ui_obj.home;
            lv_vendor_disp_unlock();
            if (!at_home) {
                continue;
            }
        }

        if (msg_data.action == UI_ACTION_OPEN_WORLD) {
            example_world_open(sg_ui_obj.home, sg_storage_ready, __queue_world_command);
        } else if (msg_data.action == UI_ACTION_WORLD_COMMAND) {
            example_world_dispatch((WORLD_COMMAND_E)(uintptr_t)msg_data.data);
        } else if (sg_action_cb != NULL) {
            sg_action_cb(msg_data.action, msg_data.data);
        }
    }
}

static bool __ui_notify_action(UI_ACTION_EVENT_E action, void *data)
{
    UI_ACTION_MSG_T message = {.action = action, .data = data};
    /* LVGL holds the display lock during touch callbacks. Never wait for the UI task here. */
    return tal_queue_post(sg_action_queue_hdl, &message, 0) == OPRT_OK;
}

OPERATE_RET example_ui_init(EXAMPLE_UI_ACTION_CB action_cb, bool storage_ready)
{
    OPERATE_RET rt = OPRT_OK;

    TUYA_CALL_ERR_RETURN(tal_queue_create_init(&sg_action_queue_hdl, sizeof(UI_ACTION_MSG_T), 8));

    THREAD_CFG_T thrd_cfg = {0};

    thrd_cfg.stackDepth = 1024 * 4;
    thrd_cfg.priority   = THREAD_PRIO_2;
    thrd_cfg.thrdname   = "ui_action";
    TUYA_CALL_ERR_RETURN(tal_thread_create_and_start(&sg_action_thrd_hdl, NULL, NULL,
                                                     __ui_aciton_task, NULL, &thrd_cfg));

    if (example_chat_init(storage_ready) != 0) PR_ERR("Chat worker initialization failed");
    sg_action_cb = action_cb;
    sg_storage_ready = storage_ready;

    lv_vendor_init(DISPLAY_NAME);
    lv_vendor_start(THREAD_PRIO_1, 1024 * 8);

    lv_vendor_disp_lock();

    __create_home_screen();
    __create_camera_screen();
    __create_album_screen();

    lv_screen_load(sg_ui_obj.home);

    lv_vendor_disp_unlock();

    return OPRT_OK;
}

static void __resume_camera_timer(lv_timer_t *timer)
{
    if (__ui_notify_action(UI_ACTION_RESUME_CAMERA, NULL)) lv_timer_delete(timer);
}

bool example_ui_schedule_camera_resume(void)
{
    lv_vendor_disp_lock();
    lv_timer_t *timer = lv_timer_create(__resume_camera_timer, 1000, NULL);
    lv_vendor_disp_unlock();
    return timer != NULL;
}

void example_ui_video_start(uint16_t width, uint16_t height, bool keep_status, bool show_shutter)
{
    uint32_t buf_size = (uint32_t)width * height * 2;

    lv_vendor_disp_lock();

    sg_camera_canvas_buf = (uint8_t *)Malloc(buf_size);
    if (sg_camera_canvas_buf != NULL) {
        memset(sg_camera_canvas_buf, 0, buf_size);
        lv_canvas_set_buffer( sg_ui_obj.camera_canvas, sg_camera_canvas_buf, width, height,
                             LV_COLOR_FORMAT_RGB565);
        lv_obj_clear_flag(sg_ui_obj.camera_canvas, LV_OBJ_FLAG_HIDDEN);
    }else {
        PR_ERR("malloc failed");
        lv_vendor_disp_unlock();
        return;
    }

    if (!keep_status) lv_obj_add_flag(sg_ui_obj.lbl_camera_status, LV_OBJ_FLAG_HIDDEN);
    if (show_shutter) {
        lv_obj_clear_flag(sg_ui_obj.btn_shutter, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(sg_ui_obj.btn_shutter, LV_OBJ_FLAG_HIDDEN);
    }
    lv_screen_load(sg_ui_obj.camera);

    lv_vendor_disp_unlock();
}

void example_ui_video_flush(uint16_t width, uint16_t height, uint8_t *data)
{
    lv_vendor_disp_lock();
    if(NULL == sg_camera_canvas_buf) {
        lv_vendor_disp_unlock();
        return;
    }

    TAL_IMAGE_YUV422_TO_RGB_T conv_cfg = {
        .in_buf     = data,
        .in_width   = width,
        .in_height  = height,
        .out_buf    = sg_camera_canvas_buf,
        .out_width  = width,
        .out_height = height,
    };

    tal_image_convert_yuv422_to_rgb565(&conv_cfg);

    lv_area_t inv_area;
    lv_area_set(&inv_area, 0, 0, (int32_t)width - 1, (int32_t)height - 1);
    lv_obj_invalidate_area(sg_ui_obj.camera_canvas, &inv_area);

    lv_vendor_disp_unlock();
}

void example_ui_video_status(const char *string)
{
    lv_vendor_disp_lock();
    lv_obj_clear_flag(sg_ui_obj.lbl_camera_status, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(sg_ui_obj.lbl_camera_status, string);
    lv_vendor_disp_unlock();
}


void example_ui_video_end(void)
{
    lv_vendor_disp_lock();

    lv_screen_load(sg_ui_obj.home);

    lv_obj_add_flag(sg_ui_obj.camera_canvas, LV_OBJ_FLAG_HIDDEN);

    if(sg_camera_canvas_buf) {
        Free(sg_camera_canvas_buf);
        sg_camera_canvas_buf = NULL;
    }

    lv_vendor_disp_unlock();

}

void example_ui_view_album_start(uint32_t count)
{
    sg_album_img_count = count;

    lv_vendor_disp_lock();

    char info_buf[32];
    snprintf(info_buf, sizeof(info_buf), "0 / %u", sg_album_img_count);
    lv_label_set_text(sg_ui_obj.lbl_album_info, info_buf);
    lv_screen_load(sg_ui_obj.album);

    lv_vendor_disp_unlock();
}

void example_ui_view_album_update_count(uint32_t count)
{
    sg_album_img_count = count;
}

static void __release_viewer_image(void)
{
    lv_image_set_src(sg_ui_obj.album_viewer, NULL);
    lv_image_cache_drop(&sg_viewer_dsc);
    if (sg_viewer_png != NULL) {
        lv_image_cache_drop(sg_viewer_png);
        lv_draw_buf_destroy(sg_viewer_png);
        sg_viewer_png = NULL;
    }
    if (sg_viewer_rgb565_buf != NULL) {
        Free(sg_viewer_rgb565_buf);
        sg_viewer_rgb565_buf = NULL;
    }
}

void example_ui_view_photo(uint16_t width, uint16_t height, uint8_t *data, uint32_t len,
                           uint32_t idx, ALBUM_IMAGE_FORMAT_E format)
{
    lv_draw_buf_t *png = NULL;
    uint8_t *rgb_buf = NULL;
    uint32_t rgb_size = (uint32_t)width * height * 2U;
    if (format == ALBUM_IMAGE_FORMAT_PNG) {
        png = example_image_decode_png(data, len);
        if (png == NULL) {
            return;
        }
    } else {
        if (width == 0 || height == 0 || width > 480 || height > 480) {
            return;
        }
        rgb_buf = Malloc(rgb_size);
        if (rgb_buf == NULL) {
            return;
        }
        TAL_IMAGE_JPEG_OUTPUT_T decode_out = {
            .out_buf = rgb_buf, .out_buf_size = rgb_size,
            .out_width = width, .out_height = height,
        };
        if (tal_image_jpeg_decode_rgb565(data, len, &decode_out) != OPRT_OK) {
            Free(rgb_buf);
            return;
        }
    }

    lv_vendor_disp_lock();
    __release_viewer_image();
    sg_viewer_png = png;
    sg_viewer_rgb565_buf = rgb_buf;
    uint32_t scale = LV_SCALE_NONE;
    const void *source = png;
    if (png != NULL) {
        scale *= 3;
    } else {
        sg_viewer_dsc = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                .w = width, .h = height, .stride = width * 2,
            },
            .data = rgb_buf, .data_size = rgb_size,
        };
        source = &sg_viewer_dsc;
    }
    lv_image_set_src(sg_ui_obj.album_viewer, source);
    lv_obj_set_size(sg_ui_obj.album_viewer, LV_HOR_RES, LV_VER_RES);
    lv_image_set_inner_align(sg_ui_obj.album_viewer, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_antialias(sg_ui_obj.album_viewer, false);
    lv_image_set_scale(sg_ui_obj.album_viewer, scale);

    /* Make sure viewer is visible and grid is hidden */
    lv_obj_clear_flag(sg_ui_obj.album_viewer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sg_ui_obj.grid_container, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sg_ui_obj.btn_delete, LV_OBJ_FLAG_HIDDEN);

    /* Toggle button shows "switch to grid" icon */
    lv_label_set_text(sg_ui_obj.lbl_grid_toggle, LV_SYMBOL_LIST);

    char info_buf[32];
    snprintf(info_buf, sizeof(info_buf), "%u / %u", idx, sg_album_img_count);
    lv_label_set_text(sg_ui_obj.lbl_album_info, info_buf);

    lv_vendor_disp_unlock();

}

void example_ui_view_album_end(void)
{
    lv_vendor_disp_lock();

    lv_obj_add_flag(sg_ui_obj.album_viewer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sg_ui_obj.btn_delete, LV_OBJ_FLAG_HIDDEN);

    /* Clean grid cells (fires LV_EVENT_DELETE on each, freeing pixel buffers) */
    lv_obj_add_flag(sg_ui_obj.grid_container, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(sg_ui_obj.grid_container);

    lv_screen_load(sg_ui_obj.home);

    __release_viewer_image();
    lv_vendor_disp_unlock();
}

/* -----------------------------------------------------------------------
 * Thumbnail grid API
 * --------------------------------------------------------------------- */

void example_ui_grid_show(uint32_t count)
{
    lv_vendor_disp_lock();

    /* Remove cells from any previous grid session */
    lv_obj_clean(sg_ui_obj.grid_container);

    char info_buf[32];
    snprintf(info_buf, sizeof(info_buf), "%u photos", count);
    lv_label_set_text(sg_ui_obj.lbl_album_info, info_buf);

    /* Toggle button shows "switch to viewer" icon */
    lv_label_set_text(sg_ui_obj.lbl_grid_toggle, LV_SYMBOL_IMAGE);

    lv_obj_add_flag(sg_ui_obj.album_viewer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sg_ui_obj.btn_delete, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sg_ui_obj.grid_container, LV_OBJ_FLAG_HIDDEN);

    lv_vendor_disp_unlock();
}

static void __grid_add_image(uint32_t idx, uint16_t w, uint16_t h,
                             const uint8_t *pixels, uint32_t size, lv_color_format_t format,
                             uint16_t stride)
{
    /* Copy pixel data so the caller can free its batch immediately */
    uint8_t *buf_copy = (uint8_t *)Malloc(size);
    if (buf_copy == NULL) {
        PR_ERR("grid_add_thumb: malloc failed (idx=%u)", idx);
        return;
    }
    memcpy(buf_copy, pixels, size);

    lv_image_dsc_t *dsc = (lv_image_dsc_t *)Malloc(sizeof(lv_image_dsc_t));
    if (dsc == NULL) {
        Free(buf_copy);
        return;
    }
    memset(dsc, 0, sizeof(lv_image_dsc_t));
    dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc->header.cf = format;
    dsc->header.stride = stride;
    dsc->header.w  = w;
    dsc->header.h  = h;
    dsc->data      = buf_copy;
    dsc->data_size = size;

    lv_vendor_disp_lock();

    lv_obj_t *cell = lv_obj_create(sg_ui_obj.grid_container);
    lv_obj_set_size(cell, 80 + GRID_THUMB_GAP, 60 + GRID_THUMB_GAP);
    lv_obj_set_style_bg_color(cell, lv_color_hex(0x222222), LV_PART_MAIN);
    lv_obj_set_style_border_width(cell, 0, 0);
    lv_obj_set_style_radius(cell, 4, 0);
    lv_obj_set_style_pad_all(cell, 2, 0);
    lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
    /* Store dsc pointer so __cell_delete_cb can free it */
    lv_obj_set_user_data(cell, (void *)dsc);
    lv_obj_add_event_cb(cell, __cell_delete_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(cell, __thumb_click_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)idx);

    lv_obj_t *img = lv_image_create(cell);
    lv_image_set_src(img, dsc);
    if (h > 60) {
        lv_image_set_scale(img, 60 * LV_SCALE_NONE / h);
    }
    lv_obj_center(img);

    lv_vendor_disp_unlock();
}

void example_ui_grid_add_thumb(uint32_t idx, uint16_t w, uint16_t h,
                               const uint8_t *rgb565, uint32_t size)
{
    __grid_add_image(idx, w, h, rgb565, size, LV_COLOR_FORMAT_RGB565, w * 2);
}

void example_ui_grid_add_png(uint32_t idx, const uint8_t *data, size_t size)
{
    lv_draw_buf_t *png = example_image_decode_png(data, size);
    if (png != NULL) {
        __grid_add_image(idx, png->header.w, png->header.h, png->data,
                         png->data_size, LV_COLOR_FORMAT_ARGB8888, png->header.stride);
        lv_draw_buf_destroy(png);
    }
}

void example_ui_show_viewer(void)
{
    lv_vendor_disp_lock();

    lv_obj_add_flag(sg_ui_obj.grid_container, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sg_ui_obj.album_viewer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(sg_ui_obj.btn_delete, LV_OBJ_FLAG_HIDDEN);

    /* Toggle button shows "switch to grid" icon */
    lv_label_set_text(sg_ui_obj.lbl_grid_toggle, LV_SYMBOL_LIST);

    lv_vendor_disp_unlock();
}
