#pragma once

#include "config.h"
#include <SDL_thread.h>
#include "ss4s.h"
#include "client.h"
#include "app_settings.h"
#include "stream/input/session_input.h"
#include "stream/session.h"
#include "stream/adaptive_bitrate.h"
#include "embed_wrapper.h"

#if TARGET_WEBOS
#include "platform/webos/game_mode.h"
#endif

typedef struct app_t app_t;

struct session_t {
    session_config_t config;

    app_t *app;

    STREAMING_STATE state;
    int display_width, display_height;

    stream_input_t input;
    /* SERVER_DATA and CONFIGURATION is cloned rather than referenced */
    SERVER_DATA *server;
    int app_id;
    char *app_name;
    bool interrupted;
    bool quitapp;
    bool force_relaunch;
#if FEATURE_EMBEDDED_SHELL
    bool embed;
    embed_process_t *embed_process;
#endif
    SS4S_AudioCapabilities audio_cap;
    SS4S_VideoCapabilities video_cap;
    SDL_cond *cond;
    SDL_mutex *mutex;
    SDL_Thread *thread;
    SS4S_Player *player;
    adaptive_bitrate_service_t *abr;
    /* Why the connection ended (connectionTerminated) and the stage a start failed at. */
    int termination_code;
    int failed_stage;
#if TARGET_WEBOS
    webos_game_mode_state_t *webos_game_mode;
#endif
};

void session_set_state(session_t *session, STREAMING_STATE state);

#if FEATURE_EMBEDDED_SHELL
bool session_use_embedded(session_t *session);
#endif