#ifndef YWYG_CHARACTER_ID_H
#define YWYG_CHARACTER_ID_H

#include <stdbool.h>
#include <stddef.h>

#define CHARACTER_ID_LEN 32

static inline bool character_id_valid(const char *id)
{
    if (!id || !id[0]) return false;
    for (size_t i = 0; i <= CHARACTER_ID_LEN; ++i) {
        unsigned char c = (unsigned char)id[i];
        if (c == '\0') return true;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return false;
}

#endif
