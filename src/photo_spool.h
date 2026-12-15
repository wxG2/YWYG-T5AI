#ifndef PHOTO_SPOOL_H
#define PHOTO_SPOOL_H

#include "lfs.h"

#define PHOTO_SPOOL_CAPACITY 3
#define PHOTO_ID_LENGTH 32
#define PHOTO_SPOOL_ID_OFFSET 9

typedef struct {
    char name[PHOTO_SPOOL_ID_OFFSET + PHOTO_ID_LENGTH + 1];
    uint32_t length;
} PHOTO_SPOOL_ENTRY_T;

/* The caller serializes filesystem operations. Only the consumer removes the head. */
int photo_spool_init(void);
int photo_spool_enqueue(const uint8_t *jpeg, uint32_t length);
const PHOTO_SPOOL_ENTRY_T *photo_spool_head(void);
int photo_spool_open(lfs_file_t *file);
lfs_ssize_t photo_spool_read(lfs_file_t *file, uint8_t *data, lfs_size_t length);
int photo_spool_close(lfs_file_t *file);
int photo_spool_remove(void);

#endif
