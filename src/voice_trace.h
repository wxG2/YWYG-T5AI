#pragma once

#include "tal_system.h"

typedef enum {
    VOICE_TRACE_PROTOCOL_LOCK,
    VOICE_TRACE_WRITER,
    VOICE_TRACE_PROTOCOL,
    VOICE_TRACE_TLS_LOCK,
    VOICE_TRACE_TLS_WRITE,
    VOICE_TRACE_TLS_RETRY,
    VOICE_TRACE_TCP_POLL,
    VOICE_TRACE_TCP_SEND,
    VOICE_TRACE_COUNT,
} VOICE_TRACE_METRIC;

void ywyg_voice_trace_sample(VOICE_TRACE_METRIC metric, SYS_TIME_T started, int result,
                             int socket_error, unsigned wire_bytes);
