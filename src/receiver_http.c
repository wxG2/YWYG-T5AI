#include "receiver_http.h"
#include "camera_wifi_config.h"
#include "character_id.h"
#include "tal_memory.h"
#include "tal_network.h"
#include "tal_system.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool socket_wait(int fd, bool write, uint32_t started, uint32_t timeout)
{
    uint32_t elapsed = (uint32_t)tal_system_get_millisecond() - started;
    if (elapsed >= timeout) return false;
    TUYA_FD_SET_T ready;
    TAL_FD_ZERO(&ready);
    TAL_FD_SET(fd, &ready);
    return tal_net_select(fd + 1, write ? NULL : &ready, write ? &ready : NULL, NULL,
                          timeout - elapsed) > 0;
}

int receiver_connect(uint32_t started, uint32_t timeout)
{
    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) return -1;
    if (tal_net_set_block(fd, false) == OPRT_OK &&
        (tal_net_connect(fd, tal_net_str2addr(PHOTO_RECEIVER_IP), PHOTO_RECEIVER_PORT) == 0 ||
         (socket_wait(fd, true, started, timeout) && tal_net_getpeername(fd, NULL, NULL) == OPRT_OK))) {
        return fd;
    }
    tal_net_close(fd);
    return -1;
}

bool receiver_write(int fd, const void *data, size_t length, uint32_t started, uint32_t timeout)
{
    const uint8_t *bytes = data;
    while (length && socket_wait(fd, true, started, timeout)) {
        int count = tal_net_send(fd, bytes, length);
        if (count <= 0) break;
        bytes += count;
        length -= count;
    }
    return length == 0;
}

static int response_headers(int fd, char *response, size_t capacity, uint32_t started, uint32_t timeout,
                            char **body, size_t *body_size)
{
    size_t used = 0;
    while (used < capacity - 1 && socket_wait(fd, false, started, timeout)) {
        int count = tal_net_recv(fd, response + used, capacity - used - 1);
        if (count <= 0) break;
        used += count;
        response[used] = '\0';
        char *end = strstr(response, "\r\n\r\n");
        if (end) {
            if (body) *body = end + 4;
            if (body_size) *body_size = used - (size_t)(end + 4 - response);
            end[2] = '\0';
            int status;
            char separator;
            if (sscanf(response, "HTTP/1.%*1[01] %3d%c", &status, &separator) == 2 &&
                status >= 100 && status <= 599 && separator == ' ') return status;
            break;
        }
    }
    return -1;
}

int receiver_response(int fd, char *response, size_t capacity, uint32_t started, uint32_t timeout)
{
    return response_headers(fd, response, capacity, started, timeout, NULL, NULL);
}

static uint8_t *receiver_get_bytes(const char *path, const char *content_type, const char *extra_headers,
                                   size_t limit, size_t *size, uint32_t timeout)
{
    *size = 0;
    uint32_t started = (uint32_t)tal_system_get_millisecond();
    int fd = receiver_connect(started, timeout);
    if (fd < 0) return NULL;
    uint8_t *data = NULL;
    char request[160];
    int request_size = snprintf(request, sizeof(request),
                                "GET %s HTTP/1.0\r\nHost: %s\r\nX-YWYG-World: 1\r\n%s\r\n",
                                path, PHOTO_RECEIVER_IP, extra_headers);
    if (request_size <= 0 || (size_t)request_size >= sizeof(request) ||
        !receiver_write(fd, request, (size_t)request_size, started, timeout)) goto done;
    char header[1024], *body;
    size_t received;
    if (response_headers(fd, header, sizeof(header), started, timeout, &body, &received) != 200 ||
        !strstr(header, content_type)) goto done;
    const char *field = strstr(header, "\r\nContent-Length: ");
    if (!field) goto done;
    field += strlen("\r\nContent-Length: ");
    char *end;
    unsigned long length = strtoul(field, &end, 10);
    if (end == field || *end != '\r' || length < 33 || length > limit || received > length) goto done;
    data = Malloc(length);
    if (!data) goto done;
    memcpy(data, body, received);
    while (received < length && socket_wait(fd, false, started, timeout)) {
        int count = tal_net_recv(fd, data + received, length - received);
        if (count <= 0) break;
        received += (size_t)count;
    }
    if (received != length) {
        Free(data);
        data = NULL;
    } else {
        *size = received;
    }
done:
    tal_net_close(fd);
    return data;
}

uint8_t *receiver_get_portrait(const char *id, size_t limit, size_t *size, uint32_t timeout)
{
    *size = 0;
    if (!character_id_valid(id)) return NULL;
    char path[sizeof("/portrait/") + CHARACTER_ID_LEN];
    snprintf(path, sizeof(path), "/portrait/%s", id);
    return receiver_get_bytes(path, "\r\nContent-Type: image/png\r\n", "", limit, size, timeout);
}

uint8_t *receiver_get_world_materials(uint32_t revision, size_t limit, size_t *size, uint32_t timeout)
{
    char path[sizeof("/materials/recent/") + 8];
    snprintf(path, sizeof(path), "/materials/recent/%08lx", (unsigned long)revision);
    return receiver_get_bytes(path, "\r\nContent-Type: application/octet-stream\r\n",
                              "X-YWYG-Materials: 2\r\n", limit, size, timeout);
}
