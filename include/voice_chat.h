#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "chat_bridge.h"

typedef struct {
    char id[24]; /* TuyaOpen short Event ID. */
    char asr[CHAT_VOICE_TEXT_MAX + 1];
    char reply[CHAT_VOICE_TEXT_MAX + 1];
} VOICE_CHAT_TURN;

typedef enum {
    VOICE_CHAT_RECORDING,
    VOICE_CHAT_WAITING,
    VOICE_CHAT_PLAYING,
} VOICE_CHAT_PHASE;

/* Presentation only. ASR is a new final transcript when non-NULL. The reply is
 * an append-only byte span, valid for the call and not necessarily NUL-terminated. */
typedef void (*VOICE_CHAT_VIEW_CB)(unsigned generation, VOICE_CHAT_PHASE phase,
                                   const char *asr, const char *reply, size_t reply_len);

uint8_t voice_chat_get_volume(void);
void voice_chat_set_volume(uint8_t volume);
int voice_chat_prepare(void);
void voice_chat_warm_session(void);

/* Called by the voice worker. The SDK owns capture and playback on its own tasks. */
const char *voice_chat_run(const char *character_id, char *params, VOICE_CHAT_TURN *turn,
                           unsigned generation,
                           bool (*current)(unsigned), bool (*held)(unsigned),
                           VOICE_CHAT_VIEW_CB view);
