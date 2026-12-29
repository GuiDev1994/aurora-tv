#include "app_settings.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include <ini.h>

#include "logging.h"
#include "util/ini_ext.h"
#include "util/nullable.h"
#include "util/path.h"
#include "util/i18n.h"

#include "ini_writer.h"

static int find_ch_idx_by_config(int config);

static int find_ch_idx_by_value(const char *value);

static const char *serialize_audio_config(int config);

static int parse_audio_config(const char *value);

static const char *indexed_setting_serialize(const char *const values[], size_t count, int value, int fallback);

static int indexed_setting_parse(const char *value, const char *const values[], size_t count, int fallback);

static int settings_parse(app_settings_t *config, const char *section, const char *name, const char *value);

static void settings_migrate_legacy_ini(const app_settings_t *config);

static void set_string(char **field, const char *value);

static void set_int(int *field, const char *value);

static void set_picture_offset(int *field, const char *value, int limit);

#define SETTINGS_COUNT(values) (sizeof(values) / sizeof((values)[0]))

static const char *const touchpad_mode_values[] = {"mouse", "native"};

void settings_sync_refresh_rate(app_settings_t *config) {
    settings_reconcile_refresh_rate(config);
}

void settings_reconcile_refresh_rate(app_settings_t *config) {
    if (!config || config->exact_frame_rate) {
        return;
    }
#if defined(TARGET_WEBOS)
    /* Native webOS plane is 120Hz. 144 is HDMI VRR only — do not stream it. */
    if (config->stream.fps > 120) {
        config->stream.fps = 120;
    }
    int ntsc = settings_ntsc_refresh_rate_x100_for_fps(config->stream.fps);
    if (ntsc > 0) {
        /* Integer presets: clear auto-NTSC; keep a distinct Custom FPS fractional rate. */
        if (config->client_refresh_rate_x100 == 0 ||
            config->client_refresh_rate_x100 == ntsc) {
            config->client_refresh_rate_x100 = 0;
            return;
        }
        int implied = (config->client_refresh_rate_x100 + 50) / 100;
        if (implied != config->stream.fps) {
            config->client_refresh_rate_x100 = 0;
        }
        return;
    }
#endif
    if (config->client_refresh_rate_x100 > 0) {
        int implied = (config->client_refresh_rate_x100 + 50) / 100;
        if (implied != config->stream.fps) {
            config->client_refresh_rate_x100 = 0;
#if !defined(TARGET_WEBOS)
        } else {
            config->stream.fps = implied;
        }
#else
        }
#endif
    }
}

int settings_ntsc_refresh_rate_x100_for_fps(int nominal_fps)
{
    /* 1000/1001 × nominal_fps, rounded to centihertz (Limelight clientRefreshRateX100). */
    switch (nominal_fps) {
    case 30:
        return 2997;
    case 60:
        return 5994;
    case 120:
        return 11988;
    case 240:
        return 23976;
    default:
        return 0;
    }
}

void settings_apply_ntsc_preset_refresh(app_settings_t *config, int nominal_fps)
{
#if defined(TARGET_WEBOS)
    if (!config) {
        return;
    }
    (void) nominal_fps;
    int ntsc = settings_ntsc_refresh_rate_x100_for_fps(config->stream.fps);
    if (ntsc > 0) {
        /* Preset selection: integer fps (clears Custom). The NTSC 119.88 option is gone:
         * it changed nothing on the C5 (2026-12). */
        config->client_refresh_rate_x100 = 0;
        return;
    }
    settings_reconcile_refresh_rate(config);
#else
    (void) config;
    (void) nominal_fps;
#endif
}


const audio_config_entry_t audio_configs[] = {
        {AUDIO_CONFIGURATION_STEREO,      "stereo", translatable("Stereo")},
        {AUDIO_CONFIGURATION_51_SURROUND, "5.1ch",  translatable("5.1 Surround")},
        {AUDIO_CONFIGURATION_71_SURROUND, "7.1ch",  translatable("7.1 Surround")},
};
const size_t audio_config_len = sizeof(audio_configs) / sizeof(audio_config_entry_t);

void settings_initialize(app_settings_t *config, char *conf_dir) {
    memset(config, 0, sizeof(CONFIGURATION));
    LiInitializeStreamConfiguration(&config->stream);

    config->stream.width = 1280;
    config->stream.height = 720;
    config->stream.fps = 60;
    config->stream.bitrate = settings_optimal_bitrate(NULL, 1280, 720, 60);
    config->stream.packetSize = 1392;
    config->stream.streamingRemotely = STREAM_CFG_AUTO;
    config->stream.audioConfiguration = AUDIO_CONFIGURATION_STEREO;

    config->debug_level = 0;
    set_string(&config->language, "auto");
    set_string(&config->audio_backend, "auto");
    set_string(&config->decoder, "auto");
    config->audio_device = NULL;
    config->sops = true;
    config->wol_keep_retrying = true;
    config->localaudio = false;
    config->fullscreen = true;
    if (!config->fullscreen) {
        config->window_state.w = 1280;
        config->window_state.h = 720;
    }
    // TODO make this automatic
    config->unsupported = true;
    config->quitappafter = false;
    config->autoresume = false;
    config->viewonly = false;
    config->rotate = 0;
    config->absmouse = true;
    config->virtual_mouse = false;
    config->touchpad_mode = TOUCHPAD_MODE_NATIVE;
    config->touchpad_speed = TOUCHPAD_SPEED_DEFAULT;
    config->touchpad_multitouch = true;
    config->touchpad_natural_scroll = true;
    config->hdr = false;
    config->force_10bit = false;
    config->force_full_color_range = false;
    config->report_gamepad_battery = true;
    config->dualsense_audio = true;
    config->hevc = true;
    config->av1 = false;
    config->hevc_sliced_frames = false;
    config->idr_refresh_interval_ms = 0;
    config->render_queue_frames = 0;
    config->show_stats_on_start = false;
    config->stats_style = STATS_STYLE_DETAILED;
    config->stats_position = STATS_POS_TOP_LEFT;
    config->gamepad_type = GAMEPAD_TYPE_AUTO;
    config->show_logs = false;
    config->stick_deadzone = 7;
    config->client_refresh_rate_x100 = 0;
    config->auto_adjust_bitrate = false;
    config->abr_mode = 0;
    config->game_mode = true;
    config->launcher_grid_rows = LAUNCHER_GRID_ROWS_DEFAULT;
    config->keyboard_layout = KEYBOARD_LAYOUT_US;
    config->controller_layout = CONTROLLER_LAYOUT_AUTO;
    config->picture_brightness = 0;
    config->picture_contrast = 0;
    config->picture_saturation = 0;
    config->picture_temperature = 0;
    config->picture_method = PICTURE_METHOD_AUTO;
    config->custom_shortcuts_count = 0;
#if defined(TARGET_WEBOS)
    /* Home/Win need KEYS_HOME; default capture on so Meta reaches the host too. */
    config->syskey_capture = true;
    config->home_key_to_host = false;
    config->block_tv_app_keys = false;
    config->frame_diag = false;
    config->exact_frame_rate = false;
    /* Auto pairs audio with the video module (SMP/NDL). */
    set_string(&config->audio_backend, "auto");
    settings_apply_ntsc_preset_refresh(config, config->stream.fps);
#endif

    config->conf_dir = conf_dir;
    config->ini_path = path_join(conf_dir, CONF_NAME_SETTINGS);
    config->condb_path = path_join(conf_dir, "gamecontrollerdb.txt");
    config->key_dir = path_join(conf_dir, "key");
}

void settings_restore_defaults(app_settings_t *config) {
    char *conf_dir = config->conf_dir;
    /* settings_initialize memset()s the struct; conf_dir is a parameter so it
     * survives. Pairing keys live under key_dir on disk and are not wiped. */
    settings_initialize(config, conf_dir);
    settings_save(config);
}

bool settings_read(app_settings_t *config) {
    settings_migrate_legacy_ini(config);
    int ret = ini_parse(config->ini_path, (ini_handler) settings_parse, config);
    if (ret == 0) {
        settings_reconcile_refresh_rate(config);
    }
    if (config->audio_backend == NULL || config->audio_backend[0] == '\0') {
        set_string(&config->audio_backend, "auto");
    }
    return ret == 0;
}

bool settings_save(app_settings_t *config) {
    if (config->ini_path == NULL) {
        return false;
    }
    settings_reconcile_refresh_rate(config);
    FILE *fp = fopen(config->ini_path, "w");
    if (!fp) {
        return false;
    }
    ini_write_string(fp, "language", config->language);
    ini_write_bool(fp, "fullscreen", config->fullscreen);
    ini_write_int(fp, "debug_level", config->debug_level);
    ini_write_int(fp, "launcher_grid_rows", config->launcher_grid_rows);
    ini_write_int(fp, "keyboard_layout", config->keyboard_layout);
    ini_write_int(fp, "controller_layout", config->controller_layout);
    ini_write_int(fp, "gamepad_type", config->gamepad_type);
    ini_write_int(fp, "picture_brightness", config->picture_brightness);
    ini_write_int(fp, "picture_contrast", config->picture_contrast);
    ini_write_int(fp, "picture_saturation", config->picture_saturation);
    ini_write_int(fp, "picture_temperature", config->picture_temperature);
    ini_write_int(fp, "picture_method", config->picture_method);

    ini_write_section(fp, "streaming");
    ini_write_int(fp, "width", config->stream.width);
    ini_write_int(fp, "height", config->stream.height);
    ini_write_int(fp, "net_fps", config->stream.fps);
    ini_write_int(fp, "bitrate", config->stream.bitrate);
    ini_write_int(fp, "packetsize", config->stream.packetSize);
    ini_write_int(fp, "rotate", config->rotate);
    ini_write_bool(fp, "auto_adjust_bitrate", config->auto_adjust_bitrate);
    ini_write_int(fp, "abr_mode", config->abr_mode);

    ini_write_section(fp, "host");
    ini_write_bool(fp, "sops", config->sops);
    ini_write_bool(fp, "wol_keep_retrying", config->wol_keep_retrying);
    ini_write_bool(fp, "localaudio", config->localaudio);
    ini_write_bool(fp, "quitappafter", config->quitappafter);
    ini_write_bool(fp, "autoresume", config->autoresume);
    ini_write_bool(fp, "viewonly", config->viewonly);

    ini_write_section(fp, "input");
    ini_write_bool(fp, "absmouse", config->absmouse);
    ini_write_bool(fp, "virtual_mouse", config->virtual_mouse);
    ini_write_string(fp, "touchpad_mode",
                     indexed_setting_serialize(touchpad_mode_values,
                                               SETTINGS_COUNT(touchpad_mode_values),
                                               config->touchpad_mode, TOUCHPAD_MODE_NATIVE));
    ini_write_int(fp, "touchpad_speed", config->touchpad_speed);
    ini_write_bool(fp, "touchpad_multitouch", config->touchpad_multitouch);
    ini_write_bool(fp, "touchpad_natural_scroll", config->touchpad_natural_scroll);
#if FEATURE_INPUT_EVMOUSE
    ini_write_bool(fp, "hardware_mouse", config->hardware_mouse);
#endif
    ini_write_bool(fp, "swap_abxy", config->swap_abxy);
    ini_write_int(fp, "stick_deadzone", config->stick_deadzone);
    ini_write_bool(fp, "syskey_capture", config->syskey_capture);
    ini_write_bool(fp, "home_key_to_host", config->home_key_to_host);
    ini_write_bool(fp, "block_tv_app_keys", config->block_tv_app_keys);
    ini_write_bool(fp, "report_gamepad_battery", config->report_gamepad_battery);
    ini_write_bool(fp, "dualsense_audio", config->dualsense_audio);

    ini_write_section(fp, "video");
    ini_write_string(fp, "decoder", config->decoder);
    ini_write_bool(fp, "hdr", config->hdr);
    ini_write_bool(fp, "force_10bit", config->force_10bit);
    ini_write_bool(fp, "force_full_color_range", config->force_full_color_range);
    ini_write_bool(fp, "hevc", config->hevc);
    ini_write_bool(fp, "av1", config->av1);
    ini_write_bool(fp, "hevc_sliced_frames", config->hevc_sliced_frames);
    ini_write_int(fp, "idr_refresh_interval_ms", config->idr_refresh_interval_ms);
    ini_write_int(fp, "render_queue_frames", config->render_queue_frames);
    ini_write_bool(fp, "show_stats_on_start", config->show_stats_on_start);
    ini_write_int(fp, "stats_style", config->stats_style);
    ini_write_int(fp, "stats_position", config->stats_position);
    ini_write_bool(fp, "show_logs", config->show_logs);
    ini_write_int(fp, "client_refresh_rate_x100", config->client_refresh_rate_x100);
    ini_write_bool(fp, "game_mode", config->game_mode);

    ini_write_section(fp, "audio");
    ini_write_string(fp, "audio_module", config->audio_backend);
    ini_write_bool(fp, "frame_diag", config->frame_diag);
    if (config->audio_device && config->audio_device[0]) {
        ini_write_string(fp, "device", config->audio_device);
    }
    ini_write_string(fp, "surround", serialize_audio_config(config->stream.audioConfiguration));

    if (config->gamepad_types_count > 0) {
        ini_write_section(fp, "gamepad_types");
        for (int i = 0; i < config->gamepad_types_count; i++) {
            ini_write_int(fp, config->gamepad_types[i].id, config->gamepad_types[i].type);
        }
    }

    if (config->custom_shortcuts_count > 0) {
        ini_write_section(fp, "shortcuts");
        for (int i = 0; i < config->custom_shortcuts_count; i++) {
            char key[16], value[SHORTCUT_NAME_MAX + 64];
            snprintf(key, sizeof(key), "shortcut%d", i);
            shortcut_format(&config->custom_shortcuts[i], value, sizeof(value));
            ini_write_string(fp, key, value);
        }
    }

    if (!config->fullscreen) {
        ini_write_section(fp, "window");
        ini_write_int(fp, "x", config->window_state.x);
        ini_write_int(fp, "y", config->window_state.y);
        ini_write_int(fp, "width", config->window_state.w);
        ini_write_int(fp, "height", config->window_state.h);
    }

    return fclose(fp) == 0;
}

int settings_gamepad_type(const app_settings_t *config, const char *id) {
    for (int i = 0; i < config->gamepad_types_count; i++) {
        if (strcmp(config->gamepad_types[i].id, id) == 0) {
            return config->gamepad_types[i].type;
        }
    }
    return config->gamepad_type;
}

void settings_set_gamepad_type(app_settings_t *config, const char *id, int type) {
    if (type < 0 || type >= GAMEPAD_TYPE_COUNT) {
        type = GAMEPAD_TYPE_AUTO;
    }
    if (id == NULL) {
        config->gamepad_type = type;
        config->gamepad_types_count = 0;
        return;
    }
    if (id[0] == '\0' || strlen(id) >= GAMEPAD_ID_MAX) {
        return;
    }
    for (int i = 0; i < config->gamepad_types_count; i++) {
        if (strcmp(config->gamepad_types[i].id, id) == 0) {
            config->gamepad_types[i].type = type;
            return;
        }
    }
    if (config->gamepad_types_count == GAMEPAD_TYPES_MAX) {
        memmove(&config->gamepad_types[0], &config->gamepad_types[1],
                (GAMEPAD_TYPES_MAX - 1) * sizeof(config->gamepad_types[0]));
        config->gamepad_types_count--;
    }
    gamepad_type_entry_t *entry = &config->gamepad_types[config->gamepad_types_count++];
    snprintf(entry->id, sizeof(entry->id), "%s", id);
    entry->type = type;
}

void settings_clear(app_settings_t *config) {
    free_nullable(config->decoder);
    free_nullable(config->audio_backend);
    free_nullable(config->audio_device);
    free_nullable(config->language);
    free_nullable(config->ini_path);
    free_nullable(config->condb_path);
    free_nullable(config->key_dir);
}

#define BITRATE_300_MBPS 300000

int settings_optimal_bitrate(const SS4S_VideoCapabilities *capabilities, int w, int h, int fps) {
    (void) capabilities;
    (void) w;
    (void) h;
    (void) fps;
    return BITRATE_300_MBPS;
}

int settings_bitrate_for_link(double link_mbps) {
    double kbps = link_mbps * 800.0;
    if (!(kbps >= SETTINGS_BITRATE_MIN_KBPS)) {
        return SETTINGS_BITRATE_MIN_KBPS;
    }
    if (kbps >= SETTINGS_BITRATE_MAX_KBPS) {
        return SETTINGS_BITRATE_MAX_KBPS;
    }
    return (int) kbps / 1000 * 1000;
}


bool audio_config_valid(int config) {
    return find_ch_idx_by_config(config) >= 0;
}

const char *serialize_audio_config(int config) {
    return audio_configs[find_ch_idx_by_config(config)].value;
}

int parse_audio_config(const char *value) {
    int index = value ? find_ch_idx_by_value(value) : -1;
    if (index < 0) {
        index = 0;
    }
    return audio_configs[index].configuration;
}

int find_ch_idx_by_config(int config) {
    for (int i = 0; i < audio_config_len; i++) {
        if (audio_configs[i].configuration == config) {
            return i;
        }
    }
    return -1;
}

int find_ch_idx_by_value(const char *value) {
    for (int i = 0; i < audio_config_len; i++) {
        if (strcmp(audio_configs[i].value, value) == 0) {
            return i;
        }
    }
    return -1;
}

static const char *indexed_setting_serialize(const char *const values[], size_t count,
                                             int value, int fallback) {
    if ((unsigned int) value >= count) {
        value = fallback;
    }
    return values[value];
}

static int indexed_setting_parse(const char *value, const char *const values[],
                                 size_t count, int fallback) {
    if (value != NULL) {
        for (size_t i = 0; i < count; ++i) {
            if (strcmp(value, values[i]) == 0) {
                return (int) i;
            }
        }
    }
    return fallback;
}

static int settings_parse(app_settings_t *config, const char *section, const char *name, const char *value) {
    if (INI_FULL_MATCH("streaming", "width")) {
        set_int(&config->stream.width, value);
    } else if (INI_FULL_MATCH("streaming", "height")) {
        set_int(&config->stream.height, value);
    } else if (INI_FULL_MATCH("streaming", "net_fps")) {
        set_int(&config->stream.fps, value);
    } else if (INI_FULL_MATCH("streaming", "bitrate")) {
        set_int(&config->stream.bitrate, value);
    } else if (INI_FULL_MATCH("streaming", "packetsize")) {
        set_int(&config->stream.packetSize, value);
    } else if (INI_FULL_MATCH("streaming", "rotate")) {
        set_int(&config->rotate, value);
    } else if (INI_FULL_MATCH("streaming", "auto_adjust_bitrate")) {
        config->auto_adjust_bitrate = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("streaming", "abr_mode")) {
        set_int(&config->abr_mode, value);
        if (config->abr_mode < 0 || config->abr_mode > 2) {
            config->abr_mode = 0;
        }
    } else if (INI_FULL_MATCH("video", "idr_refresh_interval_ms")) {
        set_int(&config->idr_refresh_interval_ms, value);
        if (config->idr_refresh_interval_ms < 0) {
            config->idr_refresh_interval_ms = 0;
        } else if (config->idr_refresh_interval_ms > 0 && config->idr_refresh_interval_ms < 500) {
            config->idr_refresh_interval_ms = 500;
        } else if (config->idr_refresh_interval_ms > 60000) {
            config->idr_refresh_interval_ms = 60000;
        } else if (config->idr_refresh_interval_ms > 0) {
            config->idr_refresh_interval_ms = ((config->idr_refresh_interval_ms + 250) / 500) * 500;
            if (config->idr_refresh_interval_ms < 500) {
                config->idr_refresh_interval_ms = 500;
            }
        }
    } else if (INI_FULL_MATCH("video", "idr_refresh_interval_sec")) {
        /* Legacy seconds key → milliseconds */
        int sec = 0;
        set_int(&sec, value);
        if (sec < 0) {
            config->idr_refresh_interval_ms = 0;
        } else if (sec == 0) {
            config->idr_refresh_interval_ms = 0;
        } else {
            if (sec > 60) {
                sec = 60;
            }
            config->idr_refresh_interval_ms = sec * 1000;
        }
    } else if (INI_NAME_MATCH("hevc")) {
        config->hevc = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "av1") || INI_NAME_MATCH("av1")) {
        config->av1 = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "hevc_sliced_frames") || INI_NAME_MATCH("hevc_sliced_frames")) {
        config->hevc_sliced_frames = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "video_simple_sdp")) {
        /* Legacy: ignored; RFI always on for HEVC; slices gated by hevc_sliced_frames. */
    } else if (INI_FULL_MATCH("video", "presentation_offset_ms")) {
        /* Legacy: ignored; tight sync uses a fixed presentation offset in the decoder. */
    } else if (INI_NAME_MATCH("show_stats_on_start")) {
        config->show_stats_on_start = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("show_stats_compact")) {
        /* Before stats_style: the compact bar was a checkbox. stats_style, written after it, wins. */
        config->stats_style = INI_IS_TRUE(value) ? STATS_STYLE_COMPACT : STATS_STYLE_DETAILED;
    } else if (INI_NAME_MATCH("stats_style")) {
        int style = (int) strtol(value, NULL, 10);
        config->stats_style = style >= 0 && style < STATS_STYLE_COUNT ? style : STATS_STYLE_DETAILED;
    } else if (INI_NAME_MATCH("stats_position")) {
        int pos = (int) strtol(value, NULL, 10);
        config->stats_position = pos >= 0 && pos < STATS_POS_COUNT ? pos : STATS_POS_TOP_LEFT;
    } else if (INI_NAME_MATCH("show_logs")) {
        config->show_logs = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("hdr")) {
        config->hdr = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("force_10bit")) {
        config->force_10bit = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "client_refresh_rate_x100")) {
        set_int(&config->client_refresh_rate_x100, value);
        if (config->client_refresh_rate_x100 < 0) {
            config->client_refresh_rate_x100 = 0;
        } else if (config->client_refresh_rate_x100 > 24000) {
            config->client_refresh_rate_x100 = 24000;
        }
    } else if (INI_NAME_MATCH("game_mode")) {
        config->game_mode = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "stream_pacing") ||
               INI_FULL_MATCH("video", "pause_at_decode_time") ||
               INI_FULL_MATCH("video", "smooth_presentation") ||
               INI_FULL_MATCH("video", "smooth_frame_pacing") ||
               INI_FULL_MATCH("video", "soft_recovery") ||
               INI_FULL_MATCH("video", "experimental_frame_pacer") ||
               INI_FULL_MATCH("video", "vsync_pacing") ||
               INI_NAME_MATCH("stream_hud") ||
               INI_NAME_MATCH("high_priority_stream") ||
               /* Audio-cut experiments that did not stop the C5 cuts (2026-12). */
               INI_FULL_MATCH("audio", "audio_lead_ms") ||
               INI_FULL_MATCH("audio", "audio_sequential_pts") ||
               INI_FULL_MATCH("audio", "continuous_audio") ||
               INI_FULL_MATCH("audio", "audio_pts_zero") ||
               INI_FULL_MATCH("audio", "video_pts_zero") ||
               INI_FULL_MATCH("video", "use_ntsc_refresh") ||
               INI_FULL_MATCH("audio", "opus_10ms")) {
        /* Legacy keys ignored (removed from settings). */
    } else if (INI_FULL_MATCH("video", "force_full_color_range")) {
        config->force_full_color_range = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "cadence_pacing")) {
        /* Retired: C5 NDL HEVC ignores future PTS, so host-clock pacing changed nothing. */
    } else if (INI_FULL_MATCH("video", "frame_drop_threshold")) {
        /* Retired (#101): the C5 render queue never reaches the threshold, 4K120 delay unchanged. */
    } else if (INI_FULL_MATCH("video", "render_queue_frames")) {
        /* Retired V-Sync queue: keep 0 so old ini files cannot re-enable it. */
        config->render_queue_frames = 0;
    } else if (INI_FULL_MATCH("audio", "surround_pcm") || INI_FULL_MATCH("audio", "surround_51_mode")) {
        /* Retired client-PCM 5.1 (wrong speakers on LG bars, v1.2.x bool and the later mode). */
    } else if (INI_FULL_MATCH("audio", "surround_51_reencode") || INI_FULL_MATCH("audio", "dolby_audio") ||
               INI_FULL_MATCH("video", "dolby_vision_test")) {
        /* Retired experiments (2026-12): the re-encode did not stop the 5.1 cuts, and the Dolby ones
         * added delay and a black screen. */
    } else if (INI_FULL_MATCH("audio", "frame_diag")) {
        config->frame_diag = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("surround")) {
        config->stream.audioConfiguration = parse_audio_config(value);
    } else if (INI_NAME_MATCH("sops")) {
        config->sops = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("wol_keep_retrying")) {
        config->wol_keep_retrying = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("localaudio")) {
        config->localaudio = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("quitappafter")) {
        config->quitappafter = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("autoresume")) {
        config->autoresume = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("viewonly")) {
        config->viewonly = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("absmouse")) {
        config->absmouse = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("virtual_mouse")) {
        config->virtual_mouse = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("touchpad_mode")) {
        config->touchpad_mode = indexed_setting_parse(
                value, touchpad_mode_values, SETTINGS_COUNT(touchpad_mode_values),
                TOUCHPAD_MODE_NATIVE);
    } else if (INI_NAME_MATCH("touchpad_speed")) {
        set_int(&config->touchpad_speed, value);
        if (config->touchpad_speed < TOUCHPAD_SPEED_MIN) {
            config->touchpad_speed = TOUCHPAD_SPEED_MIN;
        } else if (config->touchpad_speed > TOUCHPAD_SPEED_MAX) {
            config->touchpad_speed = TOUCHPAD_SPEED_MAX;
        }
    } else if (INI_NAME_MATCH("touchpad_multitouch")) {
        config->touchpad_multitouch = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("touchpad_natural_scroll")) {
        config->touchpad_natural_scroll = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("hardware_mouse")) {
#if FEATURE_INPUT_EVMOUSE
        config->hardware_mouse = INI_IS_TRUE(value);
#endif
    } else if (INI_NAME_MATCH("stick_deadzone")) {
        set_int(&config->stick_deadzone, value);
        if (config->stick_deadzone < 0) {
            config->stick_deadzone = 0;
        } else if (config->stick_deadzone > 100) {
            config->stick_deadzone = 100;
        }
    } else if (INI_NAME_MATCH("swap_abxy")) {
        config->swap_abxy = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("dualsense_audio")) {
        config->dualsense_audio = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("report_gamepad_battery")) {
        config->report_gamepad_battery = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("syskey_capture")) {
        config->syskey_capture = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("home_key_to_host")) {
        config->home_key_to_host = INI_IS_TRUE(value);
    } else if (INI_NAME_MATCH("block_tv_app_keys")) {
        config->block_tv_app_keys = INI_IS_TRUE(value);
    } else if (INI_FULL_MATCH("video", "decoder")) {
        set_string(&config->decoder, value);
    } else if (INI_FULL_MATCH("audio", "backend")) {
#if defined(TARGET_WEBOS)
        /* Legacy key: older builds forced Pulse (silent LFE), so it never reflects a user
         * choice. Pair audio with video again; explicit choices live in audio_module. */
        if (strcmp(value, "pulse") == 0) {
            value = "auto";
        }
#endif
        set_string(&config->audio_backend, value);
    } else if (INI_FULL_MATCH("audio", "audio_module")) {
        set_string(&config->audio_backend, value);
    } else if (INI_FULL_MATCH("audio", "device")) {
        set_string(&config->audio_device, value);
    } else if (INI_NAME_MATCH("language")) {
        set_string(&config->language, value);
    } else if (INI_NAME_MATCH("fullscreen")) {
#if FEATURE_FORCE_FULLSCREEN
        config->fullscreen = true;
#else
        config->fullscreen = INI_IS_TRUE(value);
#endif
    } else if (INI_NAME_MATCH("debug_level")) {
        set_int(&config->debug_level, value);
    } else if (INI_NAME_MATCH("launcher_grid_rows")) {
        set_int(&config->launcher_grid_rows, value);
        if (config->launcher_grid_rows < LAUNCHER_GRID_ROWS_MIN ||
            config->launcher_grid_rows > LAUNCHER_GRID_ROWS_MAX) {
            config->launcher_grid_rows = LAUNCHER_GRID_ROWS_DEFAULT;
        }
    } else if (INI_NAME_MATCH("keyboard_layout")) {
        set_int(&config->keyboard_layout, value);
        if (config->keyboard_layout < 0 || config->keyboard_layout >= KEYBOARD_LAYOUT_COUNT) {
            config->keyboard_layout = KEYBOARD_LAYOUT_US;
        }
    } else if (strcmp(section, "gamepad_types") == 0) {
        int type = GAMEPAD_TYPE_AUTO;
        set_int(&type, value);
        settings_set_gamepad_type(config, name, type);
    } else if (INI_NAME_MATCH("gamepad_type")) {
        set_int(&config->gamepad_type, value);
        if (config->gamepad_type < 0 || config->gamepad_type >= GAMEPAD_TYPE_COUNT) {
            config->gamepad_type = GAMEPAD_TYPE_AUTO;
        }
    } else if (INI_NAME_MATCH("controller_layout")) {
        set_int(&config->controller_layout, value);
        if (config->controller_layout < 0 || config->controller_layout >= CONTROLLER_LAYOUT_COUNT) {
            config->controller_layout = CONTROLLER_LAYOUT_AUTO;
        }
    } else if (INI_NAME_MATCH("controller_glyphs")) {
        /* v1.6.0's key: 0 Xbox, 1 PlayStation. Xbox was the default rather than a choice, so it
         * becomes automatic; PlayStation had to be picked by hand, so it stays. */
        int glyphs = 0;
        set_int(&glyphs, value);
        if (glyphs == 1) {
            config->controller_layout = CONTROLLER_LAYOUT_PLAYSTATION;
        }
    } else if (INI_NAME_MATCH("picture_brightness")) {
        set_picture_offset(&config->picture_brightness, value, PICTURE_BRIGHTNESS_LIMIT);
    } else if (INI_NAME_MATCH("picture_contrast")) {
        set_picture_offset(&config->picture_contrast, value, PICTURE_CONTRAST_LIMIT);
    } else if (INI_NAME_MATCH("picture_saturation")) {
        set_picture_offset(&config->picture_saturation, value, PICTURE_SATURATION_LIMIT);
    } else if (INI_NAME_MATCH("picture_temperature")) {
        set_picture_offset(&config->picture_temperature, value, PICTURE_TEMPERATURE_LIMIT);
    } else if (INI_NAME_MATCH("picture_method")) {
        set_int(&config->picture_method, value);
        if (config->picture_method < 0 || config->picture_method >= PICTURE_METHOD_COUNT) {
            config->picture_method = PICTURE_METHOD_AUTO;
        }
    } else if (strcmp(section, "shortcuts") == 0 && strncmp(name, "shortcut", 8) == 0) {
        if (config->custom_shortcuts_count < SHORTCUTS_CUSTOM_MAX &&
            shortcut_parse(&config->custom_shortcuts[config->custom_shortcuts_count], value)) {
            config->custom_shortcuts_count++;
        } else {
            commons_log_warn("Settings", "Ignoring shortcut %s = %s", name, value);
        }
    } else if (INI_FULL_MATCH("window", "x")) {
        set_int(&config->window_state.x, value);
    } else if (INI_FULL_MATCH("window", "y")) {
        set_int(&config->window_state.y, value);
    } else if (INI_FULL_MATCH("window", "width")) {
        set_int(&config->window_state.w, value);
    } else if (INI_FULL_MATCH("window", "height")) {
        set_int(&config->window_state.h, value);
    }
    return 1;
}

/* Builds before the Aurora rename kept settings in moonlight.ini. Move that file to
 * aurora.ini the first time, so an upgrade keeps them. Once aurora.ini exists a
 * leftover moonlight.ini is never read again. */
static void settings_migrate_legacy_ini(const app_settings_t *config) {
    /* Only when aurora.ini is known to be missing: rename() would overwrite it. */
    if (access(config->ini_path, F_OK) == 0 || errno != ENOENT) {
        return;
    }
    char *legacy_path = path_join(config->conf_dir, CONF_NAME_LEGACY_SETTINGS);
    if (rename(legacy_path, config->ini_path) == 0) {
        commons_log_info("Settings", "Moved %s to %s", legacy_path, config->ini_path);
    } else if (errno != ENOENT) {
        commons_log_warn("Settings", "Failed to move %s to %s: %s", legacy_path, config->ini_path,
                         strerror(errno));
    }
    free(legacy_path);
}

static void set_string(char **field, const char *value) {
    free_nullable(*field);
    *field = value != NULL ? strdup(value) : NULL;
}

static void set_int(int *field, const char *value) {
    if (value == NULL) {
        *field = 0;
        return;
    }
    errno = 0;
    int val = (int) strtol(value, NULL, 10);
    if (errno != 0) {
        *field = 0;
        return;
    }
    *field = val;
}
static void set_picture_offset(int *field, const char *value, int limit) {
    set_int(field, value);
    if (*field < -limit || *field > limit) {
        *field = 0;
    }
}
