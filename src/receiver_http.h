#ifndef YWYG_RECEIVER_HTTP_H
#define YWYG_RECEIVER_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All operations share the same start time and per-request deadline. */
int receiver_connect(uint32_t started, uint32_t timeout);
bool receiver_write(int fd, const void *data, size_t length, uint32_t started, uint32_t timeout);
int receiver_response(int fd, char *response, size_t capacity, uint32_t started, uint32_t timeout);

uint8_t *receiver_get_portrait(const char *id, size_t limit, size_t *size, uint32_t timeout);
uint8_t *receiver_get_world_materials(uint32_t revision, size_t limit, size_t *size, uint32_t timeout);

#endif
