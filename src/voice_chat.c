#include "voice_chat.h"
#include "ai_audio_input.h"
#include "ai_audio_player.h"
#include "ai_user_event.h"
#include "character_id.h"
#include "cJSON.h"
#include "tal_api.h"
#include "tal_event_info.h"
#include "tdl_audio_manage.h"
#include "tuya_ai_agent.h"

#include <stdatomic.h>
#include <string.h>

#define RECORD_MS 30000
#define CONNECT_MS 20000
#define RESPONSE_MS 60000
#define TEXT_PACKET_MAX 16384
#define CAPTION_UPDATE_MS 90

/* The empty solution code selects the device's configured Agent, as in HOLD. */
static char s_agent[] = "";
static char s_session_role[CHARACTER_ID_LEN + 1];
static bool s_agent_ready;
static bool s_recorder_ready;
static bool s_player_ready;
static bool s_receivers_ready;
static MUTEX_HANDLE s_lock;
static MUTEX_HANDLE s_audio_rx_lock;
static AI_BIZ_RECV_CB s_sdk_audio_recv;
static atomic_uint s_link_epoch;
static atomic_uchar s_volume = 70;
static atomic_uint s_mic_bytes;
static atomic_int s_mic_error;
static unsigned s_mic_peak;

/* The worker owns input and Session changes. SDK callbacks collect the current Event. */
static bool s_input_pending;
static bool s_stop_queued;
static unsigned s_input_epoch;
static bool s_discard_session;
static VOICE_CHAT_TURN *s_turn;
static char *s_text;
static size_t s_text_len;
static size_t s_reply_len;
static unsigned s_asr_revision;
static const char *s_error;
static bool s_event_ended;
static bool s_asr_final;
static bool s_tts_received;
static bool s_tts_ended;
static bool s_play_started;
static bool s_play_finished;

uint8_t voice_chat_get_volume(void)
{
    return atomic_load(&s_volume);
}

void voice_chat_set_volume(uint8_t volume)
{
    atomic_store(&s_volume, volume);
}

/* Same 80 ms slices and SDK input task as your_chat_bot HOLD. */
static int mic_slice(uint8_t *data, uint16_t len)
{
    if (!tuya_ai_agent_is_ready()) return OPRT_RESOURCE_NOT_READY;
    for (unsigned i = 0; i + 1 < len; i += 2) {
        int sample = (int16_t)(data[i] | (data[i + 1] << 8));
        unsigned amplitude = sample < 0 ? -sample : sample;
        if (amplitude > s_mic_peak) s_mic_peak = amplitude;
    }
    uint64_t now = tal_system_get_millisecond();
    OPERATE_RET rc = tuya_ai_audio_input_s(s_agent, now, now, data, len, len);
    if (rc == OPRT_OK) atomic_fetch_add(&s_mic_bytes, len);
    else atomic_store(&s_mic_error, rc);
    return rc;
}

static void consume_text(const cJSON *root)
{
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "bizType"));
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!type) return;
    if (strcmp(type, "ASR") == 0) {
        const cJSON *eof = cJSON_GetObjectItemCaseSensitive(root, "eof");
        if (!cJSON_IsTrue(eof) && !(cJSON_IsNumber(eof) && eof->valueint != 0)) return;
        const char *asr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "text"));
        size_t len = asr ? strlen(asr) : 0;
        s_asr_final = true;
        PR_NOTICE("Voice ASR id=%s has_text=%u bytes=%u", s_turn->id, asr != NULL, (unsigned)len);
        if (len > CHAT_VOICE_TEXT_MAX) s_error = "Transcript too long";
        else if (len) {
            strcpy(s_turn->asr, asr);
            ++s_asr_revision;
        }
    } else if (strcmp(type, "NLG") == 0) {
        const char *content = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "content"));
        if (!content) return;
        size_t len = strlen(content);
        if (len > CHAT_VOICE_TEXT_MAX - s_reply_len) {
            s_error = "Reply too long";
        } else {
            memcpy(s_turn->reply + s_reply_len, content, len + 1);
            s_reply_len += len;
        }
    }
}

static OPERATE_RET receive_text(AI_BIZ_ATTR_INFO_T *attr, AI_BIZ_HEAD_INFO_T *head,
                                void *data, void *user)
{
    (void)attr;
    (void)user;
    if (!head || !data) return OPRT_OK;
    tal_mutex_lock(s_lock);
    if (!s_turn || s_error || s_event_ended) goto out;
    if (head->data_type == AI_BIZ_DATA_TYPE_JSON) {
        consume_text(data);
        goto out;
    }
    if (head->len > TEXT_PACKET_MAX - s_text_len) {
        s_error = "Text packet too long";
        goto out;
    }
    memcpy(s_text + s_text_len, data, head->len);
    s_text_len += head->len;

    /* The workflow may split a JSON envelope or send several in a text packet. */
    size_t offset = 0;
    while (offset < s_text_len && !s_error) {
        char ch = s_text[offset];
        if (ch && strchr(" \r\n\t", ch)) {
            ++offset;
            continue;
        }
        const char *end = NULL;
        cJSON *root = cJSON_ParseWithLengthOpts(s_text + offset, s_text_len - offset, &end, false);
        if (!root) break;
        consume_text(root);
        cJSON_Delete(root);
        offset = (size_t)(end - s_text);
    }
    memmove(s_text, s_text + offset, s_text_len - offset);
    s_text_len -= offset;
out:
    tal_mutex_unlock(s_lock);
    return OPRT_OK;
}

static OPERATE_RET receive_audio(AI_BIZ_ATTR_INFO_T *attr, AI_BIZ_HEAD_INFO_T *head,
                                 void *data, void *user)
{
    /* Serialize SDK audio dispatch with cancellation. The player can call back synchronously. */
    tal_mutex_lock(s_audio_rx_lock);
    tal_mutex_lock(s_lock);
    bool accept = s_turn && !s_error && !s_event_ended;
    if (accept && head->len) s_tts_received = true;
    if (accept && head->stream_flag == AI_STREAM_END) s_tts_ended = true;
    tal_mutex_unlock(s_lock);
    OPERATE_RET rc = accept ? s_sdk_audio_recv(attr, head, data, user) : OPRT_OK;
    tal_mutex_unlock(s_audio_rx_lock);
    return rc;
}

static OPERATE_RET receive_event(AI_EVENT_ATTR_T *event, AI_EVENT_HEAD_T *head, void *data)
{
    (void)data;
    tal_mutex_lock(s_lock);
    if (s_turn && strcmp(s_turn->id, event->event_id) == 0) {
        PR_NOTICE("Voice cloud event id=%s type=%u", s_turn->id, (unsigned)head->type);
        if (head->type == AI_EVENT_END) s_event_ended = true;
        if (head->type == AI_EVENT_CHAT_BREAK || head->type == AI_EVENT_CHAT_EXIT ||
            head->type == AI_EVENT_SER_TIMEOVER) s_error = "Cloud ended turn";
    }
    tal_mutex_unlock(s_lock);
    return OPRT_OK;
}

/* Use the Demo's player and its negotiated MP3 downlink. */
static OPERATE_RET player_attr(AI_BIZ_ATTR_INFO_T *attr)
{
    if (attr->type == AI_PT_AUDIO && (attr->flag & AI_HAS_ATTR) &&
        attr->value.audio.base.codec_type != AUDIO_CODEC_MP3) {
        tal_mutex_lock(s_lock);
        if (s_turn) s_error = "Unexpected TTS codec";
        tal_mutex_unlock(s_lock);
        PR_WARN("Voice TTS codec=%u expected MP3", (unsigned)attr->value.audio.base.codec_type);
    }
    return OPRT_OK;
}

static OPERATE_RET player_event(AI_EVENT_TYPE type, AI_PACKET_PT packet, AI_EVENT_ID id)
{
    (void)id;
    if (packet != AI_PT_AUDIO) return OPRT_OK;
    if (type == AI_EVENT_START)
        return ai_audio_play_tts_stream(AI_AUDIO_PLAYER_TTS_START, AI_AUDIO_CODEC_MP3, NULL, 0);
    if (type == AI_EVENT_END)
        return ai_audio_play_tts_stream(AI_AUDIO_PLAYER_TTS_STOP, AI_AUDIO_CODEC_MP3, NULL, 0);
    return OPRT_OK;
}

static OPERATE_RET player_data(AI_PACKET_PT type, char *data, uint32_t len, uint32_t total)
{
    (void)total;
    if (type != AI_PT_AUDIO) return OPRT_OK;
    return ai_audio_play_tts_stream(AI_AUDIO_PLAYER_TTS_DATA, AI_AUDIO_CODEC_MP3, data, len);
}

static void player_notify(AI_NOTIFY_EVENT_T *event)
{
    if (event->type != AI_USER_EVT_PLAY_CTL_PLAY && event->type != AI_USER_EVT_PLAY_END) return;
    tal_mutex_lock(s_lock);
    if (s_turn) {
        if (event->type == AI_USER_EVT_PLAY_CTL_PLAY) {
            s_play_started = true;
            s_play_finished = false;
            PR_NOTICE("Voice playback start id=%s", s_turn->id);
        } else if (s_play_started) {
            s_play_finished = true;
            PR_NOTICE("Voice playback end id=%s", s_turn->id);
        }
    }
    tal_mutex_unlock(s_lock);
}

static int on_client_close(void *data)
{
    (void)data;
    atomic_fetch_add(&s_link_epoch, 1);
    return OPRT_OK;
}

int voice_chat_prepare(void)
{
    if (s_agent_ready) return OPRT_OK;
    OPERATE_RET rt;
    if (!s_lock) TUYA_CALL_ERR_RETURN(tal_mutex_create_init(&s_lock));
    if (!s_audio_rx_lock) TUYA_CALL_ERR_RETURN(tal_mutex_create_init(&s_audio_rx_lock));

    if (!s_recorder_ready) {
        AI_AUDIO_INPUT_CFG_T input = {
            .vad_mode = AI_AUDIO_VAD_MANUAL, .vad_off_ms = 1000, .vad_active_ms = 200,
            .slice_ms = 80, .output_cb = mic_slice,
        };
        TUYA_CALL_ERR_RETURN(ai_audio_input_init(&input));
        s_recorder_ready = true;
    }
    if (!s_player_ready) {
        ai_user_event_notify_register(player_notify);
        TUYA_CALL_ERR_RETURN(ai_audio_player_init());
        s_player_ready = true;
    }

    TDL_AUDIO_HANDLE_T audio;
    TDL_AUDIO_INFO_T info;
    TUYA_CALL_ERR_RETURN(tdl_audio_find(AUDIO_CODEC_NAME, &audio));
    TUYA_CALL_ERR_RETURN(tdl_audio_get_info(audio, &info));
    AI_AGENT_CFG_T agent = {
        .attr.audio = {.codec_type = AUDIO_CODEC_OPUS, .sample_rate = info.sample_rate,
                       .channels = info.sample_ch_num, .bit_depth = info.sample_bits},
        .codec_enable = true,
        .output = {.event_cb = player_event, .media_attr_cb = player_attr, .media_data_cb = player_data},
    };
    TUYA_CALL_ERR_RETURN(tal_event_subscribe(EVENT_AI_CLIENT_CLOSE, "ywyg_voice",
                                            on_client_close, SUBSCRIBE_TYPE_EMERGENCY));
    TUYA_CALL_ERR_RETURN(tuya_ai_agent_init(&agent));
    tuya_ai_agent_server_vad_ctrl(false);
    s_agent_ready = true;
    PR_NOTICE("Voice SDK HOLD input: Opus %u Hz %u bit %u channel; TTS MP3",
              (unsigned)info.sample_rate, (unsigned)info.sample_bits, (unsigned)info.sample_ch_num);
    return OPRT_OK;
}

static bool finish_input(void)
{
    if (!s_input_pending) return true;
    if (!tuya_ai_agent_is_ready()) return false;
    unsigned epoch = atomic_load(&s_link_epoch);
    if (!s_stop_queued || epoch != s_input_epoch) {
        tuya_ai_input_stop_s(s_agent);
        s_stop_queued = true;
        s_input_epoch = epoch;
    }
    /* After STOP the same SDK queue sets queue_sync when it reaches IDLE.
       Keep the Session and custom.param owned by this turn until that happens. */
    if (!tuya_ai_input_is_started_s(s_agent) || !tuya_ai_agent_is_ready() ||
        epoch != atomic_load(&s_link_epoch)) return false;
    s_input_pending = false;
    return true;
}

static OPERATE_RET ensure_session(void)
{
    if (tuya_ai_agent_get_session(s_agent)) return OPRT_OK;
    s_session_role[0] = '\0';
    if (!s_receivers_ready) {
        s_sdk_audio_recv = tuya_ai_agent_get_recv_cb(s_agent, AI_PT_AUDIO);
        AI_AGENT_RECV_DATA_T recv = {
            .arc = {{.type = AI_PT_TEXT, .cb = receive_text}, {.type = AI_PT_AUDIO, .cb = receive_audio}},
            .event_cb = receive_event,
        };
        OPERATE_RET rc = tuya_ai_agent_set_recv_cb(&recv);
        if (rc != OPRT_OK) return rc;
        s_receivers_ready = true;
    }
    OPERATE_RET rc = tuya_ai_agent_crt_session(s_agent, 0, 0, NULL, 0);
    PR_NOTICE("Voice SDK session open rc=%d", rc);
    return rc;
}

static void close_session(void)
{
    s_session_role[0] = '\0';
    s_discard_session = false;
    if (!tuya_ai_agent_is_ready() || !tuya_ai_agent_get_session(s_agent)) return;
    OPERATE_RET rc = tuya_ai_agent_del_session(s_agent);
    PR_NOTICE("Voice SDK session close rc=%d", rc);
}

void voice_chat_warm_session(void)
{
    if (!s_agent_ready || !tuya_ai_agent_is_ready() || !finish_input()) return;
    if (s_discard_session) close_session();
    (void)ensure_session();
}

const char *voice_chat_run(const char *character_id, char *params, VOICE_CHAT_TURN *turn,
                           unsigned generation, bool (*current)(unsigned), bool (*held)(unsigned),
                           VOICE_CHAT_VIEW_CB view)
{
    SYS_TIME_T started = tal_system_get_millisecond();
    if (voice_chat_prepare() != OPRT_OK) return "Voice unavailable";
    while (!tuya_ai_agent_is_ready()) {
        if (!held(generation) || !current(generation)) return "Hold to talk";
        if (tal_system_get_millisecond() - started >= CONNECT_MS) return "Cloud offline";
        tal_system_sleep(20);
    }
    if (!finish_input()) return "Voice input still closing";
    if (s_discard_session || (s_session_role[0] && strcmp(s_session_role, character_id) != 0))
        close_session();
    if (ensure_session() != OPRT_OK) return "Voice session failed";
    if (!held(generation) || !current(generation)) return "Hold to talk";

    char event_id[AI_UUID_V4_LEN + 1] = {0};
    if (tuya_ai_basic_uuid_short(event_id) != OPRT_OK || strlen(event_id) >= sizeof(turn->id))
        return "Voice event unavailable";
    char *text = Malloc(TEXT_PACKET_MAX);
    if (!text) return "Low memory";
    strcpy(turn->id, event_id);
    strcpy(s_session_role, character_id);

    tal_mutex_lock(s_lock);
    s_turn = turn;
    s_text = text;
    s_text_len = s_reply_len = 0;
    s_asr_revision = 0;
    s_error = NULL;
    s_event_ended = s_asr_final = s_tts_received = s_tts_ended = s_play_started = s_play_finished = false;
    tal_mutex_unlock(s_lock);

    unsigned epoch = atomic_load(&s_link_epoch);
    atomic_store(&s_mic_bytes, 0);
    atomic_store(&s_mic_error, OPRT_OK);
    ai_audio_input_reset();
    s_mic_peak = 0;
    int volume = voice_chat_get_volume();
    ai_audio_player_set_vol(volume);
    tuya_ai_agent_set_event_param(params);
    tuya_ai_agent_set_eid(event_id);
    s_input_pending = true;
    s_stop_queued = false;
    s_input_epoch = epoch;
    tuya_ai_input_start_s(s_agent, false);
    ai_audio_input_wakeup_set(true);
    SYS_TIME_T mic_start = tal_system_get_millisecond();
    PR_NOTICE("Voice capture start id=%s params_bytes=%u", turn->id, (unsigned)strlen(params));
    view(generation, VOICE_CHAT_RECORDING, NULL, NULL, 0);
    while (current(generation) && held(generation) && tuya_ai_agent_is_ready() &&
           epoch == atomic_load(&s_link_epoch) && !atomic_load(&s_mic_error) &&
           tal_system_get_millisecond() - mic_start < RECORD_MS) {
        tal_system_sleep(20);
    }

    ai_audio_input_wakeup_set(false);
    ai_audio_input_reset();
    SYS_TIME_T released = tal_system_get_millisecond();
    view(generation, VOICE_CHAT_WAITING, NULL, NULL, 0);
    bool input_done = finish_input();
    int mic_rc = atomic_load(&s_mic_error);
    unsigned mic_bytes = atomic_load(&s_mic_bytes);
    PR_NOTICE("Voice capture stop id=%s record_ms=%u pcm_queued=%u peak=%u mic_rc=%d input_done=%u stop_ms=%u",
              turn->id, (unsigned)(released - mic_start), mic_bytes, s_mic_peak, mic_rc, input_done,
              (unsigned)(tal_system_get_millisecond() - released));

    const char *error = NULL;
    if (!current(generation)) error = "Cancelled";
    else if (!tuya_ai_agent_is_ready() || epoch != atomic_load(&s_link_epoch))
        error = "Cloud disconnected";
    else if (mic_rc != OPRT_OK) error = "Voice input failed";
    else if (!input_done) error = "Voice input still closing";
    else if (!mic_bytes) error = "No speech";

    VOICE_CHAT_PHASE phase = VOICE_CHAT_WAITING;
    unsigned shown_asr = 0;
    size_t shown_reply = 0;
    SYS_TIME_T last_caption = 0;
    bool empty_asr = false;
    while (!error) {
        SYS_TIME_T now = tal_system_get_millisecond();
        bool refresh_caption = !last_caption || now - last_caption >= CAPTION_UPDATE_MS;
        tal_mutex_lock(s_lock);
        error = s_error;
        bool ended = s_event_ended;
        bool asr_empty = s_asr_final && !turn->asr[0];
        bool has_reply = turn->asr[0] && turn->reply[0] && !s_text_len;
        bool tts = s_tts_received;
        bool drain = ended && tts && !s_tts_ended;
        if (drain) s_tts_ended = true;
        bool play_started = s_play_started;
        bool play_finished = s_play_finished;
        size_t reply_len = refresh_caption ? s_reply_len : shown_reply;
        bool refresh_asr = refresh_caption && s_asr_revision != shown_asr;
        tal_mutex_unlock(s_lock);
        if (drain) tuya_ai_output_stop(false);
        if (!current(generation)) error = "Cancelled";
        else if (!error && ended && asr_empty && !tts) {
            /* HOLD keeps the Session after an empty recognition. Wait for
               the Event boundary before letting the next press reuse it. */
            empty_asr = true;
            error = "No speech recognized";
        } else if (ended && (!has_reply || !tts)) error = "Incomplete reply";
        if (error || (ended && play_finished)) break;
        if (!ended && (!tuya_ai_agent_is_ready() || epoch != atomic_load(&s_link_epoch) ||
                       !tuya_ai_agent_get_session(s_agent))) {
            error = "Cloud disconnected";
            break;
        }
        if (tal_system_get_millisecond() - released >= RESPONSE_MS) {
            error = ended ? "Playback timeout" : "Cloud reply timeout";
            break;
        }
        int requested_volume = voice_chat_get_volume();
        if (requested_volume != volume) {
            volume = requested_volume;
            ai_audio_player_set_vol(volume);
        }

        char *asr = NULL;
        if (refresh_asr) {
            tal_mutex_lock(s_lock);
            size_t size = strlen(turn->asr) + 1;
            asr = Malloc(size);
            if (asr) {
                memcpy(asr, turn->asr, size);
                shown_asr = s_asr_revision;
            }
            tal_mutex_unlock(s_lock);
        }
        VOICE_CHAT_PHASE next = play_started && !play_finished ? VOICE_CHAT_PLAYING : VOICE_CHAT_WAITING;
        if (asr || reply_len != shown_reply) last_caption = now;
        if (phase != next || asr || reply_len != shown_reply) {
            /* SDK callbacks can append beyond reply_len while the UI copies this prefix. */
            view(generation, next, asr, turn->reply, reply_len);
            phase = next;
            shown_reply = reply_len;
        }
        if (asr) Free(asr);
        tal_system_sleep(20);
    }

    tal_mutex_lock(s_audio_rx_lock);
    tal_mutex_lock(s_lock);
    s_turn = NULL;
    tal_mutex_unlock(s_lock);
    if (error && !empty_asr) {
        tuya_ai_output_stop(true);
        ai_audio_player_stop(AI_AUDIO_PLAYER_FG);
    }
    tal_mutex_unlock(s_audio_rx_lock);
    Free(text);

    if (error && !empty_asr) {
        s_discard_session = true;
        if (input_done) close_session();
    }
    PR_NOTICE("Voice turn id=%s result=%s elapsed_ms=%u asr_bytes=%u nlg_bytes=%u",
              turn->id, error ? error : "complete", (unsigned)(tal_system_get_millisecond() - started),
              (unsigned)strlen(turn->asr), (unsigned)strlen(turn->reply));
    return error;
}
