#pragma once

#include <stdbool.h>

#include "tuya_cloud_types.h"

OPERATE_RET example_pairing_init(bool (*probe_mac)(void));
BOOL_T example_pairing_start(void);
void example_pairing_stop(void);
void example_pairing_frame(const uint8_t *yuv, uint16_t width, uint16_t height);
void example_pairing_yield(void);
