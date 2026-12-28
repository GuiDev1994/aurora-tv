#pragma once

#include "uuidstr.h"

typedef struct app_t app_t;

/** Resolution, frame rate, bitrate and codec of one game. Kept when the dialog closes. */
void game_settings_dialog_open(app_t *app, const uuidstr_t *host, int app_id, const char *name);
