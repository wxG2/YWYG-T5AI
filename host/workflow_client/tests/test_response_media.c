/* Exercise the production callbacks without opening a cloud connection. */
#define main workflow_demo_main
#include "../src/workflow_variables_demo.c"
#undef main

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

int main(void)
{
    static const char asr[] = "{\"bizType\":\"ASR\",\"eof\":1,\"data\":{\"text\":\"what is this\"}}";
    static const char nlg[] = "{\"bizType\":\"NLG\",\"data\":{\"content\":\"a cat\"}}";
    static const uint8_t audio_a[] = {0, 1, 2, 3};
    static const uint8_t audio_b[] = {4, 5};
    static const uint8_t jpeg[] = {0xff, 0xd8, 0xff, 0xd9};
    const uint16_t shared_id = 42;
    demo_ctx_t dc = {.pal = tai_pal_posix(), .deadline = UINT64_MAX, .action = "chat",
                     .active = 1, .bridge = 1, .audio_input = 1, .expect_tts = 1};
    dc.mutex = dc.pal->mutex_create();
    assert(dc.mutex);

    tai_event_msg_t event = {.event_type = TAI_EVT_START, .event_id = "turn"};
    on_event(NULL, &event, &dc);
    tai_audio_msg_t audio = {.event_id = "workflow-media", .data_id = shared_id,
                             .stream_flag = TAI_STREAM_START};
    on_audio(NULL, &audio, &dc);  /* header-only START */

    tai_text_msg_t text = {.event_id = "turn", .data_id = shared_id,
                           .text = asr, .len = sizeof(asr) - 1, .stream_flag = TAI_STREAM_MIDDLE};
    on_text(NULL, &text, &dc);
    assert(!dc.meaningful && dc.output.len == 0);

    tai_image_msg_t image = {.event_id = "turn", .data_id = shared_id, .format = TAI_IMG_JPEG,
                             .stream_flag = TAI_STREAM_START, .data = jpeg, .len = 2};
    on_image(NULL, &image, &dc);
    audio = (tai_audio_msg_t){.event_id = "workflow-media", .data_id = shared_id,
                             .codec = TAI_AUDIO_PCM, .sample_rate = PCM_RATE,
                             .stream_flag = TAI_STREAM_MIDDLE, .data = audio_a, .len = 3};
    on_audio(NULL, &audio, &dc);

    tai_audio_msg_t other = audio;
    other.data_id = TAI_DATA_ID_AUDIO_DOWN;
    other.stream_flag = TAI_STREAM_ONE_SHOT;
    other.data = audio_b;
    other.len = sizeof(audio_b);
    on_audio(NULL, &other, &dc);

    text.text = nlg;
    text.len = sizeof(nlg) - 1;
    text.stream_flag = TAI_STREAM_ONE_SHOT;
    on_text(NULL, &text, &dc);
    image.stream_flag = TAI_STREAM_END;
    image.data += image.len;
    on_image(NULL, &image, &dc);
    image.stream_flag = TAI_STREAM_ONE_SHOT;
    image.data = jpeg;
    image.len = sizeof(jpeg);
    on_image(NULL, &image, &dc);
    audio.stream_flag = TAI_STREAM_END;
    audio.data += audio.len;
    audio.len = 1;
    on_audio(NULL, &audio, &dc);
    event.event_type = TAI_EVT_END;
    on_event(NULL, &event, &dc);
    on_audio(NULL, &other, &dc);  /* no receive buffer mutation after EventEnd */

    assert(dc.done && !dc.active && !dc.failed);
    assert(dc.output.len == strlen("a cat") && !memcmp(dc.output.buf, "a cat", dc.output.len));
    assert(dc.image_count == 2);
    for (size_t i = 0; i < dc.image_count; i++) {
        assert(dc.image[i].len == sizeof(jpeg) && !memcmp(dc.image[i].data, jpeg, sizeof(jpeg)));
        free(dc.image[i].data);
    }
    assert(dc.tts_count == 2 && dc.tts_bytes == sizeof(audio_a) + sizeof(audio_b));
    assert(dc.tts[0].data_id == shared_id && dc.tts[0].len == sizeof(audio_a));
    assert(!memcmp(dc.tts[0].data, audio_a, sizeof(audio_a)));
    assert(dc.tts[1].data_id == TAI_DATA_ID_AUDIO_DOWN && dc.tts[1].len == sizeof(audio_b));
    assert(!memcmp(dc.tts[1].data, audio_b, sizeof(audio_b)));

    for (size_t i = 0; i < dc.tts_count; i++) free(dc.tts[i].data);
    demo_textbuf_free(&dc.text);
    demo_textbuf_free(&dc.output);
    dc.pal->mutex_destroy(dc.mutex);
    return 0;
}
