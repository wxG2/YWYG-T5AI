/* Modified for YWYG from Tuya Agentic Kit's POSIX workflow_variables_demo.c.
 * Local changes include character context, bridge I/O and media handling.
 * See ../../../THIRD_PARTY.md and ../sdk/LICENSE for provenance and terms. */
/* Typed workflow inputs on successive Events in one TAI Session. */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cJSON.h"
#include "iot_client.h"
#include "tuya_ai.h"
#include "demo_json.h"
#include "demo_mcp.h"
#include "demo_text.h"

extern const pal_t *tai_pal_posix(void);

#define DEFAULT_TEXT "Please run the configured workflow."
#define DEFAULT_IMAGE_TEXT "Use the attached photo as the reference image."
#define DEFAULT_TIMEOUT 60
#define MAX_TIMEOUT 3600
#define MAX_INPUT_JPEG_BYTES (4L * 1024L * 1024L)
#define MAX_IMAGE_BYTES (16u * 1024u * 1024u)
#define MAX_IMAGE_PER_EVENT 4
#define MAX_BRIDGE_LINE_BYTES 16384
#define MAX_BRIDGE_HISTORY_BYTES 8192
#define MAX_CHAT_PARAM_BYTES 15000
#define PCM_RATE 16000u
#define PCM_FRAME_MS 60u
#define PCM_FRAME_BYTES (PCM_RATE * 2u * PCM_FRAME_MS / 1000u)
#define MAX_INPUT_PCM_BYTES (PCM_RATE * 2u * 30u)
#define MAX_TTS_STREAMS_PER_EVENT 8
#define MAX_TTS_BYTES (4u * 1024u * 1024u)

/* Same manual audio turn attributes as the official audio_chat_demo. */
static const char MANUAL_AUDIO_EVENT[] =
    "{\"sys.workflow\":\"asr-llm-tts\",\"asr.enableVad\":false,"
    "\"tts.alternate\":true,\"processing.interrupt\":false}";

typedef struct {
    const char *action;
    int32_t count;
    char *json;
} workflow_case_t;

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    uint8_t format;
    int started;
    int done;
} image_slot_t;

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    uint16_t data_id;
} tts_stream_t;

typedef struct {
    const pal_t *pal;
    void *mutex;
    demo_textbuf_t text;
    demo_textbuf_t output;
    tts_stream_t tts[MAX_TTS_STREAMS_PER_EVENT];
    size_t tts_count;
    size_t tts_bytes;
    int expect_tts;
    int audio_input;
    uint64_t first_tts_ms;
    uint64_t last_tts_ms;
    uint64_t tts_gap_ms;
    uint64_t deadline;
    const char *action;
    image_slot_t image[MAX_IMAGE_PER_EVENT];
    size_t image_count; // 完整接受图片数量
    int active;
    int done;
    int meaningful;
    int failed;
    size_t case_index;
    int bridge;
} demo_ctx_t;

static volatile sig_atomic_t interrupted;

static void on_signal(int signo)
{
    (void)signo;
    interrupted = 1;
}

static void usage(const char *program)
{
    printf("Usage: %s [options]\n"
           "  --case ACTION COUNT  Repeatable; overrides chat 1, generate-img 1, decide 1\n"
           "                       COUNT is a signed 32-bit decimal integer\n"
           "  --text TEXT          Nonempty prompt reused for every case\n"
           "                       Default: an action-specific or reference-photo prompt\n"
           "  --image PATH         Attach the same local JPEG (up to 4 MiB) to each Event\n"
           "                       Without --case, send one Event without custom parameters\n"
           "  --agent-code CODE    Optional Agent code (default: product-bound Agent)\n"
           "  --region REGION      AY (default), AZ, UEAZ, EU, WEAZ, IN, SG; PROD only\n"
           "  --timeout SECONDS    Per-response deadline, 1..3600 (default: 60)\n"
           "  --help               Show help without credentials or networking\n"
           "  --soul-prompt TEXT   Run one chat with the given soul prompt, can't use with --case\n"
           "  --history JSON       History array for a one-off character chat\n"
           "  --tts                Require PCM speech in a one-off character chat; save a WAV\n"
           "  --pcm PATH           Send raw signed LE16 mono 16 kHz PCM (up to 30 s), implies --tts\n"
           "Required environment: TUYA_DEVICE_ID, TUYA_SECRET_KEY, TUYA_LOCAL_KEY\n"
           "Device ID: 1..31 bytes; keys: 16..31 bytes. No automatic replay.\n"
           "Images are saved as workflow-image-XXXXXX with a format suffix when known.\n"
           "Exit 0 means expected response types received, NOT branch verification.\n",
           program);
}

static int parse_int32(const char *s, int32_t *value)
{
    const char *p = s;
    if (*p == '-' || *p == '+') p++;
    if (!*p) return -1;
    for (; *p; p++)
        if (*p < '0' || *p > '9') return -1;
    errno = 0;
    char *end;
    long long n = strtoll(s, &end, 10);
    if (errno == ERANGE || *end || n < INT32_MIN || n > INT32_MAX) return -1;
    *value = (int32_t)n;
    return 0;
}

static char *build_chat_params(const char *soul_prompt, const char *history)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;

    cJSON *soul_param = cJSON_AddObjectToObject(obj, "CHARACTER_BG");
    cJSON *history_param = cJSON_AddObjectToObject(obj, "HISTORY");
    char *json = NULL;
    if (soul_param && history_param &&
        cJSON_AddStringToObject(soul_param, "value", soul_prompt) &&
        cJSON_AddStringToObject(history_param, "value", history))
        json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    /* Reserve space in the 16 KiB control buffer for EventStart framing. */
    if (json && strlen(json) > MAX_CHAT_PARAM_BYTES) {
        cJSON_free(json);
        return NULL;
    }
    return json;
}

static char *build_workflow_params(const char *action, int32_t count)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;

    cJSON *action_param = cJSON_AddObjectToObject(obj, "action");
    cJSON *count_param = cJSON_AddObjectToObject(obj, "count");
    char *json = NULL;
    if (action_param && count_param &&
        cJSON_AddStringToObject(action_param, "value", action) &&
        cJSON_AddNumberToObject(count_param, "value", count))
        json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return json;
}

static const char *default_prompt(const char *action)
{
    if (strcmp(action, "chat") == 0)
        return "Describe a small orange cat sitting beside a sunny window.";
    if (strcmp(action, "generate-img") == 0)
        return "Create an image of a small orange cat sitting beside a sunny window.";
    if (strcmp(action, "decide") == 0)
        return "Is a cat an animal? Return the decision in the boolean result field.";
    return DEFAULT_TEXT;
}

static uint8_t *load_jpeg(const char *path, size_t *len)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        return NULL;
    }

    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    if (size < 4 || size > MAX_INPUT_JPEG_BYTES || fseek(file, 0, SEEK_SET) != 0) {
        fprintf(stderr, "Cannot read a JPEG up to 4 MiB: %s\n", path);
        fclose(file);
        return NULL;
    }

    size_t bytes = (size_t)size;
    uint8_t *data = malloc(bytes);
    if (!data) {
        fprintf(stderr, "Cannot allocate JPEG input buffer\n");
        fclose(file);
        return NULL;
    }

    size_t read = fread(data, 1, bytes, file);
    fclose(file);
    if (read != bytes || data[0] != 0xff || data[1] != 0xd8 ||
        data[bytes - 2] != 0xff || data[bytes - 1] != 0xd9) {
        fprintf(stderr, "Invalid or incomplete JPEG: %s\n", path);
        free(data);
        return NULL;
    }
    *len = bytes;
    return data;
}

static uint8_t *load_pcm(const char *path, size_t *len)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        return NULL;
    }
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t *data = NULL;
    if (size > 0 && size <= MAX_INPUT_PCM_BYTES && size % 2 == 0 &&
        fseek(file, 0, SEEK_SET) == 0) {
        data = malloc((size_t)size);
        if (data && (fread(data, 1, (size_t)size, file) != (size_t)size ||
                     (size >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WAVE", 4)))) {
            free(data);
            data = NULL;
        }
    }
    fclose(file);
    if (!data) {
        fprintf(stderr, "Cannot load raw signed LE16 mono 16000 Hz PCM (0 < duration <= 30 s): %s\n", path);
        return NULL;
    }
    *len = (size_t)size;
    return data;
}

static int send_pcm(tai_ctx_t *ctx, const pal_t *pal, const uint8_t *data, size_t len)
{
    uint64_t started = pal->time_ms();
    int rc = tai_send_audio_start(ctx, TAI_AUDIO_PCM, 1, 16, PCM_RATE);
    uint64_t begin_ms = pal->time_ms() - started;
    uint64_t send_total_ms = 0, max_send_ms = 0;
    size_t offset = 0;
    while (offset < len && rc == TAI_OK && !interrupted) {
        size_t chunk = len - offset < PCM_FRAME_BYTES ? len - offset : PCM_FRAME_BYTES;
        uint64_t before = pal->time_ms();
        rc = tai_send_audio_chunk(ctx, data + offset, chunk);
        uint64_t elapsed = pal->time_ms() - before;
        send_total_ms += elapsed;
        if (elapsed > max_send_ms) max_send_ms = elapsed;
        if (rc == TAI_OK) {
            offset += chunk;
            pal->sleep_ms((uint32_t)(chunk * 1000 / (PCM_RATE * 2u)));
        }
    }
    uint64_t before_end = pal->time_ms();
    if (interrupted) rc = TAI_ERR_AGAIN;
    else if (rc == TAI_OK) rc = tai_send_audio_end(ctx);
    uint64_t ended = pal->time_ms();
    printf("Host PCM pcm=%zu upload_ms=%llu begin_ms=%llu send_total_ms=%llu max_send_ms=%llu end_ms=%llu rc=%d\n",
           offset, (unsigned long long)(ended - started), (unsigned long long)begin_ms,
           (unsigned long long)send_total_ms, (unsigned long long)max_send_ms,
           (unsigned long long)(ended - before_end), rc);
    return rc;
}

static int parse_region(const char *s, iot_region_t *region)
{
    static const struct { const char *name; iot_region_t value; } regions[] = {
        {"AY", AY}, {"AZ", AZ}, {"UEAZ", UEAZ}, {"EU", EU},
        {"WEAZ", WEAZ}, {"IN", IN}, {"SG", SG}
    };
    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
        if (strcmp(s, regions[i].name) == 0) {
            *region = regions[i].value;
            return 0;
        }
    }
    return -1;
}

static int read_credential(const char *name, char *out, size_t cap, size_t min)
{
    const char *value = getenv(name);
    if (!value) value = out;
    if (strlen(value) < min) {
        fprintf(stderr, "%s is required (at least %zu bytes)\n", name, min);
        return -1;
    }
    return value == out ? 0 : demo_copy_field(out, cap, value, name);
}

static int has_text(const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)text[i] > ' ') return 1;
    return 0;
}

static void accumulate_output(demo_ctx_t *dc, const char *text, size_t len)
{
    tai_text_msg_t chunk = {
        .text = text, .len = len, .stream_flag = TAI_STREAM_MIDDLE,
        .seq = dc->output.seq + 1
    };
    demo_textbuf_accum(&dc->output, &chunk);
}

static int print_workflow_result(demo_textbuf_t *output)
{
    demo_textbuf_flush(output);
    if (!output->len || output->dropped ||
        memchr(output->buf, '\0', output->len)) {
        fprintf(stderr, "Workflow JSON is empty, contains NUL, or was dropped\n");
        return -1;
    }
    cJSON *root = cJSON_ParseWithLengthOpts(output->buf, output->len + 1, NULL, 1);
    if (!cJSON_IsObject(root)) {
        fprintf(stderr, "Workflow output must be one complete JSON object (no trailing text)\n");
        cJSON_Delete(root);
        return -1;
    }
    if (!cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(root, "result"))) {
        fprintf(stderr, "decide output requires a boolean result field\n");
        cJSON_Delete(root);
        return -1;
    }
    puts("----------------------");
    puts("[Workflow JSON parsed]");
    const cJSON *field;
    cJSON_ArrayForEach(field, root) {
        const char *type = cJSON_IsString(field) ? "string" :
                           cJSON_IsNumber(field) ? "number" :
                           cJSON_IsBool(field) ? "boolean" :
                           cJSON_IsNull(field) ? "null" :
                           cJSON_IsArray(field) ? "array" : "object";
        char *value = cJSON_PrintUnformatted(field);
        if (!value) {
            fprintf(stderr, "Cannot format workflow JSON field\n");
            cJSON_Delete(root);
            return -1;
        }
        printf("  %s (%s): %s\n", field->string, type, value);
        cJSON_free(value);
    }
    puts("----------------------");
    cJSON_Delete(root);
    return 0;
}

/* Save the full NLG text for one case to a JSON file. */
static int save_nlg_json(const char *action, size_t case_index,
                          const char *text, size_t len)
{
    char path[128];
    snprintf(path, sizeof(path), "nlg-output-%zu-%s.json", case_index + 1, action);
    FILE *f = fopen(path, "w");
    if (!f) { perror("Cannot create NLG JSON file"); return -1; }

    cJSON *root = cJSON_CreateObject();
    int failed = !root;
    if (!failed) {
        char *copy = malloc(len + 1);
        if (copy) { memcpy(copy, text, len); copy[len] = '\0'; }
        failed = !copy ||
                 !cJSON_AddStringToObject(root, "action", action) ||
                 !cJSON_AddNumberToObject(root, "case", (double)(case_index + 1)) ||
                 !cJSON_AddStringToObject(root, "nlg_content", copy ? copy : "");
        free(copy);
    }
    if (!failed) {
        char *json = cJSON_Print(root);
        failed = !json || fputs(json, f) < 0;
        cJSON_free(json);
    }
    cJSON_Delete(root);
    if (fclose(f) != 0) failed = 1;
    if (failed) { unlink(path); fprintf(stderr, "Cannot write NLG JSON\n"); return -1; }
    printf("[NLG JSON saved] %s\n", path);
    return 0;
}

/* Preserve the returned JSON text without wrapping it in another object. */
static int save_workflow_json(demo_textbuf_t *output)
{
    demo_textbuf_flush(output);
    if (!output->len || output->dropped || memchr(output->buf, '\0', output->len)) {
        fprintf(stderr, "Skipping empty or incomplete workflow JSON\n");
        return 0;
    }
    cJSON *root = cJSON_ParseWithLengthOpts(output->buf, output->len + 1, NULL, 1);
    if (!root) {
        fprintf(stderr, "Skipping invalid workflow JSON\n");
        return 0;
    }
    cJSON_Delete(root);

    char path[] = "workflow-output-XXXXXX.json";
    int fd = mkstemps(path, 5);
    if (fd < 0) {
        perror("Cannot create workflow JSON file");
        return -1;
    }
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        perror("Cannot open workflow JSON file");
        close(fd);
        unlink(path);
        return -1;
    }
    int failed = fwrite(output->buf, 1, output->len, file) != output->len;
    if (fclose(file) != 0) failed = 1;
    if (failed) {
        fprintf(stderr, "Cannot write workflow JSON file\n");
        unlink(path);
        return -1;
    }
    printf("[Workflow JSON saved] %s (%zu bytes)\n", path, output->len);
    return 0;
}

/* Separately report ASR envelopes so recognition cannot count as a role reply. */
static int log_asr(const char *text, size_t len)
{
    if (!demo_memfind(text, len, "\"ASR\"")) return 0;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(text, len, &end, 0);
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(root, "bizType");
    while (end && end < text + len && json_is_space(*end)) end++;
    int asr = cJSON_IsString(type) && strcmp(type->valuestring, "ASR") == 0 &&
              end == text + len;
    cJSON_Delete(root);
    if (asr) {
        fputs("[Cloud ASR] ", stdout);
        fwrite(text, 1, len, stdout);
        fputc('\n', stdout);
        fflush(stdout);
    }
    return asr;
}

/* Called under the application mutex. Display content without the NLG envelope. */
static void print_text(demo_ctx_t *dc, const char *text, size_t len)
{
    if (dc->audio_input && log_asr(text, len)) return;
    size_t raw_len = 0;
    const char *raw = nlg_extract_content(text, len, &raw_len);
    if (raw) {
        char *decoded = malloc(raw_len + 1);
        int n = decoded ? json_unescape(raw, raw_len, decoded, raw_len + 1) : -1;
        if (n < 0) {
            fprintf(stderr, "Cannot decode NLG content\n");
            dc->output.dropped++;
        } else {
            dc->meaningful |= has_text(decoded, (size_t)n);
            accumulate_output(dc, decoded, (size_t)n);
        }
        free(decoded);
        fputs("[NLG content] ", stdout);
        nlg_print_content(text, len);
        fputc('\n', stdout);
    } else {
        fwrite(text, 1, len, stdout);
        fputc('\n', stdout);
        dc->meaningful |= has_text(text, len);
        accumulate_output(dc, text, len);
    }
    fflush(stdout);
}

static void on_text(tai_ctx_t *ctx, const tai_text_msg_t *msg, void *ud)
{
    (void)ctx;
    demo_ctx_t *dc = ud;
    dc->pal->mutex_lock(dc->mutex);
    if (dc->active && !dc->failed) {
        size_t raw_len;
        if (dc->audio_input && log_asr(msg->text, msg->len)) goto out;
        /* Complete NLG lines can arrive on MIDDLE chunks. Other text must be
         * reassembled before interpreting it, including fragmented NLG JSON. */
        if ((dc->text.len == 0 || dc->text.done) &&
            nlg_extract_content(msg->text, msg->len, &raw_len)) {
            print_text(dc, msg->text, msg->len);
        } else if (demo_textbuf_accum(&dc->text, msg) == 1) {
            print_text(dc, dc->text.buf, dc->text.len);
        }
        if (dc->text.dropped) dc->failed = 1;
    }
out:
    dc->pal->mutex_unlock(dc->mutex);
}

static void on_audio(tai_ctx_t *ctx, const tai_audio_msg_t *msg, void *ud)
{
    (void)ctx;
    demo_ctx_t *dc = ud;
    dc->pal->mutex_lock(dc->mutex);
    if (!dc->active || dc->failed) goto out;

    /* Packet type already selected on_audio. The media header's data_id
     * identifies the stream in this response and can also occur in on_text.
     * One Event is in flight, bounded by the send and the server's EventEnd. */
    size_t index = 0;
    while (index < dc->tts_count && dc->tts[index].data_id != msg->data_id) index++;
    int starts = msg->stream_flag == TAI_STREAM_START || msg->stream_flag == TAI_STREAM_ONE_SHOT;
    if (!msg->len && msg->stream_flag != TAI_STREAM_START) goto out;
    if (index == dc->tts_count && (!starts || index == MAX_TTS_STREAMS_PER_EVENT)) {
        fprintf(stderr, "Unexpected TTS stream (data_id=%u, flag=%u) or too many audio streams\n",
                (unsigned)msg->data_id, (unsigned)msg->stream_flag);
        dc->failed = 1;
        goto out;
    }

    if (msg->len && (msg->codec != TAI_AUDIO_PCM || msg->sample_rate != PCM_RATE ||
                     msg->len > MAX_TTS_BYTES - dc->tts_bytes)) {
        fprintf(stderr, "Unexpected TTS audio (codec=%u rate=%u) or response exceeds 4 MiB\n",
                (unsigned)msg->codec, (unsigned)msg->sample_rate);
        dc->failed = 1;
        goto out;
    }
    tts_stream_t *stream = &dc->tts[index];
    if (index == dc->tts_count) {
        dc->tts_count++;
        stream->data_id = msg->data_id;
    }
    if (!stream->len && msg->len) {
        printf("[Cloud TTS] PCM %u Hz, data_id=%u, event=%s\n", PCM_RATE,
               (unsigned)msg->data_id, msg->event_id ? msg->event_id : "");
    }
    size_t need = stream->len + msg->len;
    if (need > stream->cap) {
        size_t cap = stream->cap ? stream->cap : 4096;
        while (cap < need) cap *= 2;
        uint8_t *data = realloc(stream->data, cap);
        if (!data) {
            fprintf(stderr, "Cannot buffer TTS audio\n");
            dc->failed = 1;
            goto out;
        }
        stream->data = data;
        stream->cap = cap;
    }
    if (msg->len) memcpy(stream->data + stream->len, msg->data, msg->len);
    if (msg->len && dc->audio_input) {
        uint64_t arrived = dc->pal->time_ms();
        if (!dc->first_tts_ms) dc->first_tts_ms = arrived;
        if (dc->last_tts_ms && arrived - dc->last_tts_ms > dc->tts_gap_ms)
            dc->tts_gap_ms = arrived - dc->last_tts_ms;
        dc->last_tts_ms = arrived;
    }
    stream->len = need;
    dc->tts_bytes += msg->len;
out:
    dc->pal->mutex_unlock(dc->mutex);
}

static void write_le32(uint8_t *dest, uint32_t value)
{
    for (size_t i = 0; i < 4; i++) dest[i] = (uint8_t)(value >> (8 * i));
}

/* EventEnd closes the response. The SDK can suppress empty audio END packets. */
static int save_tts_wav(const tts_stream_t *stream)
{
    uint8_t header[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a'
    };
    write_le32(header + 4, 36 + (uint32_t)stream->len);
    write_le32(header + 24, PCM_RATE);
    write_le32(header + 28, PCM_RATE * 2u);
    write_le32(header + 40, (uint32_t)stream->len);

    char path[] = "workflow-tts-XXXXXX.wav";
    int fd = mkstemps(path, 4);
    if (fd < 0) {
        perror("Cannot create TTS WAV");
        return -1;
    }
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(path);
        return -1;
    }
    int failed = fwrite(header, 1, sizeof(header), file) != sizeof(header) ||
                 fwrite(stream->data, 1, stream->len, file) != stream->len;
    if (fclose(file) != 0) failed = 1;
    if (failed) {
        unlink(path);
        fprintf(stderr, "Cannot write TTS WAV\n");
        return -1;
    }
    printf("[Workflow TTS saved] %s (%zu PCM bytes, data_id=%u)\n",
           path, stream->len, (unsigned)stream->data_id);
    return 0;
}

static void on_image(tai_ctx_t *ctx, const tai_image_msg_t *msg, void *ud)
{
    (void)ctx;
    demo_ctx_t *dc = ud;
    dc->pal->mutex_lock(dc->mutex);
    if (!dc->active || dc->failed) goto out;
    // New：最多接受 MAX_IMAGE_PER_EVENT 张图片
    if (dc->image_count >= MAX_IMAGE_PER_EVENT) {
        fprintf(stderr, "Too many images received; max is %zu\n", (size_t)MAX_IMAGE_PER_EVENT);
        dc->failed = 1;
        goto out;
    }
    // New：获取当前图片槽位
    image_slot_t *slot = &dc->image[dc->image_count];

    if (msg->stream_flag == TAI_STREAM_START ||
        msg->stream_flag == TAI_STREAM_ONE_SHOT) {
        if (slot->started || slot->done) {
            fprintf(stderr, "Expected one image stream per Event\n");
            dc->failed = 1;
            goto out;
        }
        slot->started = 1;
        slot->format = msg->format;
    }
    if (!slot->started || msg->len > MAX_IMAGE_BYTES - slot->len) {
        fprintf(stderr, "Image stream missing START or exceeds 16 MiB\n");
        dc->failed = 1;
        goto out;
    }

    size_t need = slot->len + msg->len;

    if (need > slot->cap) {
        size_t cap = slot->cap ? slot->cap : 4096;
        while (cap < need) cap *= 2;
        uint8_t *image = realloc(slot->data, cap);
        if (!image) {
            fprintf(stderr, "Cannot buffer generated image\n");
            dc->failed = 1;
            goto out;
        }
        slot->data = image;
        slot->cap = cap;
    }
    if (msg->len) memcpy(slot->data + slot->len, msg->data, msg->len);
    slot->len = need;
    if (msg->stream_flag == TAI_STREAM_END ||
        msg->stream_flag == TAI_STREAM_ONE_SHOT) {
        slot->started = 0;
        slot->done = slot->len != 0;
        
        // 接收完成后切换至下一张图片
        if (slot->done) 
            dc->image_count++;
        else
            dc->failed = 1;
    }
out:
    dc->pal->mutex_unlock(dc->mutex);
}

/* Find the end of one JPEG, skipping metadata and escaped scan bytes. */
static size_t jpeg_length(const uint8_t *data, size_t len)
{
    if (len < 2 || data[0] != 0xff || data[1] != 0xd8) return 0;
    size_t pos = 2;
    int scan = 0;
    while (pos < len) {
        if (scan) {
            while (pos < len && data[pos] != 0xff) pos++;
        }
        if (pos >= len || data[pos++] != 0xff) return 0;
        while (pos < len && data[pos] == 0xff) pos++;
        if (pos >= len) return 0;
        uint8_t marker = data[pos++];
        if (scan && (marker == 0x00 || (marker >= 0xd0 && marker <= 0xd7)))
            continue;
        if (marker == 0xd9) return pos;
        if (marker == 0x00 || marker == 0xd8) return 0;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (len - pos < 2) return 0;
        size_t segment_len = ((size_t)data[pos] << 8) | data[pos + 1];
        if (segment_len < 2 || segment_len > len - pos) return 0;
        pos += segment_len;
        scan = marker == 0xda;
    }
    return 0;
}

/* The owning thread saves only after EventEnd; callbacks no longer mutate it. */
static int save_image(const image_slot_t *slot, size_t number)
{
    char path[64];
    const char *suffix = slot->format == TAI_IMG_JPEG ? ".jpeg" :
                         slot->format == TAI_IMG_PNG ? ".png" : "";
    snprintf(path, sizeof(path), "workflow-image-%zu-XXXXXX%s", number, suffix);
    int fd = mkstemps(path, (int)strlen(suffix));
    if (fd < 0) {
        perror("Cannot create image file");
        return -1;
    }
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(path);
        return -1;
    }
    int failed = fwrite(slot->data, 1, slot->len, file) != slot->len;
    if (fclose(file) != 0) failed = 1;
    if (failed) {
        fprintf(stderr, "Cannot save complete image\n");
        unlink(path);
        return -1;
    }
    printf("[Workflow image saved] %s (%zu bytes, %s)\n", path, slot->len,
           slot->format == TAI_IMG_PNG ? "PNG" :
           slot->format == TAI_IMG_JPEG ? "JPEG" : "unknown format");
    return 0;
}

static void on_event(tai_ctx_t *ctx, const tai_event_msg_t *msg, void *ud)
{
    demo_ctx_t *dc = ud;
    if (msg->event_type == TAI_EVT_MCP_CMD) {
        /* Never hold the application mutex across an SDK send. */
        demo_mcp_reply_no_tools(ctx, msg);
        return;
    }
    dc->pal->mutex_lock(dc->mutex);
    printf("[Event type=%u id=%s]\n", (unsigned)msg->event_type,
           msg->event_id ? msg->event_id : "");
    if (msg->len) {
        fputs("[Event payload] ", stdout);
        fwrite(msg->data, 1, msg->len, stdout);
        fputc('\n', stdout);
    }
    if (msg->event_type == TAI_EVT_CHAT_BREAK ||
        msg->event_type == TAI_EVT_SERVER_TIMEOVER) {
        fprintf(stderr, "Interrupted or timed out by server; not replaying\n");
        dc->failed = 1;
    } else if (msg->event_type == TAI_EVT_END && dc->active) {
        if (demo_textbuf_flush(&dc->text))
            print_text(dc, dc->text.buf, dc->text.len);
        if (dc->pal->time_ms() >= dc->deadline) {
            fprintf(stderr, "EventEnd arrived after the response deadline\n");
            dc->failed = 1;
        }
        int expects_image = strcmp(dc->action, "generate-img") == 0;
        int image_started = 0;
        for (size_t j = 0; j < MAX_IMAGE_PER_EVENT; j++) {
            if (dc->image[j].started) {
                image_started = 1;
                break;
            }
        }
        if (image_started ||
            (expects_image ? dc->image_count == 0 :
             (dc->text.dropped || dc->output.dropped || !dc->meaningful))) {
            fprintf(stderr, "EventEnd without the expected complete %s response\n",
                    expects_image ? "image" : "text");
            dc->failed = 1;
        }
        if (dc->expect_tts && !dc->tts_bytes) {
            fprintf(stderr, "EventEnd without a nonempty PCM TTS response\n");
            dc->failed = 1;
        }
        for (size_t i = 0; i < dc->tts_count; i++) {
            if (dc->tts[i].len % 2 != 0) {
                fprintf(stderr, "Incomplete PCM sample at EventEnd (data_id=%u)\n",
                        (unsigned)dc->tts[i].data_id);
                dc->failed = 1;
            }
        }
        if (!dc->failed && strcmp(dc->action, "decide") == 0 &&
            print_workflow_result(&dc->output) != 0)
            dc->failed = 1;
        /* Save the full NLG text to a JSON file for every non-image case. */
        if (!dc->bridge && !dc->failed && strcmp(dc->action, "generate-img") != 0) {
            demo_textbuf_flush(&dc->output);
            if (dc->output.len &&
                save_nlg_json(dc->action, dc->case_index,
                              dc->output.buf, dc->output.len) != 0)
                dc->failed = 1;
        }
        dc->done = 1;
        dc->active = 0;
    }
    fflush(stdout);
    dc->pal->mutex_unlock(dc->mutex);
}

static void on_disconnect(tai_ctx_t *ctx, const tai_disconnect_msg_t *msg, void *ud)
{
    (void)ctx;
    demo_ctx_t *dc = ud;
    dc->pal->mutex_lock(dc->mutex);
    fprintf(stderr, "Disconnected: reason=%u code=%u detail=%u; not replaying\n",
            (unsigned)msg->reason, (unsigned)msg->close_code, (unsigned)msg->detail);
    dc->failed = 1;
    dc->pal->mutex_unlock(dc->mutex);
}

int main(int argc, char **argv)
{
    int result = 1;
    size_t case_count = 0, completed = 0;
    workflow_case_t *cases = calloc((size_t)argc + 3, sizeof(*cases));
    if (!cases) { fprintf(stderr, "Out of memory\n"); return 1; }
    const char *text = NULL;
    const char *image_path = NULL;
    const char *pcm_path = NULL;
    const char *history_json = NULL;
    const char *agent_code = NULL;
    uint8_t *input_jpeg = NULL;
    size_t input_jpeg_len = 0;
    uint8_t *input_pcm = NULL;
    size_t input_pcm_len = 0;
    int32_t timeout = DEFAULT_TIMEOUT;
    iot_client_config_t iot_cfg = {
        .region = AY, .env = PROD, .mqtt_disable_auto_connect = true
    };
    const pal_t *pal = NULL;
    iot_client_t *iot = NULL;
    tai_ctx_t *ctx = NULL;
    void *ctx_mem = NULL;
    demo_ctx_t dc = {0};
    tai_conn_params_t cp;
    char token[4096] = {0};
    const char *soul_prompt = NULL;
    int bridge_fd = -1;
    FILE *bridge_out = NULL;
    char bridge_line[MAX_BRIDGE_LINE_BYTES + 1];
    char *bridge_text = NULL;
    char *turn_params = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bridge-stdio") == 0) {
            dc.bridge = 1;
        } else if (strcmp(argv[i], "--tts") == 0) {
            dc.expect_tts = 1;
        } else if (strcmp(argv[i], "--pcm") == 0 || strcmp(argv[i], "--history") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "%s requires a nonempty value\n", argv[i]);
                goto cleanup;
            }
            if (strcmp(argv[i], "--pcm") == 0) pcm_path = argv[i + 1];
            else history_json = argv[i + 1];
            i++;
        } else if (strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            result = 0;
            goto cleanup;
        } else if (strcmp(argv[i], "--case") == 0) {
            if (i + 2 >= argc || !argv[i + 1][0] ||
                parse_int32(argv[i + 2], &cases[case_count].count) != 0) {
                fprintf(stderr, "--case requires a nonempty ACTION and signed 32-bit COUNT\n");
                goto cleanup;
            }
            cases[case_count++].action = argv[i + 1];
            i += 2;
        } else if (strcmp(argv[i], "--image") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "--image requires a nonempty JPEG path\n");
                goto cleanup;
            }
            image_path = argv[++i];
        } else if (strcmp(argv[i], "--text") == 0 ||
                   strcmp(argv[i], "--agent-code") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "%s requires a nonempty value\n", argv[i]);
                goto cleanup;
            }
            if (strcmp(argv[i], "--text") == 0) text = argv[i + 1];
            else agent_code = argv[i + 1];
            i++;
        } else if (strcmp(argv[i], "--region") == 0) {
            if (i + 1 >= argc || parse_region(argv[i + 1], &iot_cfg.region) != 0) {
                fprintf(stderr, "--region requires AY, AZ, UEAZ, EU, WEAZ, IN or SG\n");
                goto cleanup;
            }
            i++;
        } else if (strcmp(argv[i], "--timeout") == 0) {
            if (i + 1 >= argc || parse_int32(argv[i + 1], &timeout) != 0 ||
                timeout < 1 || timeout > MAX_TIMEOUT) {
                fprintf(stderr, "--timeout requires an integer from 1 to 3600\n");
                goto cleanup;
            }
            i++;
        } else if (strcmp(argv[i], "--soul-prompt") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "--soul-prompt requires a nonempty value\n");
                goto cleanup;
            }
            soul_prompt = argv[++i];

        } else {
            fprintf(stderr, "Unknown option: %s (see --help)\n", argv[i]);
            goto cleanup;
        }
    }

    dc.audio_input = pcm_path != NULL;
    dc.expect_tts |= dc.audio_input;
    if ((dc.expect_tts || history_json) && (!soul_prompt || dc.bridge || case_count || image_path)) {
        fprintf(stderr, "--tts, --pcm and --history require a standalone --soul-prompt chat without an image\n");
        goto cleanup;
    }
    if (dc.audio_input && text) {
        fprintf(stderr, "--pcm supplies the user input and cannot be combined with --text\n");
        goto cleanup;
    }
    if (history_json) {
        cJSON *history = strlen(history_json) <= MAX_BRIDGE_HISTORY_BYTES ?
            cJSON_ParseWithOpts(history_json, NULL, 1) : NULL;
        int valid = cJSON_IsArray(history);
        cJSON_Delete(history);
        if (!valid) {
            fprintf(stderr, "--history requires a JSON array of at most %d bytes\n", MAX_BRIDGE_HISTORY_BYTES);
            goto cleanup;
        }
    }

    if (dc.bridge && (!soul_prompt || case_count || image_path || text)) {
        fprintf(stderr, "--bridge-stdio requires --soul-prompt and no --case, --image or --text\n");
        goto cleanup;
    }
    if (dc.bridge) {
        bridge_fd = dup(STDOUT_FILENO);
        if (bridge_fd < 0 || !(bridge_out = fdopen(bridge_fd, "w"))) goto cleanup;
        bridge_fd = -1;
        if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) goto cleanup;
        setvbuf(bridge_out, NULL, _IOLBF, 0);
    }

    if (soul_prompt && case_count > 0) {
        fprintf(stderr, "--soul-prompt cannot be used with --case\n");
        goto cleanup;
    }

    int implicit_image_case = image_path && !case_count && !soul_prompt;

    if (soul_prompt) {
        cases[0] = (workflow_case_t){.action = "chat", .count = 1};
        case_count = 1;
    } else if (implicit_image_case) {
        cases[case_count++].action = "generate-img";
    } else if (!case_count) {
        cases[0] = (workflow_case_t){.action = "chat", .count = 1};
        cases[1] = (workflow_case_t){.action = "generate-img", .count = 1};
        cases[2] = (workflow_case_t){.action = "decide", .count = 1};
        case_count = 3;
    }

    if (image_path) {
        input_jpeg = load_jpeg(image_path, &input_jpeg_len);
        if (!input_jpeg) goto cleanup;
    }
    if (pcm_path) {
        input_pcm = load_pcm(pcm_path, &input_pcm_len);
        if (!input_pcm) goto cleanup;
    }

    if (read_credential("TUYA_DEVICE_ID", iot_cfg.devid,
                        sizeof(iot_cfg.devid), 1) != 0 ||
        read_credential("TUYA_SECRET_KEY", iot_cfg.secret_key,
                        sizeof(iot_cfg.secret_key), 16) != 0 ||
        read_credential("TUYA_LOCAL_KEY", iot_cfg.local_key,
                        sizeof(iot_cfg.local_key), 16) != 0)
        goto cleanup;

    pal = tai_pal_posix();
    if (iot_init(pal) != OPRT_OK) {
        fprintf(stderr, "iot_init failed\n");
        goto cleanup;
    }
    for (size_t i = 0; !implicit_image_case && i < case_count; i++) {
        if (soul_prompt != NULL) {
            cases[i].json = build_chat_params(soul_prompt, history_json ? history_json :
                                             dc.expect_tts ? "[]" : "");
        }
        else {
            cases[i].json = build_workflow_params(cases[i].action, cases[i].count);
        }
        if (!cases[i].json) {
            fprintf(stderr, "Cannot serialize workflow inputs\n");
            goto cleanup;
        }
    }
    dc.pal = pal;
    dc.mutex = pal->mutex_create();
    if (!dc.mutex) { fprintf(stderr, "Cannot create mutex\n"); goto cleanup; }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    fprintf(stderr, "Use a WARN-level SDK build before supplying credentials; redact logs before sharing.\n");
    iot = iot_client_init(&iot_cfg);
    if (!iot) { fprintf(stderr, "iot_client_init failed\n"); goto cleanup; }
    iot_atop_rejection_t rejection = {0};
    int rc = iot_client_get_session_token_ex(iot, agent_code, token, sizeof(token), &rejection);
    if (rc != OPRT_OK || !token[0]) {
        fprintf(stderr, "Session token failed: rc=%d code=%s message=%s\n",
                rc, rejection.code, rejection.msg);
        fprintf(stderr, "Check activated credentials, region, product Agent and privacy agreement.\n");
        goto cleanup;
    }
    if (parse_token(token, &cp) != 0 || !cp.derived_client_id[0] || !cp.agent_token[0]) {
        fprintf(stderr, "Token lacks usable connection identity or Agent token\n");
        goto cleanup;
    }
    iot_client_deinit(iot);
    iot = NULL;
    if (interrupted) goto cleanup;

    tai_config_t cfg = {
        .host = cp.host, .port = cp.port, .tls_sni = cp.tls_sni,
        .device_id = cp.derived_client_id, .local_key = iot_cfg.local_key,
        .protocol_version = TAI_VER_21, .client_type = TAI_CLIENT_DEVICE,
        .sign_level = TAI_SIGN_HMAC_SHA256,
        .biz_code = (uint32_t)cp.biz_code, .biz_tag = (uint64_t)cp.biz_tag,
        .agent_token = cp.agent_token,
        .event_custom_param_json = cases[0].json,
        .on_audio = dc.expect_tts ? on_audio : NULL,
        .pal = pal, .on_text = on_text, .on_image = on_image, .on_event = on_event,
        .on_disconnect = on_disconnect, .user_data = &dc
    };
    ctx_mem = pal->malloc(tai_ctx_size());
    if (!ctx_mem || !(ctx = tai_ctx_init(ctx_mem, &cfg))) {
        fprintf(stderr, "Cannot initialize TAI context\n");
        goto cleanup;
    }
    rc = tai_connect(ctx);
    if (rc != TAI_OK) {
        fprintf(stderr, "tai_connect failed: %d\n", rc);
        goto cleanup;
    }
    for (size_t i = 0; (dc.bridge || i < case_count) && !interrupted; i++) {
        if (dc.bridge) {
            free(bridge_text);
            bridge_text = NULL;
            if (!fgets(bridge_line, sizeof(bridge_line), stdin)) break;
            size_t n = strlen(bridge_line);
            if (!n || bridge_line[n - 1] != '\n') {
                fprintf(bridge_out, "{\"error\":\"invalid request\"}\n");
                break;
            }
            cJSON *request = cJSON_ParseWithLengthOpts(bridge_line, n + 1, NULL, 1);
            cJSON *item = cJSON_GetObjectItemCaseSensitive(request, "text");
            cJSON *history = cJSON_GetObjectItemCaseSensitive(request, "history");
            if (cJSON_IsString(item) && item->valuestring[0] &&
                strlen(item->valuestring) <= 2048 &&
                (!history || (cJSON_IsString(history) &&
                              strlen(history->valuestring) <= MAX_BRIDGE_HISTORY_BYTES))) {
                bridge_text = strdup(item->valuestring);
                if (bridge_text)
                    turn_params = build_chat_params(soul_prompt, history ? history->valuestring : "");
            }
            cJSON_Delete(request);
            if (!turn_params) {
                fprintf(bridge_out, "{\"error\":\"invalid request\"}\n");
                break;
            }
        }
        size_t ci = dc.bridge ? 0 : i;
        pal->mutex_lock(dc.mutex);
        int failed = dc.failed;
        uint64_t deadline = pal->time_ms() + (uint64_t)timeout * 1000 +
                            input_pcm_len * 1000 / (PCM_RATE * 2u);
        dc.deadline = deadline;
        dc.active = !failed;
        dc.done = dc.meaningful = 0;
        dc.action = cases[ci].action;
        dc.case_index = i;
        
        dc.image_count = 0;
        for (size_t j = 0; j < MAX_IMAGE_PER_EVENT; j++) {
            dc.image[j].len = 0; // 每一次事件开始，重置图片槽位的长度
            dc.image[j].started = dc.image[j].done = 0;
            dc.image[j].format = 0;
        }
        demo_textbuf_reset(&dc.text);
        demo_textbuf_reset(&dc.output);
        pal->mutex_unlock(dc.mutex);
        if (failed) break;
        /* Set the parameters for the next EventStart. */
        tai_set_event_params(ctx, input_pcm ? MANUAL_AUDIO_EVENT : NULL,
                             dc.bridge ? turn_params : cases[ci].json);
        const char *prompt = dc.bridge ? bridge_text : text;
        if (!prompt && !input_pcm)
            prompt = input_jpeg ? DEFAULT_IMAGE_TEXT : default_prompt(cases[ci].action);
        if (!dc.bridge) {
            printf("\n[case %zu/%zu] inputs=%s\n", i + 1, case_count,
                   cases[ci].json ? cases[ci].json : "(none)");
            if (prompt) printf("[USER_TEXT] %s\n", prompt);
        }
        if (input_jpeg) printf("[USER_IMAGE] %zu JPEG bytes\n", input_jpeg_len);
        if (input_pcm) printf("[Audio input] %zu raw PCM bytes, %u Hz, mono, LE16\n", input_pcm_len, PCM_RATE);
        fflush(stdout);
        uint64_t input_sent_ms = 0;
        if (input_pcm) {
            rc = send_pcm(ctx, pal, input_pcm, input_pcm_len);
            input_sent_ms = pal->time_ms();
        } else if (input_jpeg) {
            rc = tai_send_image_with_text(ctx, prompt, strlen(prompt),
                                          input_jpeg, input_jpeg_len, TAI_IMG_JPEG, 0, 0);
        } else {
            rc = tai_send_text(ctx, prompt, strlen(prompt));
        }
        if (turn_params) {
            tai_set_event_params(ctx, NULL, cases[ci].json);
            cJSON_free(turn_params);
            turn_params = NULL;
        }
        if (rc != TAI_OK) {
            fprintf(stderr, "%s failed: %d; not replaying\n",
                    input_pcm ? "PCM send" : input_jpeg ? "tai_send_image_with_text" : "tai_send_text", rc);
            break;
        }
        int done = 0;
        while (!interrupted) {
            pal->mutex_lock(dc.mutex);
            done = dc.done;
            failed = dc.failed;
            pal->mutex_unlock(dc.mutex);
            if (done || failed) break;
            if (pal->time_ms() >= deadline) {
                fprintf(stderr, "Response deadline exceeded (%d seconds)\n", (int)timeout);
                break;
            }
            pal->sleep_ms(20);
        }
        if (input_pcm) {
            pal->mutex_lock(dc.mutex);
            long long first = dc.first_tts_ms ? (long long)dc.first_tts_ms - (long long)input_sent_ms : -1;
            printf("Host TTS tts_ms=%lld tts_gap_ms=%llu response_ms=%llu\n", first,
                   (unsigned long long)dc.tts_gap_ms,
                   (unsigned long long)(pal->time_ms() - input_sent_ms));
            pal->mutex_unlock(dc.mutex);
        }
        if (!done || failed || interrupted) {
            if (dc.bridge) fprintf(bridge_out, "{\"error\":\"cloud response failed\"}\n");
            break;
        }
        if (dc.bridge) {
            demo_textbuf_flush(&dc.output);
            cJSON *response = cJSON_CreateObject();
            char *line = NULL;
            if (response && dc.output.buf && !memchr(dc.output.buf, 0, dc.output.len) &&
                cJSON_AddStringToObject(response, "text", dc.output.buf))
                line = cJSON_PrintUnformatted(response);
            cJSON_Delete(response);
            if (!line) { fprintf(bridge_out, "{\"error\":\"invalid response\"}\n"); break; }
            fprintf(bridge_out, "%s\n", line);
            cJSON_free(line);
            completed++;
            continue;
        }

        /* Validate all boundaries before saving any part of this response. */
        size_t output_count = 0;
        for (size_t j = 0; j < dc.image_count && !dc.failed; j++) {
            const image_slot_t *slot = &dc.image[j];
            size_t offset = 0;
            do {
                size_t n = slot->format == TAI_IMG_JPEG ?
                    jpeg_length(slot->data + offset, slot->len - offset) : slot->len;
                if (!n || ++output_count > MAX_IMAGE_PER_EVENT) {
                    fprintf(stderr, "Invalid image stream or more than %u images\n", MAX_IMAGE_PER_EVENT);
                    dc.failed = 1;
                    break;
                }
                offset += n;
            } while (offset < slot->len);
        }
        size_t image_number = 0;
        for (size_t j = 0; j < dc.image_count && !dc.failed; j++) {
            const image_slot_t *slot = &dc.image[j];
            size_t offset = 0;
            do {
                size_t n = slot->format == TAI_IMG_JPEG ?
                    jpeg_length(slot->data + offset, slot->len - offset) : slot->len;
                image_slot_t image = *slot;
                image.data += offset;
                image.len = n;
                if (save_image(&image, ++image_number) != 0) {
                    dc.failed = 1;
                    break;
                }
                offset += n;
            } while (offset < slot->len);
        }
        if (!dc.failed && strcmp(dc.action, "generate-img") == 0 &&
            !dc.text.dropped && save_workflow_json(&dc.output) != 0)
            dc.failed = 1;
        for (size_t j = 0; j < dc.tts_count && !dc.failed; j++) {
            if (dc.tts[j].len && save_tts_wav(&dc.tts[j]) != 0)
                dc.failed = 1;
        }
        if (dc.failed) break;
        completed++;
    }

cleanup:
    /* Join before inspecting final state or releasing borrowed callback data. */
    if (ctx) {
        tai_disconnect(ctx);
        if (completed == case_count && !dc.failed && !interrupted) result = 0;
        tai_ctx_deinit(ctx);
    }
    if (interrupted) { fprintf(stderr, "Interrupted; not replaying\n"); result = 1; }
    if (ctx_mem) pal->free(ctx_mem);
    if (iot) iot_client_deinit(iot);
    if (dc.mutex) pal->mutex_destroy(dc.mutex);
    demo_textbuf_free(&dc.text);
    demo_textbuf_free(&dc.output);
    for (size_t i = 0; i < dc.tts_count; i++) free(dc.tts[i].data);
    for (size_t i = 0; i < MAX_IMAGE_PER_EVENT; i++) {
        free(dc.image[i].data);
    }
    free(input_jpeg);
    free(input_pcm);
    free(bridge_text);
    cJSON_free(turn_params);
    if (bridge_out) fclose(bridge_out);
    if (bridge_fd >= 0) close(bridge_fd);
    for (size_t i = 0; i < case_count; i++)
        if (cases[i].json) cJSON_free(cases[i].json);
    free(cases);
    if (ctx_mem)
        printf("Responses received: %zu/%zu; %s. Workflow branch/count verification requires cloud evidence.\n",
               completed, case_count, result == 0 ? "completed" : "failed");
    return result;
}
