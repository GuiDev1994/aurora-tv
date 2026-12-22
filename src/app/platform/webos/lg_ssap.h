#pragma once

#include <stdbool.h>

/**
 * The TV's own control API (SSAP, the one LG's remote app and Home Assistant use), reached on
 * localhost. It lets an app without root read and change picture settings: the first connection
 * makes the TV ask once whether to allow it, and the client key it then hands out is kept in the
 * config dir so it never asks again.
 *
 * Blocking calls, for a worker thread only.
 */
typedef struct lg_ssap_t lg_ssap_t;

typedef enum lg_ssap_result_t {
    LG_SSAP_OK,
    /** Nothing listening on 3001/3000, or the TLS / WebSocket handshake failed. */
    LG_SSAP_NO_SERVICE,
    /** The user said no to the TV's prompt, or the TV refused the client. */
    LG_SSAP_DENIED,
    /** The prompt was never answered. */
    LG_SSAP_TIMEOUT,
} lg_ssap_result_t;

/** Called once on the worker thread while the TV shows its prompt, so the UI can say so. */
typedef void (*lg_ssap_prompt_cb)(void *userdata);

/**
 * Connects and registers. key_path holds the client key between runs (read, and written when the
 * TV gives a new one). prompt_timeout_ms is how long to wait for the user at the TV's prompt.
 */
lg_ssap_result_t lg_ssap_open(lg_ssap_t **out, const char *key_path, int prompt_timeout_ms,
                              lg_ssap_prompt_cb on_prompt, void *userdata);

void lg_ssap_close(lg_ssap_t *ssap);

/** settings/getSystemSettings for one key; a newly allocated string, or NULL. */
char *lg_ssap_get_setting(lg_ssap_t *ssap, const char *category, const char *key);

/**
 * Sets a category's settings, settings_json being the inner object ("{\"brightness\":\"50\"}").
 * Tries settings/setSystemSettings first and falls back to having the TV run
 * com.webos.settingsservice/setSystemSettings itself (an alert that runs it when closed, as
 * bscpylgtv does), which is what makes picture keys writable on current firmware.
 */
bool lg_ssap_set_settings(lg_ssap_t *ssap, const char *category, const char *settings_json);
