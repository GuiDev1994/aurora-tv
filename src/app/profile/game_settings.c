#include "game_settings.h"

#include <ini.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/path.h"
#include "ini_writer.h"
#include "logging.h"

#define CONF_NAME_GAMES "games.ini"
/** "<host uuid>_<app id>". inih cuts section names at 49 characters. */
#define GAME_KEY_MAX 49

typedef struct game_entry_t {
    char key[GAME_KEY_MAX];
    game_settings_t settings;
} game_entry_t;

static char *games_path;
static game_entry_t *games;
static int games_count;

static void game_key(char *out, const char *host, int app_id) {
    snprintf(out, GAME_KEY_MAX, "%.36s_%d", host, app_id);
}

static game_entry_t *game_find(const char *key) {
    for (int i = 0; i < games_count; i++) {
        if (strcmp(games[i].key, key) == 0) {
            return &games[i];
        }
    }
    return NULL;
}

static game_entry_t *game_add(const char *key) {
    game_entry_t *grown = realloc(games, (games_count + 1) * sizeof(game_entry_t));
    if (grown == NULL) {
        return NULL;
    }
    games = grown;
    game_entry_t *entry = &games[games_count++];
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->key, sizeof(entry->key), "%s", key);
    return entry;
}

static int games_parse(void *userdata, const char *section, const char *name, const char *value) {
    (void) userdata;
    if (section == NULL || section[0] == '\0' || name == NULL || value == NULL) {
        return 1;
    }
    game_entry_t *entry = game_find(section);
    if (entry == NULL && (entry = game_add(section)) == NULL) {
        return 0;
    }
    int number = atoi(value);
    if (number < 0) {
        number = 0;
    }
    if (strcmp(name, "width") == 0) {
        entry->settings.width = number;
    } else if (strcmp(name, "height") == 0) {
        entry->settings.height = number;
    } else if (strcmp(name, "fps") == 0) {
        entry->settings.fps_x100 = game_settings_parse_fps(value);
    } else if (strcmp(name, "bitrate") == 0) {
        entry->settings.bitrate = number > SETTINGS_BITRATE_MAX_KBPS ? SETTINGS_BITRATE_MAX_KBPS : number;
    } else if (strcmp(name, "codec") == 0) {
        entry->settings.codec = strcmp(value, "hevc") == 0 ? GAME_CODEC_HEVC
                                : strcmp(value, "av1") == 0 ? GAME_CODEC_AV1 : GAME_CODEC_DEFAULT;
    }
    return 1;
}

static bool games_save(void) {
    if (games_path == NULL) {
        return false;
    }
    FILE *fp = fopen(games_path, "w");
    if (fp == NULL) {
        commons_log_warn("Settings", "Can't write %s", games_path);
        return false;
    }
    for (int i = 0; i < games_count; i++) {
        const game_settings_t *s = &games[i].settings;
        ini_write_section(fp, games[i].key);
        if (s->width > 0 && s->height > 0) {
            ini_write_int(fp, "width", s->width);
            ini_write_int(fp, "height", s->height);
        }
        if (s->fps_x100 > 0) {
            char fps[16];
            game_settings_format_fps(s->fps_x100, fps, sizeof(fps));
            ini_write_string(fp, "fps", fps);
        }
        if (s->bitrate > 0) {
            ini_write_int(fp, "bitrate", s->bitrate);
        }
        if (s->codec != GAME_CODEC_DEFAULT) {
            ini_write_string(fp, "codec", s->codec == GAME_CODEC_AV1 ? "av1" : "hevc");
        }
    }
    return fclose(fp) == 0;
}

void game_settings_init(const char *conf_dir) {
    game_settings_deinit();
    games_path = path_join(conf_dir, CONF_NAME_GAMES);
    ini_parse(games_path, games_parse, NULL);
}

void game_settings_deinit(void) {
    free(games_path);
    games_path = NULL;
    free(games);
    games = NULL;
    games_count = 0;
}

game_settings_t game_settings_get(const char *host, int app_id) {
    char key[GAME_KEY_MAX];
    game_key(key, host, app_id);
    const game_entry_t *entry = game_find(key);
    return entry != NULL ? entry->settings : (game_settings_t) {0};
}

bool game_settings_set(const char *host, int app_id, const game_settings_t *settings) {
    char key[GAME_KEY_MAX];
    game_key(key, host, app_id);
    game_entry_t *entry = game_find(key);
    if (game_settings_is_default(settings)) {
        if (entry == NULL) {
            return true;
        }
        *entry = games[--games_count];
        return games_save();
    }
    if (entry == NULL && (entry = game_add(key)) == NULL) {
        return false;
    }
    entry->settings = *settings;
    return games_save();
}

bool game_settings_is_default(const game_settings_t *settings) {
    return (settings->width <= 0 || settings->height <= 0) && settings->fps_x100 <= 0 && settings->bitrate <= 0 &&
           settings->codec == GAME_CODEC_DEFAULT;
}

void game_settings_apply(const game_settings_t *settings, app_settings_t *config) {
    if (settings->width > 0 && settings->height > 0) {
        config->stream.width = settings->width;
        config->stream.height = settings->height;
    }
    if (settings->fps_x100 > 0) {
        /* Rounded as the hosts do, or they ignore the exact rate. */
        config->stream.fps = (settings->fps_x100 + 50) / 100;
        config->client_refresh_rate_x100 = settings->fps_x100 % 100 != 0 ? settings->fps_x100 : 0;
        config->exact_frame_rate = true;
    }
    if (settings->bitrate > 0) {
        config->stream.bitrate = settings->bitrate;
    }
    if (settings->codec != GAME_CODEC_DEFAULT) {
        config->av1 = settings->codec == GAME_CODEC_AV1;
        config->hevc = settings->codec == GAME_CODEC_HEVC;
    }
}

int game_settings_parse_fps(const char *text) {
    char *end;
    const double fps = strtod(text, &end);
    if (end == text || !(fps > 0)) {
        return 0;
    }
    if (fps * 100 >= GAME_FPS_MAX_X100) {
        return GAME_FPS_MAX_X100;
    }
    const int x100 = (int) (fps * 100 + 0.5);
    return x100 < GAME_FPS_MIN_X100 ? GAME_FPS_MIN_X100 : x100;
}

void game_settings_format_fps(int fps_x100, char *out, size_t len) {
    if (fps_x100 % 100 == 0) {
        snprintf(out, len, "%d", fps_x100 / 100);
    } else {
        snprintf(out, len, "%d.%02d", fps_x100 / 100, fps_x100 % 100);
    }
}

void game_settings_summary(const game_settings_t *settings, char *out, size_t len) {
    char parts[4][24];
    int count = 0;
    if (settings->width > 0 && settings->height > 0) {
        snprintf(parts[count++], sizeof(parts[0]), "%d x %d", settings->width, settings->height);
    }
    if (settings->fps_x100 > 0) {
        char fps[16];
        game_settings_format_fps(settings->fps_x100, fps, sizeof(fps));
        snprintf(parts[count++], sizeof(parts[0]), "%s FPS", fps);
    }
    if (settings->bitrate > 0) {
        snprintf(parts[count++], sizeof(parts[0]), "%d Mbps", settings->bitrate / 1000);
    }
    if (settings->codec != GAME_CODEC_DEFAULT) {
        snprintf(parts[count++], sizeof(parts[0]), "%s", settings->codec == GAME_CODEC_AV1 ? "AV1" : "HEVC");
    }
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < count && used < len; i++) {
        used += (size_t) snprintf(out + used, len - used, "%s%s", i > 0 ? " \xC2\xB7 " : "", parts[i]);
    }
}
