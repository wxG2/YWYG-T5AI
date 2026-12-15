#include "chat_bridge.h"
#include "character_id.h"

#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "tal_log.h"
#include "tal_network.h"
#include "tal_system.h"

#define CHAT_LINE_MAX 8192
#define CHAT_REQUEST_MAX 4096
#define VOICE_COMMIT_MAX 65536
#define VOICE_CONTEXT_MAX (16384 + CHAT_LINE_MAX)
#define CHAT_TIMEOUT_MS 200000
#define INFO_TIMEOUT_MS 5000

/* The T5 blocking receive waits in select() before the socket timeout applies. */
static int wait_io(int fd, bool writable, SYS_TIME_T started, unsigned timeout_ms)
{
    SYS_TIME_T elapsed = tal_system_get_millisecond() - started;
    TUYA_FD_SET_T ready;
    if (elapsed >= timeout_ms || tal_net_fd_zero(&ready) != OPRT_OK ||
        tal_net_fd_set(fd, &ready) != OPRT_OK) return -1;
    return tal_net_select(fd + 1, writable ? NULL : &ready, writable ? &ready : NULL,
                          NULL, (uint32_t)(timeout_ms - elapsed)) > 0 ? 0 : -1;
}

static bool io_retry(void)
{
    int error = tal_net_get_errno();
    return error == UNW_EWOULDBLOCK || error == UNW_EAGAIN || error == UNW_EINTR;
}

static int send_all(int fd, const char *data, size_t len, SYS_TIME_T started, unsigned timeout_ms)
{
    while (len) {
        if (wait_io(fd, true, started, timeout_ms) < 0) return -1;
        int n = tal_net_send(fd, data, (uint32_t)len);
        if (n < 0 && io_retry()) continue;
        if (n <= 0) return -1;
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static cJSON *exchange(int fd, const cJSON *request, size_t request_max, size_t response_max,
                       SYS_TIME_T started, unsigned timeout_ms)
{
    char *encoded = NULL;
    char *line = NULL;
    cJSON *response = NULL;
    if (!(encoded = cJSON_PrintUnformatted(request)) || strlen(encoded) + 1 > request_max ||
        send_all(fd, encoded, strlen(encoded), started, timeout_ms) ||
        send_all(fd, "\n", 1, started, timeout_ms) ||
        !(line = malloc(response_max + 1))) goto done;
    size_t used = 0;
    while (used < response_max) {
        if (wait_io(fd, false, started, timeout_ms) < 0) goto done;
        int received = tal_net_recv(fd, line + used, (uint32_t)(response_max - used));
        if (received < 0 && io_retry()) continue;
        if (received <= 0) goto done;
        char *end = memchr(line + used, '\n', (size_t)received);
        used += (size_t)received;
        if (end) {
            /* Requests are strictly sequential. Reject unsolicited or concatenated replies. */
            if (end != line + used - 1 || memchr(line, '\0', used)) goto done;
            line[used - 1] = '\0';
            response = cJSON_ParseWithLengthOpts(line, used, NULL, 1);
            break;
        }
    }
done:
    free(line);
    if (encoded) cJSON_free(encoded);
    return response;
}

static int connect_info(int fd, TUYA_IP_ADDR_T address, unsigned short port, SYS_TIME_T started)
{
    if (tal_net_set_block(fd, false) != OPRT_OK) return -1;
    if (tal_net_connect(fd, address, port) != 0) {
        /* A failed connection can also mark the socket writable. */
        if (wait_io(fd, true, started, INFO_TIMEOUT_MS) < 0 ||
            tal_net_getpeername(fd, NULL, NULL) != OPRT_OK) return -1;
    }
    return 0;
}

static int exchange_handshake(const char *host, unsigned short port, const char *mode,
                              const cJSON *request, size_t request_max, size_t response_max,
                              cJSON **response)
{
    if (!host) return -1;
    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) return -1;
    SYS_TIME_T started = tal_system_get_millisecond();
    TUYA_IP_ADDR_T address = tal_net_str2addr(host);
    int connected = connect_info(fd, address, port, started);
    const char *failure = "connect failed";
    if (connected == 0) {
        cJSON *reply = exchange(fd, request, request_max, response_max, started, INFO_TIMEOUT_MS);
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(reply, "ready"))) {
            *response = reply;
            return fd;
        }
        failure = reply ? "request rejected" : "missing or invalid reply";
        cJSON_Delete(reply);
    }
    PR_WARN("Chat bridge %s: %s at %s:%u after %u ms", mode ? mode : "chat", failure, host,
            (unsigned)port, (unsigned)(tal_system_get_millisecond() - started));
    tal_net_close(fd);
    return -1;
}

static cJSON *make_handshake(const char *character_id, const char *mode, const char *token)
{
    if (!character_id_valid(character_id)) return NULL;
    cJSON *request = cJSON_CreateObject();
    if (request && cJSON_AddStringToObject(request, "character_id", character_id) &&
        (!mode || cJSON_AddStringToObject(request, "mode", mode)) &&
        (!token || cJSON_AddStringToObject(request, "token", token))) return request;
    cJSON_Delete(request);
    return NULL;
}

static int open_handshake(const char *host, unsigned short port, const char *character_id,
                          const char *mode, const char *token, size_t response_max, cJSON **response)
{
    cJSON *request = make_handshake(character_id, mode, token);
    if (!request) return -1;
    int fd = exchange_handshake(host, port, mode, request, CHAT_REQUEST_MAX, response_max, response);
    cJSON_Delete(request);
    return fd;
}

int chat_bridge_open(const char *host, unsigned short port, const char *character_id)
{
    cJSON *response = NULL;
    int fd = open_handshake(host, port, character_id, NULL, NULL, CHAT_LINE_MAX, &response);
    cJSON_Delete(response);
    return fd;
}

int chat_bridge_get_info(const char *host, unsigned short port, const char *token,
                         const char *character_id, char *name, size_t name_cap,
                         char *greeting, size_t greeting_cap)
{
    if (!name || !name_cap || !greeting || !greeting_cap) return -1;
    cJSON *response = NULL;
    int fd = open_handshake(host, port, character_id, "info", token, CHAT_LINE_MAX, &response);
    if (fd < 0) return -1;
    chat_bridge_close(fd);
    const char *name_text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "name"));
    const char *greeting_text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "first_greeting"));
    int result = -1;
    if (name_text && greeting_text) {
        size_t name_len = strlen(name_text);
        size_t greeting_len = strlen(greeting_text);
        if (name_len < name_cap && greeting_len < greeting_cap) {
            memcpy(name, name_text, name_len + 1);
            memcpy(greeting, greeting_text, greeting_len + 1);
            result = 0;
        }
    }
    cJSON_Delete(response);
    return result;
}

int chat_bridge_send(int fd, const char *text, char *reply, size_t reply_capacity)
{
    if (fd < 0 || !text || !*text || strlen(text) > 2048 || !reply || !reply_capacity) return -1;
    cJSON *request = cJSON_CreateObject();
    cJSON *response = NULL;
    if (request && cJSON_AddStringToObject(request, "text", text))
        response = exchange(fd, request, CHAT_REQUEST_MAX, CHAT_LINE_MAX,
                            tal_system_get_millisecond(), CHAT_TIMEOUT_MS);
    cJSON_Delete(request);
    cJSON *item = cJSON_GetObjectItemCaseSensitive(response, "text");
    int result = -1;
    if (cJSON_IsString(item) && strlen(item->valuestring) < reply_capacity) {
        memcpy(reply, item->valuestring, strlen(item->valuestring) + 1);
        result = 0;
    }
    cJSON_Delete(response);
    return result;
}

char *chat_bridge_voice_context(const char *host, unsigned short port, const char *token,
                                const char *character_id, CHAT_CARD *card)
{
    cJSON *response = NULL;
    cJSON *request = make_handshake(character_id, "voice_context", token);
    int fd = -1;
    if (request && cJSON_AddBoolToObject(request, "include_card", true))
        fd = exchange_handshake(host, port, "voice_context", request, CHAT_REQUEST_MAX, VOICE_CONTEXT_MAX, &response);
    cJSON_Delete(request);
    if (fd < 0) return NULL;
    chat_bridge_close(fd);
    const char *background = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "character_bg"));
    const char *history = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "history"));
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "name"));
    const char *greeting = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "first_greeting"));
    if (card && name && greeting && strlen(name) < sizeof(card->name) &&
        strlen(greeting) < sizeof(card->greeting)) {
        strcpy(card->name, name);
        strcpy(card->greeting, greeting);
    }
    cJSON *params = cJSON_CreateObject();
    char *serialized = NULL;
    if (params && background && *background && history && *history) {
        cJSON *bg = cJSON_AddObjectToObject(params, "CHARACTER_BG");
        cJSON *prior = cJSON_AddObjectToObject(params, "HISTORY");
        if (bg && prior && cJSON_AddStringToObject(bg, "value", background) &&
            cJSON_AddStringToObject(prior, "value", history)) serialized = cJSON_PrintUnformatted(params);
    }
    cJSON_Delete(params);
    cJSON_Delete(response);
    if (serialized && strlen(serialized) > CHAT_VOICE_PARAMS_MAX) {
        cJSON_free(serialized);
        serialized = NULL;
    }
    return serialized;
}

int chat_bridge_voice_commit(const char *host, unsigned short port, const char *token, const char *character_id,
                             const char *turn_id, const char *asr, const char *reply)
{
    const char *mode = "voice_commit";
    cJSON *request = make_handshake(character_id, mode, token);
    cJSON *response = NULL;
    int fd = -1;
    if (request && cJSON_AddStringToObject(request, "turn_id", turn_id) &&
        cJSON_AddStringToObject(request, "asr", asr) && cJSON_AddStringToObject(request, "reply", reply)) {
        fd = exchange_handshake(host, port, mode, request, VOICE_COMMIT_MAX, CHAT_LINE_MAX, &response);
    }
    cJSON_Delete(response);
    cJSON_Delete(request);
    chat_bridge_close(fd);
    return fd < 0 ? -1 : 0;
}

void chat_bridge_close(int fd)
{
    if (fd >= 0) tal_net_close(fd);
}
