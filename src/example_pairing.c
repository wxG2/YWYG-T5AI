#include "example_pairing.h"
#include "example_chat.h"
#include "example_ui.h"
#include "tal_api.h"

#if defined(CAMERA_PAIRING_CONFIGURED)
#include "camera_pairing_config.h"
#define PAIRING_CONFIGURED 1
#else
#define PAIRING_CONFIGURED 0
#endif

#if PAIRING_CONFIGURED
#include <stdatomic.h>

#include "cJSON.h"
#include "netconn_wifi.h"
#include "netmgr.h"
#include "quirc.h"
#include "tal_event.h"
#include "tal_kv.h"
#include "tal_time_service.h"
#include "tuya_cloud_com_defs.h"
#include "tuya_iot.h"
#if defined(CAMERA_DEBUG_CREDENTIAL_EXPORT) && CAMERA_DEBUG_CREDENTIAL_EXPORT
#include "tal_cli.h"
#endif

#define QR_WIDTH 240
#define QR_HEIGHT 240
#define WIFI_CLOSE_MS 6000
#define WIFI_TRIAL_MS 25000
#define WIFI_POLL_MS 200

static tuya_iot_client_t s_client;
static MUTEX_HANDLE s_mutex;
static SEM_HANDLE s_frame_ready;
static THREAD_HANDLE s_scanner_thread;
static uint8_t *s_frame;
static struct quirc *s_qr;
static struct quirc_code *s_qr_code;
static struct quirc_data *s_qr_data;
static BOOL_T s_scanning;
static BOOL_T s_pending;
static BOOL_T s_frame_busy;
static BOOL_T s_initialized;
static atomic_bool s_activated;
static atomic_bool s_switching;
static atomic_bool s_reconnect;
static atomic_uint s_close_done;
static unsigned s_close_request;
static bool (*s_probe_mac)(void);

#if defined(CAMERA_DEBUG_CREDENTIAL_EXPORT) && CAMERA_DEBUG_CREDENTIAL_EXPORT
static void export_credentials(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    if (!tuya_iot_activated(&s_client)) {
        tal_cli_echo("YWYG_CREDENTIALS_UNAVAILABLE\r\n");
        return;
    }
    cJSON *json = cJSON_CreateObject();
    if (!json) return;
    if (!cJSON_AddStringToObject(json, "devid", tuya_iot_devid_get(&s_client)) ||
        !cJSON_AddStringToObject(json, "secret_key", tuya_iot_seckey_get(&s_client)) ||
        !cJSON_AddStringToObject(json, "local_key", tuya_iot_localkey_get(&s_client))) {
        cJSON_Delete(json);
        return;
    }
    char *value = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!value) return;
    size_t size = strlen(value) + sizeof("YWYG_CREDENTIALS:\r\n");
    char *line = Malloc(size);
    if (line) {
        snprintf(line, size, "YWYG_CREDENTIALS:%s\r\n", value);
        tal_cli_echo(line);
        memset(line, 0, size);
        Free(line);
    }
    memset(value, 0, strlen(value));
    cJSON_free(value);
}

static cli_cmd_t s_export_command[] = {
    {.name = "ywyg_credentials", .help = "Export activated device credentials", .func = export_credentials},
};
#endif

static bool network_ready(void)
{
    netmgr_status_e status = NETMGR_LINK_DOWN;
    return netmgr_conn_get(NETCONN_AUTO, NETCONN_CMD_STATUS, &status) == OPRT_OK &&
           status != NETMGR_LINK_DOWN;
}

static void on_cloud_event(tuya_iot_client_t *client, tuya_event_msg_t *event)
{
    (void)client;
    if (event->id == TUYA_EVENT_MQTT_CONNECTED) {
        PR_NOTICE("Cloud connected");
        example_chat_cloud_connected();
        if (!atomic_load(&s_switching)) example_ui_video_status("Cloud connected");
    } else if (event->id == TUYA_EVENT_MQTT_DISCONNECT) {
        PR_WARN("Cloud disconnected");
    }
}

static int wait_for_scan(tuya_iot_config_t *config)
{
    (void)config;
    tal_mutex_lock(s_mutex);
    s_pending = TRUE;
    tal_mutex_unlock(s_mutex);
    PR_NOTICE("Ready to scan an App pairing QR code");
    return OPRT_OK;
}

static OPERATE_RET save_wifi_profile(const netconn_wifi_info_t *wifi)
{
    cJSON *saved = cJSON_CreateObject();
    if (!saved) return OPRT_MALLOC_FAILED;
    char *json = NULL;
    if (cJSON_AddStringToObject(saved, "s", wifi->ssid) &&
        cJSON_AddStringToObject(saved, "p", wifi->pswd)) {
        json = cJSON_PrintUnformatted(saved);
    }
    cJSON_Delete(saved);
    if (!json) return OPRT_MALLOC_FAILED;
    OPERATE_RET rc = tal_kv_set("netinfo", (const uint8_t *)json, strlen(json));
    cJSON_free(json);
    return rc;
}

/* The standard Wi-Fi QR format uses backslash to escape field separators. */
static bool parse_wifi_qr(const uint8_t *data, size_t len, netconn_wifi_info_t *wifi)
{
    const uint8_t *end = data + len;
    char auth[8] = {0};
    char hidden[6] = {0};
    unsigned seen = 0;
    if (len < 5 || memcmp(data, "WIFI:", 5) != 0) return false;
    data += 5;
    while (data < end && *data != ';') {
        if (end - data < 2 || data[1] != ':') return false;
        char *field;
        size_t capacity;
        unsigned bit;
        switch (*data) {
        case 'S': field = wifi->ssid; capacity = sizeof(wifi->ssid); bit = 1; break;
        case 'P': field = wifi->pswd; capacity = sizeof(wifi->pswd); bit = 2; break;
        case 'T': field = auth; capacity = sizeof(auth); bit = 4; break;
        case 'H': field = hidden; capacity = sizeof(hidden); bit = 8; break;
        default: return false;
        }
        if (seen & bit) return false;
        seen |= bit;
        data += 2;
        size_t used = 0;
        while (data < end && *data != ';') {
            if (*data == '\\' && ++data == end) return false;
            if (used + 1 >= capacity || *data < 32 || *data == 127) return false;
            field[used++] = (char)*data++;
        }
        field[used] = '\0';
        if (data == end) return false;
        ++data;
    }
    while (data < end && *data == ';') ++data;
    if (data != end || !wifi->ssid[0] || (hidden[0] && strcmp(hidden, "false") != 0)) return false;
    if (strcmp(auth, "nopass") == 0) return wifi->pswd[0] == '\0';
    return (strcmp(auth, "WPA") == 0 || strcmp(auth, "WPA2") == 0) && strlen(wifi->pswd) >= 8;
}

static bool scan_for_ssid(const char *ssid)
{
    AP_IF_S *aps = NULL;
    uint32_t count = 0;
    OPERATE_RET rc = tal_wifi_all_ap_scan(&aps, &count);
    bool found = false;
    if (rc == OPRT_OK) {
        size_t length = strlen(ssid);
        for (uint32_t i = 0; i < count; i++) {
            if (aps[i].s_len == length && memcmp(aps[i].ssid, ssid, length) == 0) {
                found = true;
                break;
            }
        }
    }
    if (aps) tal_wifi_release_ap(aps);
    PR_NOTICE("Wi-Fi scan: %u APs, target %s", (unsigned)count, found ? "found" : "unavailable");
    return found;
}

static uint32_t now_ms(void)
{
    return (uint32_t)tal_system_get_millisecond();
}

static void mark_close_processed(void *request)
{
    atomic_store(&s_close_done, (unsigned)(uintptr_t)request);
}

static bool submit_profile(netconn_wifi_info_t *wifi)
{
    /* The setter skips reconnecting in LINKUP. CLOSE runs on WORKQ_SYSTEM.
     * Let the stop work and the driver's link-down event finish before setting
     * a new profile, including when the previous attempt never got an IP. */
    if (netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_CLOSE, NULL) != OPRT_OK) return false;
    unsigned request = ++s_close_request;
    if (tal_workq_schedule(WORKQ_SYSTEM, mark_close_processed, (void *)(uintptr_t)request) != OPRT_OK) {
        return false;
    }
    uint32_t started = now_ms();
    do {
        netmgr_status_e link;
        WF_STATION_STAT_E station;
        if (atomic_load(&s_close_done) == request &&
            netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &link) == OPRT_OK &&
            link == NETMGR_LINK_DOWN &&
            tal_wifi_station_get_status(&station) == OPRT_OK &&
            station != WSS_GOT_IP && station != WSS_CONN_SUCCESS && station != WSS_CONNECTING) {
            return netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_SSID_PSWD, wifi) == OPRT_OK;
        }
        tal_system_sleep(WIFI_POLL_MS);
    } while (now_ms() - started < WIFI_CLOSE_MS);
    return false;
}

static bool wait_for_wifi_ip(NW_IP_S *ip)
{
    uint32_t started = now_ms();
    do {
        netmgr_status_e link;
        WF_STATION_STAT_E station;
        if (netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &link) == OPRT_OK &&
            link == NETMGR_LINK_UP &&
            tal_wifi_station_get_status(&station) == OPRT_OK && station == WSS_GOT_IP &&
            netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_IP, ip) == OPRT_OK &&
            ip->ip[0] && strcmp(ip->ip, "0.0.0.0") != 0) {
            return true;
        }
        tal_system_sleep(WIFI_POLL_MS);
    } while (now_ms() - started < WIFI_TRIAL_MS);
    return false;
}

static const char *switch_wifi(netconn_wifi_info_t *candidate)
{
    netconn_wifi_info_t previous = {0};
    if (netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_SSID_PSWD, &previous) != OPRT_OK || !previous.ssid[0]) {
        return "Saved Wi-Fi profile unavailable";
    }
    example_ui_video_status("Scanning for requested Wi-Fi...");
    if (!scan_for_ssid(candidate->ssid)) return "Wi-Fi not found";

    example_ui_video_status("Connecting to requested Wi-Fi...");
    NW_IP_S ip = {0};
    const char *failure = "Wi-Fi did not get an IP";
    if (submit_profile(candidate) && wait_for_wifi_ip(&ip)) {
        PR_NOTICE("Wi-Fi trial IP: %s", ip.ip);
        failure = "Mac receiver unreachable";
        if (s_probe_mac()) {
            failure = "Could not save Wi-Fi";
            if (atomic_load(&s_activated)) {
                if (save_wifi_profile(candidate) == OPRT_OK) {
                    atomic_store(&s_reconnect, true);
                    return "Wi-Fi saved; Mac reachable";
                }
                /* Restore the saved profile if the SDK reported a write error. */
                OPERATE_RET rc = save_wifi_profile(&previous);
                if (rc != OPRT_OK) PR_ERR("Could not restore saved Wi-Fi profile: %d", rc);
            }
        }
    }

    if (!atomic_load(&s_activated)) return "Cloud activation changed during Wi-Fi setup";
    PR_WARN("%s; restoring previous Wi-Fi", failure);
    example_ui_video_status("Restoring previous Wi-Fi...");
    if (!submit_profile(&previous)) return "Could not restore Wi-Fi; restart to retry";
    if (!wait_for_wifi_ip(&ip)) return "Previous Wi-Fi saved; waiting for IP";
    PR_NOTICE("Previous Wi-Fi restored: IP=%s", ip.ip);
    atomic_store(&s_reconnect, true);
    return "Switch failed; previous Wi-Fi restored";
}

static BOOL_T accept_wifi_qr(const uint8_t *payload, size_t length)
{
    netconn_wifi_info_t wifi = {0};
    if (!parse_wifi_qr(payload, length, &wifi)) return FALSE;
    tal_mutex_lock(s_mutex);
    BOOL_T proceed = s_scanning && atomic_load(&s_activated);
    if (proceed) {
        s_scanning = FALSE;
        atomic_store(&s_switching, true);
    }
    tal_mutex_unlock(s_mutex);
    if (!proceed) return FALSE;

    const char *result = switch_wifi(&wifi);
    PR_NOTICE("%s", result);
    example_ui_video_status(result);
    atomic_store(&s_switching, false);
    return TRUE;
}

static BOOL_T accept_qr(const uint8_t *payload, size_t length)
{
    if (atomic_load(&s_activated)) return accept_wifi_qr(payload, length);
    cJSON *root = cJSON_ParseWithLength((const char *)payload, length);
    if (!root) return FALSE;
    cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "s");
    cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "p");
    cJSON *token = cJSON_GetObjectItemCaseSensitive(root, "t");
    netconn_wifi_info_t wifi = {0};
    tuya_binding_info_t binding = {0};
    BOOL_T accepted = FALSE;
    BOOL_T proceed = FALSE;
    if (!cJSON_IsString(ssid) || !cJSON_IsString(password) || !cJSON_IsString(token)) goto done;
    size_t ssid_len = strlen(ssid->valuestring);
    size_t password_len = strlen(password->valuestring);
    size_t token_len = strlen(token->valuestring);
    if (ssid_len == 0 || ssid_len >= sizeof(wifi.ssid) || password_len >= sizeof(wifi.pswd) ||
        (token_len != REGION_LEN + TOKEN_LEN && token_len != REGION_LEN + TOKEN_LEN + REGIST_KEY_LEN)) goto done;
    memcpy(wifi.ssid, ssid->valuestring, ssid_len);
    memcpy(wifi.pswd, password->valuestring, password_len);
    memcpy(binding.region, token->valuestring, REGION_LEN);
    memcpy(binding.token, token->valuestring + REGION_LEN, TOKEN_LEN);
    if (token_len > REGION_LEN + TOKEN_LEN)
        memcpy(binding.regist_key, token->valuestring + REGION_LEN + TOKEN_LEN, REGIST_KEY_LEN);

    tal_mutex_lock(s_mutex);
    proceed = s_pending && s_scanning;
    if (proceed) {
        s_pending = FALSE;
        s_scanning = FALSE;
    }
    tal_mutex_unlock(s_mutex);
    if (!proceed) goto done;

    if (save_wifi_profile(&wifi) != OPRT_OK) goto done;

    if (netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_SSID_PSWD, &wifi) != OPRT_OK ||
        tal_event_publish(EVENT_LINK_ACTIVATE, &binding) != OPRT_OK) {
        PR_ERR("Failed to submit pairing details");
        goto done;
    }
    example_ui_video_status("Connecting to cloud...");
    accepted = TRUE;
done:
    if (!accepted && proceed) {
        tal_mutex_lock(s_mutex);
        s_pending = TRUE;
        tal_mutex_unlock(s_mutex);
        example_ui_video_status("Pairing failed; go back and retry");
    }
    cJSON_Delete(root);
    return accepted;
}

static void scan_task(void *arg)
{
    (void)arg;
    for (;;) {
        tal_semaphore_wait_forever(s_frame_ready);
        uint8_t *pixels = quirc_begin(s_qr, NULL, NULL);
        memcpy(pixels, s_frame, QR_WIDTH * QR_HEIGHT);
        quirc_end(s_qr);
        for (int i = 0; i < quirc_count(s_qr); i++) {
            quirc_extract(s_qr, i, s_qr_code);
            if (quirc_decode(s_qr_code, s_qr_data) == QUIRC_SUCCESS &&
                accept_qr(s_qr_data->payload, s_qr_data->payload_len)) break;
        }
        tal_mutex_lock(s_mutex);
        s_frame_busy = FALSE;
        tal_mutex_unlock(s_mutex);
    }
}

OPERATE_RET example_pairing_init(bool (*probe_mac)(void))
{
    s_probe_mac = probe_mac;
    OPERATE_RET rc = tal_mutex_create_init(&s_mutex);
    if (rc != OPRT_OK) return rc;
    rc = tal_semaphore_create_init(&s_frame_ready, 0, 1);
    if (rc != OPRT_OK) return rc;
    s_frame = Malloc(QR_WIDTH * QR_HEIGHT);
    s_qr = quirc_new();
    s_qr_code = Malloc(sizeof(*s_qr_code));
    s_qr_data = Malloc(sizeof(*s_qr_data));
    if (!s_frame || !s_qr || !s_qr_code || !s_qr_data ||
        quirc_resize(s_qr, QR_WIDTH, QR_HEIGHT) < 0) return OPRT_MALLOC_FAILED;
    THREAD_CFG_T scanner = {.thrdname = "qr_scan", .stackDepth = 24576, .priority = THREAD_PRIO_2};
    rc = tal_thread_create_and_start(&s_scanner_thread, NULL, NULL, scan_task, NULL, &scanner);
    if (rc != OPRT_OK) return rc;
    rc = tal_time_service_init();
    if (rc != OPRT_OK) return rc;
    tuya_iot_config_t config = {
        .productkey = CAMERA_PRODUCT_ID, .uuid = CAMERA_DEVICE_UUID,
        .authkey = CAMERA_DEVICE_AUTHKEY, .software_ver = PROJECT_VERSION,
        .event_handler = on_cloud_event, .network_check = network_ready,
    };
    rc = tuya_iot_init(&s_client, &config);
    if (rc != OPRT_OK) return rc;
#if defined(CAMERA_DEBUG_CREDENTIAL_EXPORT) && CAMERA_DEBUG_CREDENTIAL_EXPORT
    rc = tal_cli_init();
    if (rc != OPRT_OK) return rc;
    rc = tal_cli_cmd_register(s_export_command, sizeof(s_export_command) / sizeof(s_export_command[0]));
    if (rc != OPRT_OK) return rc;
#endif
    rc = netmgr_init(NETCONN_WIFI);
    if (rc != OPRT_OK) return rc;
    rc = tuya_iot_token_get_port_register(&s_client, wait_for_scan);
    if (rc != OPRT_OK) return rc;
    rc = tuya_iot_start(&s_client);
    if (rc == OPRT_OK) {
        atomic_store(&s_activated, tuya_iot_activated(&s_client));
        s_initialized = TRUE;
    }
    return rc;
}

BOOL_T example_pairing_start(void)
{
    if (!s_initialized) return FALSE;
    tal_mutex_lock(s_mutex);
    bool activated = atomic_load(&s_activated);
    BOOL_T ready = !atomic_load(&s_switching) && (activated || s_pending);
    s_scanning = ready;
    tal_mutex_unlock(s_mutex);
    if (ready) example_ui_video_status(activated ? "Point camera at Wi-Fi QR" : "Point camera at App QR");
    return ready;
}

void example_pairing_stop(void)
{
    if (!s_mutex) return;
    tal_mutex_lock(s_mutex);
    s_scanning = FALSE;
    tal_mutex_unlock(s_mutex);
}

void example_pairing_frame(const uint8_t *yuv, uint16_t width, uint16_t height)
{
    if (!s_initialized || width != QR_WIDTH * 2 || height != QR_HEIGHT * 2) return;
    tal_mutex_lock(s_mutex);
    if (s_scanning && !s_frame_busy) {
        s_frame_busy = TRUE;
        for (size_t y = 0; y < QR_HEIGHT; y++) {
            for (size_t x = 0; x < QR_WIDTH; x++)
                s_frame[y * QR_WIDTH + x] = yuv[((y * 2 * width) + x * 2) * 2 + 1];
        }
        tal_semaphore_post(s_frame_ready);
    }
    tal_mutex_unlock(s_mutex);
}

void example_pairing_yield(void)
{
    if (!s_initialized) return;
    if (atomic_exchange(&s_reconnect, false) && tuya_iot_activated(&s_client)) {
        tuya_iot_reconnect(&s_client);
    }
    tuya_iot_yield(&s_client);
    atomic_store(&s_activated, tuya_iot_activated(&s_client));
}
#else
OPERATE_RET example_pairing_init(bool (*probe_mac)(void)) { (void)probe_mac; return OPRT_NOT_SUPPORTED; }
BOOL_T example_pairing_start(void) { return FALSE; }
void example_pairing_stop(void) {}
void example_pairing_frame(const uint8_t *yuv, uint16_t width, uint16_t height)
{ (void)yuv; (void)width; (void)height; }
void example_pairing_yield(void) {}
#endif
