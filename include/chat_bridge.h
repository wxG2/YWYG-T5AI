#pragma once

#include <stddef.h>

#define CHAT_VOICE_TEXT_MAX 8192
#define CHAT_VOICE_PARAMS_MAX 15000
#define CHAT_CARD_NAME_CAP 129
#define CHAT_CARD_GREETING_CAP 1025

typedef struct {
    char name[CHAT_CARD_NAME_CAP];
    char greeting[CHAT_CARD_GREETING_CAP];
} CHAT_CARD;

/* All calls block and must run on a worker, never in an LVGL callback.
 * Open once per conversation, exchange turns serially, and close on any error. */
int chat_bridge_open(const char *host, unsigned short port, const char *character_id);
/* Fetch card text on a separate connection. Buffers must fit the full strings.
 * The optional token is forwarded in the handshake. */
int chat_bridge_get_info(const char *host, unsigned short port, const char *token,
                         const char *character_id, char *name, size_t name_cap,
                         char *greeting, size_t greeting_cap);
int chat_bridge_send(int fd, const char *text, char *reply, size_t reply_capacity);
/* Context returns a cJSON-allocated custom.param object for the next EventStart. */
char *chat_bridge_voice_context(const char *host, unsigned short port, const char *token,
                                const char *character_id, CHAT_CARD *card);
int chat_bridge_voice_commit(const char *host, unsigned short port, const char *token, const char *character_id,
                             const char *turn_id, const char *asr, const char *reply);
void chat_bridge_close(int fd);
