#include "app_session.h"
#include "app.h"
#include "stream/session.h"
#include "profile/profile_manager.h"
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
    app->session = session_create(app, app_configuration, node->server, gs_app, force_relaunch);
    return 0;
}

void app_session_destroy(app_t *app) {
    if (app->session == NULL) {
        return;
    }
    session_destroy(app->session);
    app->session = NULL;
}