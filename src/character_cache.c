#include "character_cache.h"

#include <string.h>
#include "cJSON.h"
#include "tal_api.h"
#include "tal_wifi.h"

#define HISTORY_LIMIT 6000
#define HISTORY_TURNS 10
#define PENDING_TURNS 8
#define RETRY_MS 5000

typedef struct {
    char id[CHARACTER_ID_LEN + 1];
    unsigned version;
    SYS_TIME_T attempted;
    CHAT_CARD card;
    char *params;
    bool ready;
} CACHE_ENTRY;

typedef struct {
    char id[CHARACTER_ID_LEN + 1];
    SYS_TIME_T attempted;
    VOICE_CHAT_TURN *turn;
} PENDING_TURN;

static CACHE_ENTRY s_cache[WORLD_ASSET_COUNT];
static PENDING_TURN s_pending[PENDING_TURNS];
static unsigned s_pending_count;
static MUTEX_HANDLE s_lock;
static SEM_HANDLE s_wake;
static THREAD_HANDLE s_thread;
static const char *s_host;
static const char *s_token;
static unsigned short s_port;

static CACHE_ENTRY *find_entry(const char *id)
{
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        if (!strcmp(s_cache[i].id, id)) return &s_cache[i];
    }
    return NULL;
}

static bool world_contains(const WORLD_SAVE_T *world, uint32_t used, const char *id)
{
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        if ((used & (1u << i)) && !strcmp(world->character_ids[i], id)) return true;
    }
    return false;
}

void character_cache_update_world(const WORLD_SAVE_T *world)
{
    if (!s_lock) return;
    uint32_t used = world_save_used_slots(world);
    tal_mutex_lock(s_lock);
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        CACHE_ENTRY *entry = &s_cache[i];
        if (entry->id[0] && !world_contains(world, used, entry->id)) {
            if (entry->params) Free(entry->params);
            entry->params = NULL;
            entry->id[0] = '\0';
            entry->ready = false;
            ++entry->version;
        }
    }
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        const char *id = world->character_ids[i];
        if (!(used & (1u << i)) || !id[0] || find_entry(id)) continue;
        CACHE_ENTRY *slot = find_entry("");
        if (!slot) break;
        strcpy(slot->id, id);
        slot->attempted = 0;
    }
    tal_mutex_unlock(s_lock);
    tal_semaphore_post(s_wake);
}

int character_cache_card(const char *id, CHAT_CARD *card)
{
    if (!s_lock) return -1;
    tal_mutex_lock(s_lock);
    CACHE_ENTRY *entry = find_entry(id);
    bool ready = entry && entry->ready;
    if (ready && card) *card = entry->card;
    tal_mutex_unlock(s_lock);
    return ready ? 0 : -1;
}

char *character_cache_params(const char *id)
{
    if (!s_lock) return NULL;
    tal_mutex_lock(s_lock);
    CACHE_ENTRY *entry = find_entry(id);
    const char *params = entry ? entry->params : NULL;
    size_t len = params ? strlen(params) + 1 : 0;
    char *copy = len ? Malloc(len) : NULL;
    if (copy) memcpy(copy, params, len);
    tal_mutex_unlock(s_lock);
    return copy;
}

static bool add_message(cJSON *history, const char *role, const char *text)
{
    cJSON *message = cJSON_CreateObject();
    if (message && cJSON_AddStringToObject(message, "role", role) &&
        cJSON_AddStringToObject(message, "content", text) && cJSON_AddItemToArray(history, message))
        return true;
    cJSON_Delete(message);
    return false;
}

static bool set_params(CACHE_ENTRY *entry, const char *params)
{
    size_t len = strlen(params) + 1;
    char *copy = Malloc(len);
    if (!copy) return false;
    memcpy(copy, params, len);
    if (entry->params) Free(entry->params);
    entry->params = copy;
    return true;
}

/* Keep the newest contiguous suffix of complete turns within the same budgets as Mac. */
static bool append_locked(CACHE_ENTRY *entry, const char *user, const char *reply)
{
    if (!entry || !entry->params) return false;
    cJSON *params = cJSON_Parse(entry->params);
    cJSON *value = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(params, "HISTORY"), "value");
    const char *prior = cJSON_GetStringValue(value);
    cJSON *history = prior ? cJSON_Parse(prior) : NULL;
    char *updated = NULL;
    if (cJSON_IsArray(history) && add_message(history, "user", user) &&
        add_message(history, "assistant", reply)) {
        int count = cJSON_GetArraySize(history);
        for (;;) {
            if (count <= HISTORY_TURNS * 2) {
                char *text = cJSON_PrintUnformatted(history);
                if (!text) break;
                bool fits = strlen(text) <= HISTORY_LIMIT;
                if (fits && cJSON_SetValuestring(value, text)) updated = cJSON_PrintUnformatted(params);
                cJSON_free(text);
                if (updated && strlen(updated) <= CHAT_VOICE_PARAMS_MAX) break;
                cJSON_free(updated);
                updated = NULL;
            }
            if (count < 2) break;
            cJSON_DeleteItemFromArray(history, 0);
            cJSON_DeleteItemFromArray(history, 0);
            count -= 2;
        }
    }
    cJSON_Delete(history);
    cJSON_Delete(params);
    bool saved = updated && set_params(entry, updated);
    cJSON_free(updated);
    return saved;
}

void character_cache_append(const char *id, const char *user, const char *reply)
{
    if (!s_lock) return;
    tal_mutex_lock(s_lock);
    CACHE_ENTRY *entry = find_entry(id);
    if (entry && entry->params && !append_locked(entry, user, reply))
        PR_WARN("Could not update cached history for %s", id);
    tal_mutex_unlock(s_lock);
}

bool character_cache_can_save(void)
{
    if (!s_lock) return false;
    tal_mutex_lock(s_lock);
    bool available = s_pending_count < PENDING_TURNS;
    tal_mutex_unlock(s_lock);
    return available;
}

void character_cache_save_voice(const char *id, VOICE_CHAT_TURN *turn)
{
    tal_mutex_lock(s_lock);
    CACHE_ENTRY *entry = find_entry(id);
    if (entry && !append_locked(entry, turn->asr, turn->reply))
        PR_WARN("Could not update cached history for %s", id);
    PENDING_TURN *pending = &s_pending[s_pending_count++];
    strcpy(pending->id, id);
    pending->turn = turn;
    pending->attempted = 0;
    tal_mutex_unlock(s_lock);
    tal_semaphore_post(s_wake);
}

static bool has_pending(const char *id, unsigned before)
{
    for (unsigned i = 0; i < before; ++i) {
        if (!strcmp(s_pending[i].id, id)) return true;
    }
    return false;
}

bool character_cache_voice_pending(const char *id)
{
    if (!s_lock) return false;
    tal_mutex_lock(s_lock);
    bool pending = has_pending(id, s_pending_count);
    tal_mutex_unlock(s_lock);
    return pending;
}

static bool due(SYS_TIME_T now, SYS_TIME_T attempted)
{
    return !attempted || now - attempted >= RETRY_MS;
}

static bool sync_turn(void)
{
    SYS_TIME_T now = tal_system_get_millisecond();
    tal_mutex_lock(s_lock);
    unsigned i = 0;
    while (i < s_pending_count && (!due(now, s_pending[i].attempted) || has_pending(s_pending[i].id, i))) ++i;
    if (i == s_pending_count) {
        tal_mutex_unlock(s_lock);
        return false;
    }
    PENDING_TURN job = s_pending[i];
    s_pending[i].attempted = now;
    tal_mutex_unlock(s_lock);

    VOICE_CHAT_TURN *turn = job.turn;
    int result = chat_bridge_voice_commit(s_host, s_port, s_token, job.id, turn->id, turn->asr, turn->reply);
    tal_mutex_lock(s_lock);
    if (result == 0) {
        --s_pending_count;
        memmove(&s_pending[i], &s_pending[i + 1], (s_pending_count - i) * sizeof(PENDING_TURN));
        PR_NOTICE("Voice history synced id=%s elapsed_ms=%u pending=%u", turn->id,
                  (unsigned)(tal_system_get_millisecond() - now), s_pending_count);
        Free(turn);
    } else {
        s_pending[i].attempted = tal_system_get_millisecond();
    }
    tal_mutex_unlock(s_lock);
    return true;
}

static bool fetch_character(void)
{
    SYS_TIME_T now = tal_system_get_millisecond();
    tal_mutex_lock(s_lock);
    CACHE_ENTRY *entry = NULL;
    for (unsigned i = 0; i < WORLD_ASSET_COUNT; ++i) {
        CACHE_ENTRY *candidate = &s_cache[i];
        if (candidate->id[0] && !candidate->ready && due(now, candidate->attempted) &&
            !has_pending(candidate->id, s_pending_count)) {
            entry = candidate;
            break;
        }
    }
    if (!entry) {
        tal_mutex_unlock(s_lock);
        return false;
    }
    char id[CHARACTER_ID_LEN + 1];
    strcpy(id, entry->id);
    unsigned version = entry->version;
    tal_mutex_unlock(s_lock);

    CHAT_CARD card = {0};
    char *params = *s_token ? chat_bridge_voice_context(s_host, s_port, s_token, id, &card) : NULL;
    bool ready = params != NULL;
    if (!card.name[0] && (ready || !*s_token)) {
        int result = chat_bridge_get_info(s_host, s_port, NULL, id, card.name, sizeof(card.name),
                                          card.greeting, sizeof(card.greeting));
        if (!*s_token) ready = result == 0;
    }
    if (!card.name[0]) strcpy(card.name, id);
    tal_mutex_lock(s_lock);
    if (entry->version == version) {
        entry->attempted = tal_system_get_millisecond();
        if (ready && (!params || set_params(entry, params))) {
            entry->card = card;
            entry->ready = true;
            PR_NOTICE("World character cached id=%s elapsed_ms=%u", id, (unsigned)(entry->attempted - now));
        }
    }
    tal_mutex_unlock(s_lock);
    cJSON_free(params);
    return true;
}

static void cache_worker(void *arg)
{
    (void)arg;
    for (;;) {
        WF_STATION_STAT_E status;
        if (tal_wifi_station_get_status(&status) == OPRT_OK && status == WSS_GOT_IP) {
            bool synced = sync_turn();
            if (fetch_character() || synced) continue;
        }
        tal_semaphore_wait(s_wake, RETRY_MS);
    }
}

int character_cache_init(const char *host, unsigned short port, const char *token)
{
    s_host = host;
    s_port = port;
    s_token = token;
    if (tal_mutex_create_init(&s_lock) != OPRT_OK) return -1;
    if (tal_semaphore_create_init(&s_wake, 0, 1) == OPRT_OK) {
        THREAD_CFG_T cfg = {.thrdname = "character_cache", .stackDepth = 6144, .priority = THREAD_PRIO_2};
        if (tal_thread_create_and_start(&s_thread, NULL, NULL, cache_worker, NULL, &cfg) == OPRT_OK) return 0;
        tal_semaphore_release(s_wake);
    }
    tal_mutex_release(s_lock);
    s_lock = NULL;
    return -1;
}
