#include "worker.h"
#include "app.h"
#include "errors.h"
#include "logging.h"
#include "../pclist.h"
#include "../priv.h"

#include "wol.h"

#include <errno.h>
#include <stdlib.h>
#include <SDL.h>

/* A single broadcast can get lost, on Wi-Fi above all. */
#define WOL_PACKET_COUNT 3
#define WOL_PACKET_INTERVAL_MS 300

/**
 * Only sends the wake request. The launcher polls the host meanwhile (wake_retry_tick), so this
 * must not wait for it: it used to probe for up to 15 s, and nothing showed on screen until then.
 */
int worker_wol(worker_context_t *context) {
    const pclist_t *node = pcmanager_node(context->manager, &context->uuid);
    if (node == NULL) {
        return ENOENT;
    }
    const SERVER_DATA *server = node->server;
    if (server->wake_method == WAKE_METHOD_HTTP && server->wake_url && server->wake_url[0]) {
        char *url = strdup(server->wake_url);
        GS_CLIENT gs = app_gs_client_new(context->app);
        /* Not repeated, as the URL may toggle something. Its answer says little about the PC. */
        int ret = gs_http_wake(gs, url);
        commons_log_info("WoL", "HTTP wake returned %d", ret);
        gs_destroy(gs);
        free(url);
        return GS_OK;
    }
    if (server->mac == NULL) {
        return GS_FAILED;
    }
    /* Copied: the launcher's polls can replace the server data between two packets. */
    char *mac = strdup(server->mac);
    int ret = GS_FAILED;
    for (int i = 0; i < WOL_PACKET_COUNT; i++) {
        if (i > 0) {
            SDL_Delay(WOL_PACKET_INTERVAL_MS);
        }
        if (wol_broadcast(mac) == 0) {
            ret = GS_OK;
        }
    }
    free(mac);
    return ret;
}
