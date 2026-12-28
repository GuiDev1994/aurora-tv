#include "session_worker.h"
#include "session_priv.h"
#include "app.h"
#include "util/bus.h"
#include "logging.h"
#include "errors.h"
#include "util/user_event.h"
#include "util/i18n.h"
#include "input/input_gamepad.h"
#include "stream/connection/session_connection.h"
#include "stream/audio/session_audio.h"
#include "stream/video/session_video.h"
#include "stream/adaptive_bitrate.h"
#include "stream/host_failure.h"
#include "stream/link_hint.h"
#include "stream/net_watch.h"
#include "app_session.h"
#include "backend/pcmanager/pclist.h"
#include "backend/pcmanager/priv.h"
#include "backend/pcmanager/worker/worker.h"
#include "util/nullable.h"
#include "app_settings.h"

#if TARGET_WEBOS
#include "platform/webos/game_mode.h"
#include "platform/webos/picture_calibration.h"
#include "platform/webos/stream_priority.h"
#include "platform/webos/bt_sniff.h"
#endif

#include <stdlib.h>
#include <stdio.h>

#if TARGET_WEBOS
/* Installer greps this string out of the ELF. */
static const char aurora_build_tag[] __attribute__((used)) = "aurora-v1.8.0";
#endif

/* Rubylight 3.0+ (bandwidthProbeVersion) keeps why it refused this device's stream in the handshake. */
static void add_reason_after_failed_start(session_t *session, GS_CLIENT client, const SERVER_DATA *server) {
    if (session->failed_stage != STAGE_RTSP_HANDSHAKE || server->bandwidthProbeVersion <= 0) {
        return;
    }
    PSERVER_DATA status = serverdata_new();
    if (gs_get_status(client, status, strdup(server->serverInfo.address), server->extPort,
                      app_configuration->unsupported) == GS_OK) {
        streaming_error_add_host_reason(session, status->lastFailure);
    }
    serverdata_free(status);
}

/* The refresh after a stream read serverinfo, where a host that ended the stream may say why;
 * a failed refresh leaves an older stream's reason in the list. */
static void add_reason_after_host_ended(session_t *session, const uuidstr_t *uuid, int refreshed) {
    if (refreshed != GS_OK || !host_failure_ended_stream(session->termination_code)) {
        return;
    }
    pcmanager_lock(pcmanager);
    pclist_t *node = pclist_find_by_uuid(pcmanager, uuid);
    char *reason = node != NULL && node->server != NULL ? strdup_nullable(node->server->lastFailure) : NULL;
    pcmanager_unlock(pcmanager);
    streaming_error_add_host_reason(session, reason);
    free(reason);
}

#define NET_WATCH_TICK_MS 1000
#define NET_WATCH_REPORT_MS 60000

static void net_watch_log(net_watch_t *watch) {
    char line[256], resources[128];
    net_watch_summary(watch, SDL_GetTicks(), line, sizeof(line));
    net_watch_resources(resources, sizeof(resources));
    commons_log_info("Net", "%s", line);
    commons_log_info("Net", "%s", resources);
}

static void net_watch_tick(net_watch_t *watch) {
    if (!watch->readable) {
        return;
    }
    Uint32 now = SDL_GetTicks();
    if (net_watch_sample(watch, now)) {
        static const char *const names[] = {"receiving again", "link up but nothing received", "link down",
                                            "interface gone"};
        commons_log_warn("Net", "%s %s: %s, %u packets sent since the last one received", watch->ifname,
                         watch->driver, names[watch->state],
                         (unsigned) (watch->last.tx_packets - watch->tx_at_last_rx));
        net_watch_log(watch);
    } else if (now - watch->reported_ms >= NET_WATCH_REPORT_MS) {
        net_watch_log(watch);
    }
}

/* "Network error happened" alone sends people to the PC. When the TV's own adapter died, say so. */
static void add_reason_after_network_loss(session_t *session, const net_watch_t *watch) {
    if (!watch->readable || watch->state == NET_WATCH_OK || streaming_errno == GS_OK) {
        return;
    }
    char adapter[64], line[256];
    snprintf(adapter, sizeof(adapter), "%s%s%s", watch->ifname, watch->driver[0] ? ", " : "", watch->driver);
    switch (watch->state) {
        case NET_WATCH_GONE:
            snprintf(line, sizeof(line), locstr("The TV's network adapter (%s) disappeared."), adapter);
            break;
        case NET_WATCH_LINK_DOWN:
            snprintf(line, sizeof(line), locstr("The TV's network adapter (%s) lost its link."), adapter);
            break;
        default:
            snprintf(line, sizeof(line), locstr("The TV's network adapter (%s) is connected but stopped receiving data."),
                     adapter);
            break;
    }
    streaming_error_add_line(session, line);
    if (watch->usb_mbps > 0) {
        streaming_error_add_line(session, locstr("Unplug the adapter from the TV's USB port and plug it in again."));
    }
}

int session_worker(session_t *session) {
    app_t *app = session->app;
    session_set_state(session, STREAMING_CONNECTING);
    bus_pushevent(USER_STREAM_CONNECTING, NULL, NULL);
    streaming_error(session, GS_OK, "");
    PSERVER_DATA server = session->server;
    int appId = session->app_id;
    session->player = NULL;
#if TARGET_WEBOS
    webos_game_mode_state_t *game_mode_state = NULL;
    webos_stream_priority_state_t *stream_prio = NULL;
    webos_bt_sniff_state_t *bt_sniff = NULL;
    session->webos_game_mode = NULL;
#endif

#if TARGET_WEBOS
    /* USB/net buffers must land before UDP sockets (LiStartConnection). */
    stream_prio = webos_stream_priority_enter();
    /* Bluetooth pads batch input at ~77 ms in sniff mode; hold them awake while streaming. */
    bt_sniff = webos_bt_sniff_enter();
#endif

    commons_log_info("Session", "Launch app %d (host currentGame=%d)...", appId, server->currentGame);
    if (session->config.stream.clientRefreshRateX100 > 0) {
        commons_log_info("Session",
                         "Stream mode %dx%dx%d, clientRefreshRateX100=%d (%.2f Hz), bitrate %d kbps",
                         session->config.stream.width, session->config.stream.height,
                         session->config.stream.fps, session->config.stream.clientRefreshRateX100,
                         session->config.stream.clientRefreshRateX100 / 100.0,
                         session->config.stream.bitrate);
    } else {
        commons_log_info("Session", "Stream mode %dx%dx%d, bitrate %d kbps (no fractional refresh rate)",
                         session->config.stream.width, session->config.stream.height,
                         session->config.stream.fps, session->config.stream.bitrate);
    }
    GS_CLIENT client = app_gs_client_new(app);
    /* moonlight-tv + Sunshine PR #2424: webOS NDL Opus only accepts 6ch / 4
     * streams / 2 coupled with mapping [0,1,4,5,2,3] (FL FR SL SR FC LFE).
     * That is surroundParams=642014523. Without it the host sends WAVE order
     * and NDL places Center/LFE on the surrounds. Do not also send a second
     * permute via Sunshine config. */
    const char *surround_params = NULL;
#if TARGET_WEBOS
    if (session->config.stream.audioConfiguration == AUDIO_CONFIGURATION_51_SURROUND) {
        surround_params = "642014523";
        commons_log_info("Session", "webOS 5.1 surroundParams=642014523 (FL FR SL SR FC LFE)");
    }
#endif
    short gamepad_mask;
    /* session_create() refreshed the pad list on the main thread. Always launch with
     * gcmap=0 on Sunshine/Apollo: a non-zero mask plus Controller Arrival made
     * the host allocate two ViGEm pads for one physical controller on first connect.
     * GFE still needs the bitmap at launch. */
    if (server->isGfe) {
        gamepad_mask = app_input_gamepads_mask(&app->input);
    } else {
        gamepad_mask = 0;
    }
    commons_log_info("Session", "Launch gamepad mask=0x%x (local count=%d, gfe=%d)", gamepad_mask,
                     app_input_get_gamepads_count(&app->input), server->isGfe ? 1 : 0);
    int ret = gs_start_app(client, server, &session->config.stream, appId, server->isGfe, session->config.sops,
                           session->config.local_audio, gamepad_mask, surround_params, session->config.hdr,
                           session->force_relaunch);
    if (ret == GS_OK) {
        /* Record this session's HDR configuration so the next connect can detect changes. */
        uuidstr_t host_uuid;
        uuidstr_fromstr(&host_uuid, server->uuid);
        pcmanager_set_last_session(pcmanager, &host_uuid, appId,
                                   session->config.stream.supportedVideoFormats, session->config.hdr);
    }
    if (ret != GS_OK) {
        session_set_state(session, STREAMING_ERROR);
        const char *gs_error = NULL;
        gs_get_error(&gs_error);
        if (gs_error) {
            streaming_error(session, ret, translatable("Failed to launch session: %s (code %d)"), gs_error, ret);
        } else {
            streaming_error(session, ret, translatable("Failed to launch session: gamestream returned %d"), ret);
        }
        commons_log_error("Session", "Failed to launch session: gamestream returned %d, gs_error=%s", ret, gs_error);
        goto thread_cleanup;
    }

    commons_log_info("Session", "Audio %d channels",
                     CHANNEL_COUNT_FROM_AUDIO_CONFIGURATION(session->config.stream.audioConfiguration));

    session->player = SS4S_PlayerOpen();
    SS4S_PlayerSetWaitAudioVideoReady(session->player, true);
    SS4S_PlayerSetViewportSize(session->player, app->ui.width, app->ui.height);
    SS4S_PlayerSetUserdata(session->player, app);

    session_video_prepare_stream(&session->config.stream);

#if TARGET_WEBOS
    /* Force-off experimental SS4S pacing. Enabling it (the default in some
     * modules) caused pan hitch; these setenv calls disable it, they do not
     * add a new pacer. */
    setenv("SS4S_SMOOTH_PACING", "0", 1);
    setenv("SS4S_NDL_SMOOTH_PACING", "0", 1);
    setenv("SS4S_PANEL_PHASE_PACING", "0", 1);
    setenv("SS4S_PAUSE_AT_DECODE_TIME", "0", 1);
#endif

    /* Rubylight paces video by its own route unless the client says it is on
     * Wi-Fi or behind a slower port. Unknown sends nothing: the host's default. */
    link_hint_t link;
    net_watch_t net_watch = {.readable = false};
    if (link_hint_for_host(server->serverInfo.address, &link)) {
        if (!net_watch_init(&net_watch, "/sys/class/net", link.ifname, SDL_GetTicks())) {
            commons_log_info("Net", "%s: counters not readable, not watching it", link.ifname);
        }
        session->config.stream.clientWireless = link.wireless;
        session->config.stream.clientLinkMbps = link.link_mbps;
        if (link.wireless) {
            commons_log_info("Session", "Link to host via %s: wireless", link.ifname);
        } else if (link.link_mbps > 0) {
            commons_log_info("Session", "Link to host via %s: wired, %d Mb/s", link.ifname, link.link_mbps);
        } else {
            commons_log_info("Session", "Link to host via %s: wired, speed unknown", link.ifname);
        }
    } else {
        commons_log_info("Session", "Link to host: interface not found, no link hint");
    }

    session_audio_prepare_callbacks();
    int startResult = LiStartConnectionWithSpeakerPcm(&server->serverInfo, &session->config.stream,
                                                      session_connection_callbacks_prepare(session),
                                                      &ss4s_dec_callbacks, &ss4s_aud_callbacks, session, 0,
                                                      session, 0, session_connection_speaker_callback());
    if (startResult != 0) {
        session_set_state(session, STREAMING_ERROR);
        switch (startResult) {
            case CALLBACKS_SESSION_ERROR_VDEC_UNSUPPORTED:
                streaming_error(session, GS_WRONG_STATE, translatable("Unsupported video codec."));
                break;
            case CALLBACKS_SESSION_ERROR_VDEC_ERROR:
                streaming_error(session, GS_WRONG_STATE, translatable("Failed to open video decoder."));
                break;
            case CALLBACKS_SESSION_ERROR_ADEC_UNSUPPORTED:
                streaming_error(session, GS_WRONG_STATE, translatable("Unsupported audio codec."));
                break;
            case CALLBACKS_SESSION_ERROR_ADEC_ERROR:
                streaming_error(session, GS_WRONG_STATE, translatable("Failed to open audio backend."));
                break;
            default: {
                if (!streaming_errno) {
                    streaming_error(session, GS_WRONG_STATE,
                                    translatable("Failed to start connection: Limelight returned %d (%s)"),
                                    startResult, strerror(startResult));
                }
                break;
            }
        }
        commons_log_error("Session", "Failed to start connection: Limelight returned %d", startResult);
        add_reason_after_failed_start(session, client, server);
        goto thread_cleanup;
    }
#if TARGET_WEBOS
    /* After the decoder is up: changing picture mode before LiStartConnection
     * can tear down NDL and make the session exit immediately. */
    if (session->app->settings.game_mode) {
        const bool hdr = session->app->settings.hdr &&
                         (session->config.stream.supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) != 0;
        game_mode_state = webos_game_mode_enter(hdr);
        session->webos_game_mode = game_mode_state;
    }
    webos_picture_calibration_begin();
#endif
    session_set_state(session, STREAMING_STREAMING);
    bus_pushevent(USER_STREAM_OPEN, NULL, NULL);
    if (adaptive_bitrate_client_runs(session->config.auto_adjust_bitrate, server)) {
        adaptive_bitrate_config_t abr_config = {
            .gs_client = client,
            .server = server,
            .initial_bitrate = session->config.stream.bitrate,
            .mode = (abr_mode_t) session->config.abr_mode,
            .recovery_only = false,
        };
        session->abr = adaptive_bitrate_start(&abr_config);
    } else if (session->config.auto_adjust_bitrate) {
        commons_log_info("ABR", "Off for this stream: Rubylight adapts the bitrate itself");
    }
    SDL_LockMutex(session->mutex);
    while (!session->interrupted) {
        // Wait until interrupted
        if (SDL_CondWaitTimeout(session->cond, session->mutex, NET_WATCH_TICK_MS) == SDL_MUTEX_TIMEDOUT) {
            SDL_UnlockMutex(session->mutex);
            net_watch_tick(&net_watch);
            SDL_LockMutex(session->mutex);
        }
    }
    SDL_UnlockMutex(session->mutex);
    net_watch_tick(&net_watch);
    add_reason_after_network_loss(session, &net_watch);
    bus_pushevent(USER_STREAM_CLOSE, NULL, NULL);

    session_set_state(session, STREAMING_DISCONNECTING);
    LiStopConnection();
    /* Its thread uses the same GS_CLIENT as the requests below. */
    adaptive_bitrate_stop(session->abr, streaming_errno == GS_OK);
    session->abr = NULL;

    if (session->quitapp) {
        commons_log_info("Session", "Sending app quit request ...");
        int quit_ret = pcmanager_quit_host_app(client, server);
        if (quit_ret != GS_OK) {
            commons_log_error("Session", "The app is still running on the host (error %d)", quit_ret);
        }
    }
    worker_context_t update_ctx = {
            .app = app,
            .manager = pcmanager,
    };
    uuidstr_fromstr(&update_ctx.uuid, server->uuid);
    int refreshed = pcmanager_update_by_host(&update_ctx, server->serverInfo.address, server->extPort, true);
    add_reason_after_host_ended(session, &update_ctx.uuid, refreshed);

    // Don't always reset status as error state should be kept
    session_set_state(session, STREAMING_NONE);
    thread_cleanup:
#if TARGET_WEBOS
    webos_picture_calibration_end();
    session->webos_game_mode = NULL;
    webos_game_mode_restore(game_mode_state);
    game_mode_state = NULL;
    webos_stream_priority_leave(stream_prio);
    stream_prio = NULL;
    webos_bt_sniff_leave(bt_sniff);
    bt_sniff = NULL;
#endif
    /* Restore only on a clean exit: streaming_errno != GS_OK means the session
     * ended in error/disconnect and the host is likely unreachable -- the
     * restore round-trips would just block teardown on timeouts. */
    adaptive_bitrate_stop(session->abr, streaming_errno == GS_OK);
    session->abr = NULL;
    session_connection_callbacks_reset(session);
    if (session->player != NULL) {
        SS4S_PlayerClose(session->player);
    }
    gs_destroy(client);
    bus_pushevent(USER_STREAM_FINISHED, NULL, NULL);
    app_bus_post(app, (bus_actionfunc) app_session_destroy, app);
    return 0;
}