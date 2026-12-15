#include "example_ble_link.h"

#include "tal_api.h"
#include "tal_bluetooth.h"
#include "tkl_output.h"
#include "string.h"

static bool s_started;
static bool s_notify_enabled;
static const uint8_t s_read_value[] = "YWYG READY";

static const uint8_t s_advertising_data[] = {
    0x02, 0x01, 0x06,
};

static const uint8_t message[] = "hello from T5";

static const uint8_t s_scan_response_data[] = {
    0x05, 0x09, 'Y', 'W', 'Y', 'G',
};

static void start_advertising(void)
{
    TAL_BLE_DATA_T advertising = {
        .len = sizeof(s_advertising_data),
        .p_data = (uint8_t *)s_advertising_data,
    };
    TAL_BLE_DATA_T scan_response = {
        .len = sizeof(s_scan_response_data),
        .p_data = (uint8_t *)s_scan_response_data,
    };


    OPERATE_RET rt = tal_ble_advertising_data_set(&advertising, &scan_response);
    if (rt != OPRT_OK) {
        PR_ERR("BLE advertising data setup failed: %d", rt);
        return;
    }

    rt = tal_ble_advertising_start(TUYAOS_BLE_DEFAULT_ADV_PARAM);
    if (rt != OPRT_OK) {
        PR_ERR("BLE advertising start failed: %d", rt);
        return;
    }
    PR_NOTICE("BLE test advertising as YWYG");
}

static void ble_event_callback(TAL_BLE_EVT_PARAMS_T *event)
{
    switch (event->type) {
    case TAL_BLE_STACK_INIT:
        if (event->ble_event.init != 0) {
            PR_ERR("BLE stack initialization failed: %u", event->ble_event.init);
            return;
        }
        PR_NOTICE("BLE stack initialized");
        start_advertising();
        break;

    case TAL_BLE_EVT_PERIPHERAL_CONNECT:
        if (event->ble_event.connect.result == 0) {
            PR_NOTICE("BLE phone connected");
            PR_NOTICE("BLE handles: conn=0x%04x, read=0x%04x",
                      (unsigned int)event->ble_event.connect.peer.conn_handle,
                      (unsigned int)event->ble_event.connect.peer.char_handle[TAL_COMMON_READ_CHAR_INDEX]);
            TAL_BLE_DATA_T value = {
                .len = sizeof(s_read_value) - 1,
                .p_data = (uint8_t *)s_read_value,
            };

            OPERATE_RET rt = tal_ble_server_common_read_update(&value);
            if (rt != OPRT_OK) {
                PR_ERR("BLE read value update failed: %d", rt);
            } else {
                PR_NOTICE("BLE read value ready");
            }

        } else {
            PR_WARN("BLE connection failed: %d", event->ble_event.connect.result);
        }
        break;

    case TAL_BLE_EVT_DISCONNECT:
        PR_NOTICE("BLE phone disconnected; restarting advertising");
        s_notify_enabled=false;
        start_advertising();
        break;
    
    case TAL_BLE_EVT_SUBSCRIBE:
        if (event->ble_event.subscribe.cur_notify) {
            s_notify_enabled = true;
            TAL_BLE_DATA_T data = {
                .len = sizeof(message) - 1,
                .p_data = (uint8_t *)message,
            };
            OPERATE_RET rt = tal_ble_server_common_send(&data);
            if (rt != OPRT_OK) {
                PR_ERR("BLE message send failed: %d", rt);
                return;
            }
            PR_NOTICE("BLE message sent: %s", message);
        } else {
            s_notify_enabled = false;
            PR_NOTICE("BLE phone unsubscribed from notifications");
        }
        break;
    case TAL_BLE_EVT_WRITE_REQ:{
        const TAL_BLE_DATA_REPORT_T *rx = &event->ble_event.write_report;
        
        char text[64];
        if (rx->report.p_data == NULL || rx->report.len >= sizeof(text)) {
            PR_WARN("BLE write payload invalid or too long: %u",
                    (unsigned)rx->report.len);
            break;
        }
        memcpy(text, rx->report.p_data, rx->report.len);
        text[rx->report.len] = '\0';
        if (!s_notify_enabled) {
            PR_WARN("BLE reply skipped: notifications are not subscribed");
            break;
        }
        char *response = "hello";
        if (rx->report.len == 4 && memcmp(rx->report.p_data, "ping", 4) == 0) {
            response = "pong";
        } else if (rx->report.len == 10 && memcmp(rx->report.p_data, "get_status", 10) == 0) {
            response = "status_ok";
        } else {
            response = "unknown_command";
        }

        TAL_BLE_DATA_T reply = {
            .len = strlen(response), // 剔除\0
            .p_data = (uint8_t *)response,
        };
        OPERATE_RET send_rt = tal_ble_server_common_send(&reply);
        if (send_rt != OPRT_OK) {
            PR_ERR("BLE reply send failed: %d", send_rt);
            break;
        }
        else {
            PR_NOTICE("BLE reply sent: %s", text);
            PR_NOTICE("BLE reply: %s", reply.p_data);
        }
    }
    default:
        break;
    }
}

OPERATE_RET example_ble_link_start(void)
{
    if (s_started) {
        PR_NOTICE("BLE test already started");
        return OPRT_OK;
    }

    OPERATE_RET rt = tal_ble_bt_init(TAL_BLE_ROLE_PERIPERAL, ble_event_callback);
    if (rt == OPRT_OK) {
        s_started = true;
        PR_NOTICE("BLE test initialization requested");
    }
    return rt;
}
