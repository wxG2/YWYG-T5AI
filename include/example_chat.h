#pragma once
#include "lvgl.h"

int example_chat_init(bool storage_ready);
void example_chat_cloud_connected(void);

struct EXAMPLE_PORTRAIT;

/* Display lock required. A successful open takes ownership of the portrait. */
bool example_chat_open(lv_obj_t *parent, const char *character_id, const char *name,
                       const char *greeting, struct EXAMPLE_PORTRAIT *portrait, unsigned frame);
void example_chat_set_frame(unsigned frame);
void example_chat_close(void);
