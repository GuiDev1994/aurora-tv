#pragma once

#include <stdbool.h>

#include "backend/pcmanager.h"

enum STREAMING_STATE {
    STREAMING_NONE,
    STREAMING_CONNECTING,
    STREAMING_STREAMING,
    STREAMING_DISCONNECTING,
    STREAMING_ERROR
};
typedef enum STREAMING_STATE STREAMING_STATE;

typedef enum streaming_interrupt_reason_t {
    STREAMING_INTERRUPT_USER,
    STREAMING_INTERRUPT_BACKGROUND,
    STREAMING_INTERRUPT_QUIT,
    STREAMING_INTERRUPT_HOST,
    STREAMING_INTERRUPT_ERROR = 0x1000,
    STREAMING_INTERRUPT_WATCHDOG,
    STREAMING_INTERRUPT_NETWORK,
    STREAMING_INTERRUPT_DECODER,
} streaming_interrupt_reason_t;

typedef struct VIDEO_STATS {
    uint32_t totalFrames;
    uint32_t receivedFrames;
    uint32_t networkDroppedFrames;
    uint32_t submittedFrames;
    uint32_t totalReassemblyTime;
    uint32_t totalSubmitTime;
    unsigned long measurementStartTimestamp;
    uint32_t totalCaptureLatency;
    float totalFps;
    float receivedFps;
    float decodedFps;
    float avgDecoderLatency;
    /** Starfish/SMP render queue depth; -1 if unavailable. */
    int videoRenderQueue;
    uint32_t rtt, rttVariance;
    uint64_t receivedBytes;
    uint32_t currentBitrateKbps;
} VIDEO_STATS;

typedef struct VIDEO_INFO {
    const char *format;
    int width;
    int height;
    bool has_host_latency;
    bool has_decoder_latency;
    bool has_render_queue;
} VIDEO_INFO;

typedef struct AUDIO_INFO {
    const char *format;
    const char *channels;
    /** Cumulative SS4S audio feed failures this session (silent gaps). */
    uint32_t feedFailures;
    /** Largest inter-packet gap observed in aud_feed (ms). */
    uint32_t maxGapMs;
} AUDIO_INFO;

typedef struct session_config_t {
    STREAM_CONFIGURATION stream;
    /** HDR requested and the decoder supports it; a 10-bit stream without it is 10-bit SDR. */
    bool hdr;
    bool sops;
    bool view_only;
    bool local_audio;
    bool hardware_mouse;
    bool vmouse;
    int touchpad_mode;
    int touchpad_speed;
    bool touchpad_multitouch;
    bool touchpad_natural_scroll;
    uint8_t stick_deadzone;
    bool report_gamepad_battery;
    bool auto_adjust_bitrate;
    int abr_mode;
} session_config_t;

extern int streaming_errno;
extern char streaming_errmsg[];

/** streaming_errno of a running stream the host ended and said why (Rubylight). */
#define STREAMING_ERROR_HOST_ENDED (-1000)

typedef struct app_t app_t;
typedef struct app_settings_t app_settings_t;
typedef struct session_t session_t;

#include "stream/input/session_input.h"

session_t *session_create(app_t *app, const app_settings_t *config, const SERVER_DATA *server, const APP_LIST *gs_app,
                          bool force_relaunch);

stream_input_t *session_get_input(session_t *session);

void session_destroy(session_t *session);

void session_interrupt(session_t *session, bool quitapp, streaming_interrupt_reason_t reason);

/** True while the streaming worker reports STREAMING_STREAMING (active decode path). */
bool session_is_streaming(const session_t *session);

bool session_start_input(session_t *session);

void session_stop_input(session_t *session);

bool session_has_input(session_t *session);

void session_toggle_vmouse(session_t *session);

bool session_is_vmouse_active(session_t *session);

void session_screen_keyboard_opened(session_t *session);

void session_screen_keyboard_closed(session_t *session);

void session_set_mouse_grab(session_t *session, bool grab);

bool session_accepting_input(session_t *session);

void streaming_display_size(session_t *session, short width, short height);

void streaming_enter_fullscreen(session_t *session);

void streaming_enter_overlay(session_t *session, int x, int y, int w, int h);

void streaming_set_hdr(session_t *session, bool hdr);

void streaming_error(session_t *session, int code, const char *fmt, ...);

/**
 * Adds the host's reason (RustHostLastFailure) to the stream's error message; nothing when reason
 * is NULL or empty. A stream that ended without an error yet becomes STREAMING_ERROR_HOST_ENDED.
 */
void streaming_error_add_host_reason(session_t *session, const char *reason);

/** Adds a line, already translated, to the stream's error message, so that a dialog shows it. */
void streaming_error_add_line(session_t *session, const char *line);
