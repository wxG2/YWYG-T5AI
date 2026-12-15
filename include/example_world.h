#ifndef YWYG_EXAMPLE_WORLD_H
#define YWYG_EXAMPLE_WORLD_H

#include "lvgl.h"

typedef enum {
    WORLD_COMMAND_CLOSE,
    WORLD_COMMAND_PREV,
    WORLD_COMMAND_NEXT,
    WORLD_COMMAND_REFRESH,
    WORLD_COMMAND_PUT,
    WORLD_COMMAND_RECALL,
    WORLD_COMMAND_DELETE,
    WORLD_COMMAND_INTERACT,
    WORLD_COMMAND_CARD_PROFILE,
    WORLD_COMMAND_CHAT,
} WORLD_COMMAND_E;

typedef bool (*WORLD_SCHEDULE_CB)(WORLD_COMMAND_E command);

/* Open and dispatch are called by the existing UI action task. */
void example_world_open(lv_obj_t *home, bool storage_ready, WORLD_SCHEDULE_CB schedule);
void example_world_dispatch(WORLD_COMMAND_E command);

#endif
