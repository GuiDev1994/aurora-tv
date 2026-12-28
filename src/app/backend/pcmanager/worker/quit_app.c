#include "worker.h"
#include "backend/pcmanager/pclist.h"
#include "backend/pcmanager/priv.h"
#include "app.h"
#include "errors.h"
#include "logging.h"

#include <SDL.h>

#define QUIT_ATTEMPTS 2
/** For each request: a host that accepts it and then hangs must not hold the caller. */
#define QUIT_REQUEST_TIMEOUT_SECS 12
/** How long the app may take to close after the host accepted. */
#define QUIT_CHECKS 8
#define QUIT_CHECK_INTERVAL_MS 500

typedef enum {
    APP_CLOSED,
    APP_STILL_RUNNING,
    /** The host did not answer. */
    APP_UNKNOWN,
} app_check_t;

static app_check_t check_closed(GS_CLIENT client, const SERVER_DATA *server, int app_id, int checks);

int pcmanager_quit_host_app(GS_CLIENT client, PSERVER_DATA server) {
    const int app_id = server->currentGame;
    int ret = GS_ERROR;
    gs_set_total_timeout(client, QUIT_REQUEST_TIMEOUT_SECS);
    for (int attempt = 1; attempt <= QUIT_ATTEMPTS; attempt++) {
        ret = gs_quit_app(client, server);
        const app_check_t check = check_closed(client, server, app_id, ret == GS_OK ? QUIT_CHECKS : 1);
        if (check == APP_CLOSED) {
            ret = GS_OK;
            break;
        }
        if (ret == GS_OK) {
            if (check == APP_UNKNOWN) {
                /* It accepted the request; nothing says it failed. */
                break;
            }
            ret = GS_FAILED;
        }
        commons_log_warn("PcManager", "App %d not closed yet (attempt %d of %d, error %d)", app_id, attempt,
                         QUIT_ATTEMPTS, ret);
        if (attempt < QUIT_ATTEMPTS) {
            SDL_Delay(QUIT_CHECK_INTERVAL_MS);
        }
    }
    gs_set_total_timeout(client, 0);
    server->currentGame = ret == GS_OK ? 0 : app_id;
    return ret;
}

int worker_quit_app(worker_context_t *context) {
    /* gs_quit_app writes to the server, and discovery may replace (and free) node->server
     * meanwhile, so work on a copy like worker_pairing does (#86). */
    pcmanager_lock(context->manager);
    pclist_t *node = pclist_find_by_uuid(context->manager, &context->uuid);
    PSERVER_DATA server = node != NULL ? serverdata_clone(node->server) : NULL;
    pcmanager_unlock(context->manager);
    if (server == NULL) {
        return GS_ERROR;
    }
    GS_CLIENT client = app_gs_client_new(context->app);
    int ret = pcmanager_quit_host_app(client, server);
    gs_destroy(client);
    if (ret == GS_OK) {
        SERVER_STATE state = {.code = SERVER_STATE_AVAILABLE};
        pclist_upsert(context->manager, &context->uuid, &state, server);
    } else {
        const char *gs_error = NULL;
        gs_get_error(&gs_error);
        context->error = gs_error != NULL ? strdup(gs_error) : NULL;
        serverdata_free(server);
    }
    return ret;
}

static app_check_t check_closed(GS_CLIENT client, const SERVER_DATA *server, int app_id, int checks) {
    for (int i = 0; i < checks; i++) {
        if (i > 0) {
            SDL_Delay(QUIT_CHECK_INTERVAL_MS);
        }
        int running = 0;
        if (gs_get_current_game(client, server, &running) != GS_OK) {
            return APP_UNKNOWN;
        }
        /* Another app means somebody already started the next one. */
        if (running == 0 || (app_id != 0 && running != app_id)) {
            return APP_CLOSED;
        }
    }
    return APP_STILL_RUNNING;
}
