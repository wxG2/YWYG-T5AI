#pragma once

#include "chat_bridge.h"
#include "voice_chat.h"
#include "world_save.h"

int character_cache_init(const char *host, unsigned short port, const char *token);
void character_cache_update_world(const WORLD_SAVE_T *world);
/* Pass NULL to check readiness without copying the card. */
int character_cache_card(const char *id, CHAT_CARD *card);
char *character_cache_params(const char *id);
bool character_cache_can_save(void);
bool character_cache_voice_pending(const char *id);
/* Takes ownership of turn. The chat worker is the sole producer. */
void character_cache_save_voice(const char *id, VOICE_CHAT_TURN *turn);
void character_cache_append(const char *id, const char *user, const char *reply);
