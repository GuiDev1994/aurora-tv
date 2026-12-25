/*
 * This file is part of Moonlight Embedded.
 *
 * Copyright (C) 2015-2017 Iwan Timmer
 *
 * Moonlight is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Moonlight is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Moonlight; if not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

#include <Limelight.h>

#include <stdbool.h>
#include "ss4s/video.h"
#include "util/shortcuts.h"

typedef struct window_state_t {
    int x, y, w, h;
} window_state_t;

enum {
    TOUCHPAD_MODE_MOUSE = 0,
    TOUCHPAD_MODE_NATIVE = 1,
};

#define TOUCHPAD_SPEED_MIN 25
#define TOUCHPAD_SPEED_MAX 200
#define TOUCHPAD_SPEED_DEFAULT 100

/** Home screen game grid rows; the column count comes from apps_grid_columns(). */
#define LAUNCHER_GRID_ROWS_MIN 1
#define LAUNCHER_GRID_ROWS_MAX 3
#define LAUNCHER_GRID_ROWS_DEFAULT 3

/* Stream on-screen keyboard layout: match the PC's own layout. */
#define KEYBOARD_LAYOUT_US 0
#define KEYBOARD_LAYOUT_ABNT2 1
#define KEYBOARD_LAYOUT_COUNT 2

/* Controller layout for the button icons in the UI (button_hint.c). */
#define CONTROLLER_LAYOUT_AUTO 0
#define CONTROLLER_LAYOUT_XBOX 1
#define CONTROLLER_LAYOUT_PLAYSTATION 2
#define CONTROLLER_LAYOUT_NINTENDO 3
#define CONTROLLER_LAYOUT_COUNT 4

/* What each gamepad is announced to the PC as (Gamepad settings -> "Controller type"). */
#define GAMEPAD_TYPE_AUTO 0
#define GAMEPAD_TYPE_XBOX 1
#define GAMEPAD_TYPE_PLAYSTATION 2
#define GAMEPAD_TYPE_NINTENDO 3
#define GAMEPAD_TYPE_COUNT 4

/* Longest controller id (app_gamepad_state_t.config_id), and how many are remembered. */
#define GAMEPAD_ID_MAX 48
#define GAMEPAD_TYPES_MAX 16

/** The type picked for one controller, kept in the [gamepad_types] section. */
typedef struct gamepad_type_entry_t {
    char id[GAMEPAD_ID_MAX];
    int type;
} gamepad_type_entry_t;

/* How picture calibration reaches the stream: the TV's own picture settings (root, or the TV's
 * control API after its one-time prompt), a film drawn over the video, or the TV when it can and
 * the film otherwise. */
#define PICTURE_METHOD_AUTO 0
#define PICTURE_METHOD_TV 1
#define PICTURE_METHOD_FILM 2
#define PICTURE_METHOD_COUNT 3

/* Picture calibration offsets (ProsperoLight's ranges). webOS rooted only: applied to the
 * TV's own picture settings for the stream and restored afterwards. 0 = the TV's picture. */
#define PICTURE_BRIGHTNESS_LIMIT 50
#define PICTURE_CONTRAST_LIMIT 50
#define PICTURE_SATURATION_LIMIT 100
#define PICTURE_TEMPERATURE_LIMIT 50

#define STATS_STYLE_DETAILED 0
#define STATS_STYLE_COMPACT 1
#define STATS_STYLE_MICRO 2
#define STATS_STYLE_COUNT 3

#define STATS_POS_TOP_LEFT 0
#define STATS_POS_TOP_CENTER 1
#define STATS_POS_TOP_RIGHT 2
#define STATS_POS_BOTTOM_LEFT 3
#define STATS_POS_BOTTOM_CENTER 4
#define STATS_POS_BOTTOM_RIGHT 5
#define STATS_POS_COUNT 6

typedef struct app_settings_t {
    STREAM_CONFIGURATION stream;
    int debug_level;
    char *decoder;
    char *audio_backend;
    char *audio_device;
    char *language;
    bool sops;
    // After "Wake", keep polling the host until it answers instead of leaving the user to press
    // Retry. See WAKE_RETRY_TIMEOUT_MS in apps.controller.c for how long.
    bool wol_keep_retrying;
    bool localaudio;
    bool fullscreen;
    window_state_t window_state;
    int rotate;
    bool unsupported;
    bool quitappafter;
    bool autoresume;
    bool viewonly;
    bool absmouse;
    bool hardware_mouse;
    bool virtual_mouse;
    int touchpad_mode;
    int touchpad_speed;
    bool touchpad_multitouch;
    bool touchpad_natural_scroll;
    bool swap_abxy;
    bool syskey_capture;
    /** webOS: remote Home during a stream goes to the host as Windows Home (VK_HOME) instead of
     * opening the TV home screen. Off by default (TV behaviour, as before v1.3.1). */
    bool home_key_to_host;
    /** webOS: while streaming, stop system key actions from opening another app over Aurora
     * (on webOS 26 the gamepad View button opens the LG Gaming Portal). It also stops the remote's
     * Settings and "..." buttons, so it is off by default and never applies outside a stream. */
    bool block_tv_app_keys;
    bool hdr;   /* HDR10 (PQ) over HEVC Main10 or AV1 Main10 when host and decoder support it */
    /** Negotiate HEVC/AV1 Main10 without requiring HDR (SDR 10-bit; less banding). */
    bool force_10bit;
    bool force_full_color_range; /* SDR only: request full-range YUV (0-255) from host. No effect when HDR is on. */
    /** Report pad battery to host (Vibepollo/Sunshine virtual gamepads). Default on. */
    bool report_gamepad_battery;
    /** webOS: play Vibepollo waveform haptics and controller speaker audio on a DualSense, through its
     * USB sound card or Bluetooth output reports. Default on; takes effect when the pad connects. */
    bool dualsense_audio;
    bool hevc;
    /** Sunshine/Apollo: negotiate AV1 Main8/Main10 when decoder exposes SS4S_VIDEO_AV1. */
    bool av1;
    /**
     * When true (HEVC only), advertise CAPABILITY_SLICES_PER_FRAME (4â€“8) so the host can
     * slice while encoding. Client still reassembles one whole AU before NDL Feed.
     * Off by default â€” multi-slice bitstreams are device-dependent on webOS NDL.
     */
    bool hevc_sliced_frames;
    /** Periodic HEVC IDR refresh interval in ms (0 = off, min 500 when enabled, step 500). */
    int idr_refresh_interval_ms;
    /**
     * Retired. Future-PTS V-Sync made PAN hitch worse on C5. Always 0 (present
     * on arrival). Old render_queue_frames keys are ignored.
     */
    int render_queue_frames;
    /**
     * webOS 5.1 (Experimental "Re-encode 5.1 audio"): decode the host's Opus on the client and
     * re-encode it (CBR, NDL's 4-stream layout) before NDL, instead of passing it through.
     * Aimed at the C5 passthrough cuts (#80). Off by default: passthrough is the verified path.
     */
    bool surround_51_reencode;
    /** Experimental "Frame timing log": one line a second on where frame spacing goes uneven. */
    bool frame_diag;
    bool show_stats_on_start;
    /** STATS_STYLE_*: full panel, one-line bar, or the micro pill (FPS and latency only). */
    int stats_style;
    /** GAMEPAD_TYPE_*: Auto follows the pad SDL sees; the rest force the type sent to the PC. */
    int gamepad_type;
    /** Controllers with a type of their own; the rest use gamepad_type. Oldest first. */
    gamepad_type_entry_t gamepad_types[GAMEPAD_TYPES_MAX];
    int gamepad_types_count;
    /** STATS_POS_*: corner or edge of the screen for the panel, the micro pill and the bar
     * (the bar spans the width, so only top or bottom counts for it). */
    int stats_position;
    /** On-screen log overlay preference (Yellow cycles Off/Live/Frozen). */
    bool show_logs;
    int stick_deadzone;
    /**
     * Sent to host as STREAM_CONFIGURATION.clientRefreshRateX100 (Hz * 100, e.g. 11994 = 119.94 Hz).
     * 0 = omit (host default frame pacing).
     */
    int client_refresh_rate_x100;
    bool auto_adjust_bitrate;
    int abr_mode;
    /**
     * webOS rooted only: switch picture/sound to Game for the stream (not HDMI ALLM).
     * Default on; UI row only shown when Homebrew Channel elevated service is present.
     */
    bool game_mode;
    /** Home screen game grid rows (LAUNCHER_GRID_ROWS_MIN..MAX). Fewer rows mean larger covers. */
    int launcher_grid_rows;
    /** Stream on-screen keyboard layout (KEYBOARD_LAYOUT_*); keys are sent by position, so it should match the PC. */
    int keyboard_layout;
    /** Button icons shown in the UI (CONTROLLER_LAYOUT_*); automatic follows the controller in use. */
    int controller_layout;
    /** Picture calibration offsets (PICTURE_*_LIMIT); temperature > 0 is warmer. */
    int picture_brightness;
    int picture_contrast;
    int picture_saturation;
    int picture_temperature;
    /** PICTURE_METHOD_*. */
    int picture_method;
    /** Stream menu shortcuts of the user's own, kept in the [shortcuts] section. */
    shortcut_t custom_shortcuts[SHORTCUTS_CUSTOM_MAX];
    int custom_shortcuts_count;
    char *conf_dir;
    char *ini_path;
    char *condb_path;
    char *key_dir;
    bool conf_persistent;
} CONFIGURATION, *PCONFIGURATION, app_settings_t;

typedef struct audio_config_entry_t {
    int configuration;
    const char *value;
    const char *name;
} audio_config_entry_t;

extern const audio_config_entry_t audio_configs[];
extern const size_t audio_config_len;

#define CONF_NAME_SETTINGS "aurora.ini"
/** Settings file name before the Aurora rename; settings_read() moves it to CONF_NAME_SETTINGS once. */
#define CONF_NAME_LEGACY_SETTINGS "moonlight.ini"
#define CONF_NAME_HOSTS "hosts.ini"

#define RES_MERGE(w, h) (((w) & 0xFFFF) << 16 | ((h) & 0xFFFF))

#define RES_720P RES_MERGE(1280, 720)
#define RES_1080P RES_MERGE(1920, 1080)
#define RES_1440P RES_MERGE(2560, 1440)
#define RES_1800P RES_MERGE(3200, 1800)
/** ~90% of 4K (3584Ã—2016); practical limit on LG C5 without cumulative 4K delay */
#define RES_3_6K RES_MERGE(3584, 2016)
#define RES_4K RES_MERGE(3840, 2160)

/** Fixed decode-unit reassembly buffer (megabytes). */
#define VDEC_REASSEMBLY_BUFFER_MB 2

void settings_initialize(app_settings_t *config, char *conf_dir);

/** Re-apply built-in defaults and rewrite aurora.ini. Keeps pairing keys. */
void settings_restore_defaults(app_settings_t *config);

bool settings_read(app_settings_t *config);

bool settings_save(app_settings_t *config);

/** Same as settings_reconcile_refresh_rate: client_refresh_rate_x100 follows stream.fps, never the reverse. */
void settings_sync_refresh_rate(app_settings_t *config);

/** webOS: presets use integer fps (clears an NTSC x100); a distinct Custom FPS rate is kept. */
void settings_reconcile_refresh_rate(app_settings_t *config);

/** NTSC refresh rate (Hz Ã— 100) for a nominal FPS preset, or 0 if not mapped (e.g. 144). */
int settings_ntsc_refresh_rate_x100_for_fps(int nominal_fps);

/** On webOS, clear client_refresh_rate_x100 when a preset FPS is picked. */
void settings_apply_ntsc_preset_refresh(app_settings_t *config, int nominal_fps);

/** The type (GAMEPAD_TYPE_*) to announce this controller as: its own, or the one for all. */
int settings_gamepad_type(const app_settings_t *config, const char *id);

/** Sets one controller's type. A NULL id sets it for all and forgets the individual ones. */
void settings_set_gamepad_type(app_settings_t *config, const char *id, int type);

void settings_clear(app_settings_t *config);

int settings_optimal_bitrate(const SS4S_VideoCapabilities *capabilities, int w, int h, int fps);

/* The Bitrate slider's range, in kbps. */
#define SETTINGS_BITRATE_MIN_KBPS 5000
#define SETTINGS_BITRATE_MAX_KBPS 400000

/** The bitrate a link measured at link_mbps carries: 80% of it (Nightjar's start share), in whole Mbps,
 *  within the Bitrate slider's range. */
int settings_bitrate_for_link(double link_mbps);

bool audio_config_valid(int config);