#pragma once

#include <stdbool.h>

#include "backend/types.h"

#include "libgamestream/client.h"
#include "uuidstr.h"
#include "sockaddr.h"
#include "hostport.h"

typedef struct app_t app_t;
typedef struct pcmanager_t pcmanager_t;
typedef struct worker_context_t worker_context_t;
typedef struct executor_t executor_t;

typedef void (*pcmanager_callback_t)(int result, const char *error, const uuidstr_t *uuid, void *userdata);

typedef void(*pcmanager_listener_fn)(const uuidstr_t *uuid, void *userdata);

typedef struct pcmanager_listener_t {
    pcmanager_listener_fn added;
    pcmanager_listener_fn updated;
    pcmanager_listener_fn removed;
} pcmanager_listener_t;

/**
 * @brief Initialize computer manager context
 * 
 */
pcmanager_t *pcmanager_new(app_t *app, executor_t *executor);

/**
 * @brief Free all allocated memories, such as computer_list.
 * 
 */
void pcmanager_destroy(pcmanager_t *manager);

void pcmanager_auto_discovery_start(pcmanager_t *manager);

void pcmanager_auto_discovery_stop(pcmanager_t *manager);

const pclist_t *pcmanager_servers(pcmanager_t *manager);

const pclist_t *pcmanager_node(pcmanager_t *manager, const uuidstr_t *uuid);

const SERVER_STATE *pcmanager_state(pcmanager_t *manager, const uuidstr_t *uuid);

bool pcmanager_node_is_app_favorite(const pclist_t *node, int appid);

bool pcmanager_node_is_app_hidden(const pclist_t *node, int appid);

int pcmanager_node_current_app(const pclist_t *node);

int pcmanager_server_current_app(pcmanager_t *manager, const uuidstr_t *uuid);

void pcmanager_favorite_app(pcmanager_t *manager, const uuidstr_t *uuid, int appid, bool favorite);

void pcmanager_set_app_hidden(pcmanager_t *manager, const uuidstr_t *uuid, int appid, bool hidden);

bool pcmanager_select(pcmanager_t *manager, const uuidstr_t *uuid);

bool pcmanager_forget(pcmanager_t *manager, const uuidstr_t *uuid);

/**
 * Whether a host is allowed to be removed from the known hosts list. This is the case when the host can't be
 * reached, or when another known host has taken over its identity (same address and port, or same MAC). The
 * latter happens when the host software is reinstalled, as that assigns the server a brand new UUID.
 * @param manager
 * @param uuid
 * @return true if the host can be forgotten
 */
bool pcmanager_can_forget(pcmanager_t *manager, const uuidstr_t *uuid);

bool pcmanager_set_wake_settings(pcmanager_t *manager, const uuidstr_t *uuid, int wake_method, const char *wake_url);

/* Record the successfully started session's HDR configuration for the given host.
 * Persists to hosts.ini immediately so it survives app restart. Used by session_worker
 * after gs_start_app succeeds to track last-known HDR state for future resume decisions. */
void pcmanager_set_last_session(pcmanager_t *manager, const uuidstr_t *uuid, int app_id, int video_formats, bool hdr);

void pcmanager_register_listener(pcmanager_t *manager, const pcmanager_listener_t *listener, void *userdata);

void pcmanager_unregister_listener(pcmanager_t *manager, const pcmanager_listener_t *listener);

/* ------------------------------------------------------------------------------ */
/*                               Async functions                                  */
/* ------------------------------------------------------------------------------ */

/**
 * Add a host by its IP address
 * @param manager
 * @param address
 * @param callback
 * @param userdata
 * @return
 */
bool pcmanager_manual_add(pcmanager_t *manager, hostport_t *host, pcmanager_callback_t callback, void *userdata);

/**
 * @brief Generates a PIN code, and start pairing process.
 * Generated PIN code will be written into `pin` pointer.
 * 
 * @param p 
 * @param pin 
 */
bool pcmanager_pair(pcmanager_t *manager, const uuidstr_t *uuid, char *pin, pcmanager_callback_t callback,
                    void *userdata);

/**
 * Quit application running on host
 * @param manager
 * @param uuid
 * @param callback
 * @param userdata
 * @return
 */
bool pcmanager_quitapp(pcmanager_t *manager, const uuidstr_t *uuid, pcmanager_callback_t callback, void *userdata);

/**
 * Quit the application running on the host and make sure it closed: asks the host afterwards, and tries once
 * more if it is still there. Takes seconds, so never on the main thread.
 * @return GS_OK once the host has closed it
 */
int pcmanager_quit_host_app(GS_CLIENT client, PSERVER_DATA server);

/**
 * Time a download from a host that offers Rubylight's bandwidth test (bandwidthProbeVersion)
 * @param probe filled before the callback runs; must stay valid until then
 * @return false when the host does not offer it
 */
bool pcmanager_probe_bandwidth(pcmanager_t *manager, const uuidstr_t *uuid, GS_BANDWIDTH_PROBE *probe,
                               pcmanager_callback_t callback, void *userdata);

typedef struct {
    GS_POWER_KIND kind;
    /** Restart or shut down; false only reads GET /power. */
    bool act;
    /** The read that fetched the token, or after an accepted action the read that found its refusal. */
    GS_HOST_POWER power;
    GS_NATIVE_STATUS status;
    /** The host accepted the restart or shutdown (202). */
    bool accepted;
} pcmanager_host_power_t;

/**
 * Read whether a Rubylight host (nativeApiVersion) can restart or shut down now, or ask it to with a
 * fresh token. After the host accepts, a refusal from Windows fails the request with last_refusal set.
 * @param out kind and act set by the caller, filled before the callback runs; must stay valid until then.
 *            Free out->power with gs_host_power_clear.
 * @return false when the host has no native API
 */
bool pcmanager_host_power(pcmanager_t *manager, const uuidstr_t *uuid, pcmanager_host_power_t *out,
                          pcmanager_callback_t callback, void *userdata);

/**
 * Fetch host information
 * @param manager
 * @param uuid
 * @param callback
 * @param userdata
 */
void pcmanager_request_update(pcmanager_t *manager, const uuidstr_t *uuid, pcmanager_callback_t callback,
                              void *userdata);

/**
 * Send Wake-on-LAN packet, and request host info update
 * @param manager
 * @param uuid
 * @param callback
 * @param userdata
 * @return
 */
bool pcmanager_send_wol(pcmanager_t *manager, const uuidstr_t *uuid, pcmanager_callback_t callback,
                        void *userdata);

/* ------------------------------------------------------------------------------ */
/*                             IO-thread functions                                */
/* ------------------------------------------------------------------------------ */

/**
 *
 * @param manager pcmanager instance
 * @param ip
 * @param force If false, update will be omitted if the server is already online
 * @param callback
 * @param userdata
 * @return
 */
int pcmanager_update_by_host(worker_context_t *context, const char *ip, uint16_t port, bool force);

