#include "example_chat.h"

#include <stdatomic.h>
#include "camera_wifi_config.h"
#include "character_cache.h"
#include "character_ui_art.h"
#include "chat_font.h"
#include "example_portrait.h"
#include "lv_vendor.h"
#include "tal_api.h"
#include "tal_event_info.h"
#include "voice_chat.h"

#if defined(CHAT_CONFIGURED)
#include "chat_config.h"
#else
#define CHAT_BRIDGE_PORT 8081
#endif
#ifndef CHAT_BRIDGE_TOKEN
#define CHAT_BRIDGE_TOKEN ""
#endif

#define CHAT_VOLUME_KEY "ywyg_voice_vol"
#define WOOD 0x694832

static const void *s_wave_frames[] = {
    &character_ui_wave_0, &character_ui_wave_1, &character_ui_wave_2,
};

typedef enum { CHAT_VOICE_TURN, CHAT_VOICE_PREPARE, CHAT_VOICE_WARM } CHAT_JOB_TYPE;
typedef struct {
    CHAT_JOB_TYPE type;
    unsigned generation;
    SYS_TIME_T queued_at;
    char character_id[CHARACTER_ID_LEN + 1];
} CHAT_JOB;

static QUEUE_HANDLE s_voice_queue;
static THREAD_HANDLE s_voice_thread;
static lv_obj_t *s_panel;
static lv_obj_t *s_sprite;
static EXAMPLE_PORTRAIT_T *s_portrait;
static lv_obj_t *s_subtitles;
static lv_obj_t *s_asr;
static lv_obj_t *s_reply;
static lv_obj_t *s_speak;
static lv_obj_t *s_speak_label;
static lv_obj_t *s_hint;
static lv_obj_t *s_wave;
static char *s_reply_text;
static size_t s_reply_len;
static size_t s_reply_capacity;
static unsigned s_generation;
static bool s_busy;
static bool s_volume_storage_ready;
static uint8_t s_saved_volume;
static atomic_uint s_voice_generation;
static atomic_bool s_voice_prepare_queued;
static char s_character_id[CHARACTER_ID_LEN + 1];

static lv_obj_t *surface(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text_static(obj, text);
    return obj;
}

static void set_speak(const char *text, const lv_image_dsc_t *art)
{
    if (strcmp(lv_label_get_text(s_speak_label), text) == 0) return;
    lv_obj_set_style_bg_image_src(s_speak, art ? art : &character_ui_chat_idle, 0);
    lv_obj_set_style_bg_image_recolor_opa(s_speak, art ? LV_OPA_TRANSP : LV_OPA_50, 0);
    lv_label_set_text_static(s_speak_label, text);
    if (art == &character_ui_chat_recording) {
        lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
        lv_animimg_start(s_wave);
    } else if (!lv_obj_has_flag(s_wave, LV_OBJ_FLAG_HIDDEN)) {
        lv_animimg_del(s_wave);
        lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
    }
}

static void reset_subtitles(void)
{
    lv_obj_add_flag(s_asr, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_static(s_asr, "");
    lv_label_set_text_static(s_reply, "");
    lv_free(s_reply_text);
    s_reply_text = NULL;
    s_reply_len = 0;
    s_reply_capacity = 0;
    lv_obj_scroll_to_y(s_subtitles, 0, LV_ANIM_OFF);
}

static void update_subtitles(const char *asr, const char *reply, size_t reply_len)
{
    if (!asr && reply_len == s_reply_len) return;
    bool follow = lv_obj_get_scroll_bottom(s_subtitles) <= 2 &&
                  !lv_obj_is_scrolling(s_subtitles);
    if (asr) {
        lv_label_set_text_fmt(s_asr, "你  %s", asr);
        lv_obj_remove_flag(s_asr, LV_OBJ_FLAG_HIDDEN);
    }
    if (reply_len > s_reply_len) {
        /* T5's PSRAM realloc copies the requested size from the old block.
         * Grow with a new block and copy only the published prefix. */
        bool grow = reply_len >= s_reply_capacity;
        size_t capacity = s_reply_capacity;
        char *text = s_reply_text;
        if (grow) {
            capacity = LV_MIN(CHAT_VOICE_TEXT_MAX + 1U,
                              LV_MAX(reply_len + 1, LV_MAX(128U, 2 * capacity)));
            text = lv_malloc(capacity);
        }
        if (text) {
            size_t offset = grow ? 0 : s_reply_len;
            memcpy(text + offset, reply + offset, reply_len - offset);
            text[reply_len] = '\0';
            lv_label_set_text_static(s_reply, text);
            if (grow) {
                lv_free(s_reply_text);
                s_reply_text = text;
                s_reply_capacity = capacity;
            }
            s_reply_len = reply_len;
        }
    }
    if (follow) {
        lv_obj_update_layout(s_subtitles);
        lv_obj_scroll_to_y(s_subtitles, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

static bool voice_current(unsigned generation)
{
    lv_vendor_disp_lock();
    bool current = s_panel && s_generation == generation;
    lv_vendor_disp_unlock();
    return current;
}

static bool voice_held(unsigned generation)
{
    return generation && atomic_load_explicit(&s_voice_generation, memory_order_relaxed) == generation;
}

static void voice_view(unsigned generation, VOICE_CHAT_PHASE phase,
                       const char *asr, const char *reply, size_t reply_len)
{
    lv_vendor_disp_lock();
    if (s_panel && s_generation == generation) {
        switch (phase) {
        case VOICE_CHAT_RECORDING:
            reset_subtitles();
            set_speak("录音中", &character_ui_chat_recording);
            lv_label_set_text_static(s_hint, "松手发送");
            break;
        case VOICE_CHAT_WAITING:
            set_speak("等候回应", NULL);
            if (lv_label_get_text(s_hint)[0]) lv_label_set_text_static(s_hint, "");
            break;
        case VOICE_CHAT_PLAYING:
            set_speak("播放中", &character_ui_chat_playing);
            break;
        }
        if (asr || reply_len) update_subtitles(asr, reply, reply_len);
    }
    lv_vendor_disp_unlock();
}

static const char *voice_hint(const char *result)
{
    if (!result || strcmp(result, "Hold to talk") == 0) return "";
    if (strcmp(result, "No speech") == 0 || strcmp(result, "No speech recognized") == 0)
        return "没听清，再说一次";
    if (strcmp(result, "Syncing") == 0) return "角色资料同步中";
    if (strcmp(result, "Cloud offline") == 0 || strcmp(result, "Cloud disconnected") == 0)
        return "连接中断，请重试";
    return "请再试一次";
}

static void handle_voice(const CHAT_JOB *job)
{
    SYS_TIME_T started = tal_system_get_millisecond();
    unsigned queue_ms = started - job->queued_at;
    unsigned lookup_ms = 0;
    const char *status = "Hold to talk";
    bool complete = false;
    VOICE_CHAT_TURN *turn = NULL;
    if (voice_held(job->generation)) {
        char *params = character_cache_params(job->character_id);
        lookup_ms = tal_system_get_millisecond() - started;
        if (!params) {
            status = "Syncing";
        } else if (!character_cache_can_save()) {
            status = "Sync full";
        } else {
            turn = Malloc(sizeof(*turn));
            status = "Low memory";
            if (turn) {
                memset(turn, 0, sizeof(*turn));
                status = voice_chat_run(job->character_id, params, turn, job->generation,
                                        voice_current, voice_held, voice_view);
                complete = !status;
            }
        }
        if (params) Free(params);
    }
    if (!complete) PR_DEBUG("Voice job ended: %s", status);
    lv_vendor_disp_lock();
    if (s_panel && s_generation == job->generation && turn) {
        /* Include packets that arrived after the last throttled UI update. */
        update_subtitles(turn->asr[0] ? turn->asr : NULL, turn->reply, strlen(turn->reply));
        set_speak("请稍候", NULL);
    }
    lv_vendor_disp_unlock();
    if (complete) character_cache_save_voice(job->character_id, turn);
    else if (turn) Free(turn);
    lv_vendor_disp_lock();
    if (s_panel && s_generation == job->generation) {
        atomic_store_explicit(&s_voice_generation, 0, memory_order_relaxed);
        s_busy = false;
        set_speak("按住说话", &character_ui_chat_idle);
        lv_label_set_text_static(s_hint, voice_hint(status));
    }
    lv_vendor_disp_unlock();
    PR_NOTICE("Voice attempt ok=%u queue_ms=%u lookup_ms=%u elapsed_ms=%u result=%s",
              complete, queue_ms, lookup_ms, (unsigned)(tal_system_get_millisecond() - job->queued_at),
              complete ? "Ready" : status);
}

static void voice_worker(void *arg)
{
    (void)arg;
    CHAT_JOB job;
    while (1) {
        if (tal_queue_fetch(s_voice_queue, &job, SEM_WAIT_FOREVER) != OPRT_OK) continue;
        switch (job.type) {
        case CHAT_VOICE_PREPARE:
            if (voice_chat_prepare() != 0) {
                atomic_store(&s_voice_prepare_queued, false);
                PR_WARN("Voice SDK initialization failed");
            }
            break;
        case CHAT_VOICE_WARM:
            voice_chat_warm_session();
            break;
        case CHAT_VOICE_TURN:
            handle_voice(&job);
            break;
        }
    }
}

static int voice_cloud_run(void *data)
{
    (void)data;
    CHAT_JOB job = {.type = CHAT_VOICE_WARM};
    return tal_queue_post(s_voice_queue, &job, 0);
}

void example_chat_cloud_connected(void)
{
    if (!s_voice_queue || atomic_exchange(&s_voice_prepare_queued, true)) return;
    /* The IoT event callback just schedules the work on the voice task. */
    CHAT_JOB job = {.type = CHAT_VOICE_PREPARE};
    if (tal_queue_post(s_voice_queue, &job, 0) != OPRT_OK)
        atomic_store(&s_voice_prepare_queued, false);
}

int example_chat_init(bool storage_ready)
{
    s_volume_storage_ready = storage_ready;
    s_saved_volume = voice_chat_get_volume();
    if (storage_ready) {
        uint8_t *data = NULL;
        size_t len = 0;
        if (tal_kv_get(CHAT_VOLUME_KEY, &data, &len) == OPRT_OK) {
            if (len == sizeof(s_saved_volume) && data[0] <= 100) {
                s_saved_volume = data[0];
                voice_chat_set_volume(s_saved_volume);
            }
            tal_kv_free(data);
        }
    }
    if (character_cache_init(PHOTO_RECEIVER_IP, CHAT_BRIDGE_PORT, CHAT_BRIDGE_TOKEN) != 0) return -1;
    if (!CHAT_BRIDGE_TOKEN[0]) return 0;
    if (tal_queue_create_init(&s_voice_queue, sizeof(CHAT_JOB), 2) != OPRT_OK) return -1;
    THREAD_CFG_T cfg = {.thrdname = "voice_chat", .stackDepth = 8192, .priority = THREAD_PRIO_2};
    if (tal_thread_create_and_start(&s_voice_thread, NULL, NULL, voice_worker, NULL, &cfg) != OPRT_OK) {
        tal_queue_free(s_voice_queue);
        s_voice_queue = NULL;
        return -1;
    }
    if (tal_event_subscribe(EVENT_AI_CLIENT_RUN, "ywyg_voice_warm",
                            voice_cloud_run, SUBSCRIBE_TYPE_NORMAL) != OPRT_OK) return -1;
    return 0;
}

void example_chat_close(void)
{
    if (!s_panel) return;
    atomic_store_explicit(&s_voice_generation, 0, memory_order_relaxed);
    ++s_generation;
    lv_obj_delete(s_panel);
    example_portrait_drop_cache(s_portrait);
    example_portrait_free(s_portrait);
    lv_free(s_reply_text);
    s_panel = s_sprite = NULL;
    s_portrait = NULL;
    s_reply_text = NULL;
    s_reply_len = 0;
    s_reply_capacity = 0;
    s_busy = false;
}

void example_chat_set_frame(unsigned frame)
{
    if (s_sprite && example_portrait_animated(s_portrait)) example_portrait_show(s_sprite, s_portrait, frame);
}

static void close_cb(lv_event_t *event)
{
    (void)event;
    example_chat_close();
}

static void voice_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        atomic_store_explicit(&s_voice_generation, 0, memory_order_relaxed);
        return;
    }
    if (s_busy || !s_voice_queue || code != LV_EVENT_PRESSED) return;
    CHAT_JOB job = {.type = CHAT_VOICE_TURN, .generation = s_generation,
                    .queued_at = tal_system_get_millisecond()};
    memcpy(job.character_id, s_character_id, sizeof(job.character_id));
    atomic_store_explicit(&s_voice_generation, s_generation, memory_order_relaxed);
    if (tal_queue_post(s_voice_queue, &job, 0) != OPRT_OK) {
        atomic_store_explicit(&s_voice_generation, 0, memory_order_relaxed);
        lv_label_set_text_static(s_hint, "请再试一次");
        return;
    }
    s_busy = true;
    lv_label_set_text_static(s_hint, "");
    set_speak("准备中", NULL);
}

static void volume_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_VALUE_CHANGED) {
        uint8_t volume = (uint8_t)lv_slider_get_value(lv_event_get_target_obj(event));
        voice_chat_set_volume(volume);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        uint8_t volume = voice_chat_get_volume();
        if (s_volume_storage_ready && volume != s_saved_volume) {
            if (tal_kv_set(CHAT_VOLUME_KEY, &volume, sizeof(volume)) == OPRT_OK) {
                s_saved_volume = volume;
            } else {
                PR_WARN("Could not save voice volume");
            }
        }
    }
}

static void resize_question(lv_event_t *event)
{
    lv_obj_t *question = lv_event_get_target_obj(event);
    bool single_line = lv_obj_get_height(question) == character_ui_chat_question.header.h;
    lv_obj_set_style_bg_image_src(question, single_line ? &character_ui_chat_question : NULL, 0);
    lv_obj_set_style_bg_opa(question, single_line ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
}

static void build_subtitles(const char *greeting)
{
    s_subtitles = surface(s_panel, 160, 66, 309, 238, CHARACTER_UI_PAPER);
    lv_obj_set_style_bg_opa(s_subtitles, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_subtitles, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_subtitles, LV_OBJ_FLAG_SCROLL_CHAIN_VER | LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scroll_dir(s_subtitles, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_subtitles, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(s_subtitles, lv_color_hex(WOOD), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_subtitles, LV_OPA_40, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_subtitles, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(s_subtitles, 3, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_subtitles, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_subtitles, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_subtitles, 14, 0);

    s_asr = label(s_subtitles, "", WOOD);
    lv_obj_set_width(s_asr, LV_PCT(100));
    lv_obj_set_style_bg_color(s_asr, lv_color_hex(CHARACTER_UI_QUESTION), 0);
    lv_obj_set_style_pad_hor(s_asr, 9, 0);
    lv_obj_set_style_pad_top(s_asr, 7, 0);
    lv_obj_set_style_pad_bottom(s_asr, 8, 0);
    lv_obj_set_style_min_height(s_asr, character_ui_chat_question.header.h, 0);
    lv_obj_set_style_radius(s_asr, 4, 0);
    lv_obj_set_style_text_line_space(s_asr, 3, 0);
    lv_obj_add_event_cb(s_asr, resize_question, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_add_flag(s_asr, LV_OBJ_FLAG_HIDDEN);

    s_reply = label(s_subtitles, "", CHARACTER_UI_INK);
    lv_obj_set_width(s_reply, LV_PCT(100));
    lv_obj_set_style_text_line_space(s_reply, 5, 0);
    lv_label_set_text(s_reply, greeting);
}

bool example_chat_open(lv_obj_t *parent, const char *character_id, const char *name,
                       const char *greeting, EXAMPLE_PORTRAIT_T *portrait, unsigned frame)
{
    if (s_panel) return false;
    ++s_generation;
    snprintf(s_character_id, sizeof(s_character_id), "%s", character_id);
    s_panel = surface(parent, 0, 0, LV_PCT(100), LV_PCT(100), CHARACTER_UI_PAPER);
    lv_obj_set_style_bg_image_src(s_panel, &character_ui_chat_background, 0);
    lv_obj_set_style_text_font(s_panel, &chat_font, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    build_subtitles(greeting);
    lv_obj_t *back = surface(s_panel, 12, 10, 44, 44, CHARACTER_UI_PINE);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_image_src(back, &character_ui_chat_back_arrow, 0);
    lv_obj_set_style_bg_image_opa(back, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, close_cb, LV_EVENT_CLICKED, NULL);

    s_sprite = lv_image_create(s_panel);
    lv_image_set_antialias(s_sprite, false);
    lv_image_set_pivot(s_sprite, 0, 0);
    lv_obj_set_pos(s_sprite, 10, 49);
    s_portrait = portrait;
    if (!portrait || !example_portrait_show(s_sprite, portrait, frame)) {
        lv_obj_delete(s_sprite);
        s_sprite = NULL;
        lv_obj_t *status = label(s_panel, "头像暂不可用", WOOD);
        lv_obj_set_width(status, 2 * CARD_PORTRAIT_EDGE);
        lv_obj_set_pos(status, 10, 105);
        lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    }

    s_hint = label(s_panel, "", WOOD);
    lv_obj_set_pos(s_hint, 5, 216);
    lv_obj_set_width(s_hint, 138);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);

    s_wave = lv_animimg_create(s_panel);
    lv_obj_set_pos(s_wave, 263, 119);
    lv_animimg_set_src(s_wave, s_wave_frames, sizeof(s_wave_frames) / sizeof(s_wave_frames[0]));
    lv_animimg_set_duration(s_wave, 650);
    lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);

    s_speak = surface(s_panel, 12, 260, 124, 48, CHARACTER_UI_PINE);
    lv_obj_set_style_bg_opa(s_speak, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_image_recolor(s_speak, lv_color_hex(WOOD), 0);
    lv_obj_add_flag(s_speak, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    s_speak_label = label(s_speak, "", CHARACTER_UI_PAPER);
    lv_obj_center(s_speak_label);
    lv_obj_add_event_cb(s_speak, voice_cb, LV_EVENT_ALL, NULL);
    if (s_voice_queue) set_speak("按住说话", &character_ui_chat_idle);
    else {
        set_speak("语音未就绪", NULL);
        lv_obj_remove_flag(s_speak, LV_OBJ_FLAG_CLICKABLE);
    }

    lv_obj_t *title = label(s_panel, "", CHARACTER_UI_PINE);
    lv_obj_set_pos(title, 160, 14);
    lv_obj_set_size(title, 181, 30);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_letter_space(title, 1, 0);
    lv_label_set_text(title, name[0] ? name : character_id);

    lv_obj_t *speaker = lv_image_create(s_panel);
    lv_image_set_src(speaker, &character_ui_volume_icon);
    lv_obj_set_pos(speaker, 354, 20);
    lv_obj_t *slider = lv_slider_create(s_panel);
    lv_obj_set_pos(slider, 382, 25);
    lv_obj_set_size(slider, 72, 7);
    lv_obj_set_ext_click_area(slider, 14);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0xDAC69A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(CHARACTER_UI_PINE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(CHARACTER_UI_PINE), LV_PART_KNOB);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, voice_chat_get_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, volume_cb, LV_EVENT_ALL, NULL);
    return true;
}
