#pragma once

#include "app_settings.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum game_codec_t {
    GAME_CODEC_DEFAULT = 0,
    GAME_CODEC_HEVC = 1,
    GAME_CODEC_AV1 = 2,
    GAME_CODEC_COUNT,
} game_codec_t;

/** What one game streams with. A field left at 0 follows the general settings. */
typedef struct game_settings_t {
    int width, height;
    /** Frames per second * 100. */
    int fps_x100;
    /** kbps */
    int bitrate;
    int codec;
} game_settings_t;

/** Reads games.ini from the config dir. */
void game_settings_init(const char *conf_dir);

void game_settings_deinit(void);

/** All zeros for a game without settings of its own. */
game_settings_t game_settings_get(const char *host, int app_id);

/** Keeps them and writes games.ini. All zeros removes the game from it. */
bool game_settings_set(const char *host, int app_id, const game_settings_t *settings);

bool game_settings_is_default(const game_settings_t *settings);

/** Puts what the game sets over the general settings; `config` must be the stream's own copy. */
void game_settings_apply(const game_settings_t *settings, app_settings_t *config);

#define GAME_FPS_MIN_X100 1000
#define GAME_FPS_MAX_X100 24000

/** "119.89" or "120" to fps_x100, kept within the limits; 0 when it is not a number. */
int game_settings_parse_fps(const char *text);

/** "119.89" or "120". */
void game_settings_format_fps(int fps_x100, char *out, size_t len);

/** "3584 x 2016 · 120 FPS · 240 Mbps · HEVC", with only what the game sets. */
void game_settings_summary(const game_settings_t *settings, char *out, size_t len);
