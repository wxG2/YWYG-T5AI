#ifndef YWYG_WORLD_SYNC_H
#define YWYG_WORLD_SYNC_H

#include "world_art.h"

void world_sync_start(void);
void world_sync_pose(unsigned cell, WORLD_DIRECTION_E facing);
OPERATE_RET world_sync_save(WORLD_SAVE_T *world);

#endif
