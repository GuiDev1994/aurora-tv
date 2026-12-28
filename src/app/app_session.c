#include "app_session.h"
#include "app.h"
#include "stream/session.h"
#include "profile/profile_manager.h"
#include "profile/game_settings.h"
#include "logging.h"

#include <Limelight.h>

int app_session_begin(app_t *app, const uuidstr_t *uuid, const APP_LIST *gs_app) {
    if (app->session != NULL) {
        commons_log_error("App", "Session already exists");
        return -1;
    }
    const pclist_t *node = pcmanager_node(pcmanager, uuid);
    if (node == NULL) {
        commons_log_error("App", "Failed to find node %s", (const char *) uuid);
        return -1;
    }
    profile_manager_apply_to_settings(app_configuration);
    /* A copy for this stream only: what the game sets must not end up in the general settings. */
    app_settings_t config = *app_configuration;
    const game_settings_t game = game_settings_get((const char *) uuid, gs_app->id);
    if (!game_settings_is_default(&game)) {
        char summary[96];
        game_settings_summary(&game, summary, sizeof(summary));
        commons_log_info("App", "Settings of this game: %s", summary);
        game_settings_apply(&game, &config);
    }
    /* Force launch (instead of resume) when HDR configuration changed since the last session,
     * so Sunshine-family hosts renegotiate their virtual display and HDR profile. */
    bool force_relaunch = false;
    if (node->server && !node->server->isGfe && node->last_session_known &&
        node->last_session_app_id == gs_app->id) {
        bool last_10bit = (node->last_session_video_formats & VIDEO_FORMAT_MASK_10BIT) != 0;
        bool now_10bit = (app_configuration->stream.supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) != 0;
        if (last_10bit != now_10bit || node->last_session_hdr != app_configuration->hdr) {
            force_relaunch = true;
            commons_log_info("App", "HDR config changed since last session (10bit: %d→%d, hdr: %d→%d); "
                             "will force launch if same app still running",
                             last_10bit, now_10bit, node->last_session_hdr, app_configuration->hdr);
        }
    }
    app->session = session_create(app, &config, node->server, gs_app, force_relaunch);
    return 0;
}

void app_session_destroy(app_t *app) {
    if (app->session == NULL) {
        return;
    }
    session_destroy(app->session);
    app->session = NULL;
}