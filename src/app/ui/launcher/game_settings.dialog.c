#include "app.h"

#include "game_settings.dialog.h"
#include "apps.controller.h"

#include "profile/game_settings.h"
#include "ui/common/button_hint.h"
#include "util/i18n.h"
#include "lvgl/theme/lv_theme_moonlight.h"
#include "lvgl/font/material_icons_regular_symbols.h"

#include <stdlib.h>

typedef enum game_row_t {
    ROW_RESOLUTION,
    ROW_FPS,
    ROW_BITRATE,
    ROW_CODEC,
    ROW_COUNT,
} game_row_t;

typedef struct game_dialog_t {
    app_t *app;
    uuidstr_t host;
    int app_id;
    game_settings_t settings;
    lv_obj_t *mbox;
    lv_obj_t *rows[ROW_COUNT];
    lv_obj_t *values[ROW_COUNT];
    /** Translated once: locstr() allocates on webOS. */
    const char *str_default;
} game_dialog_t;

/* The first one is "Default" in both. */
static const int resolutions[][2] = {{0, 0}, {1280, 720}, {1920, 1080}, {2560, 1440}, {3584, 2016}, {3840, 2160}};
static const int frame_rates[] = {0, 30, 60, 90, 120};

#define BITRATE_STEP_KBPS 5000
#define COUNT_OF(a) ((int) (sizeof(a) / sizeof((a)[0])))

static void value_refresh(game_dialog_t *dialog, game_row_t row) {
    const game_settings_t *game = &dialog->settings;
    const app_settings_t *general = app_configuration;
    char text[32];
    bool custom;
    switch (row) {
        case ROW_RESOLUTION:
            custom = game->width > 0 && game->height > 0;
            snprintf(text, sizeof(text), "%d x %d", custom ? game->width : general->stream.width,
                     custom ? game->height : general->stream.height);
            break;
        case ROW_FPS:
            custom = game->fps > 0;
            snprintf(text, sizeof(text), "%d FPS", custom ? game->fps : general->stream.fps);
            break;
        case ROW_BITRATE:
            custom = game->bitrate > 0;
            snprintf(text, sizeof(text), "%d Mbps", (custom ? game->bitrate : general->stream.bitrate) / 1000);
            break;
        default: {
            custom = game->codec != GAME_CODEC_DEFAULT;
            const bool av1 = custom ? game->codec == GAME_CODEC_AV1 : general->av1;
            const bool hevc = custom ? game->codec == GAME_CODEC_HEVC : general->hevc;
            snprintf(text, sizeof(text), "%s", av1 ? "AV1" : hevc ? "HEVC" : "H.264");
            break;
        }
    }
    lv_obj_t *label = dialog->values[row];
    if (custom) {
        lv_label_set_text_fmt(label, "<  %s  >", text);
    } else {
        lv_label_set_text_fmt(label, "<  %s (%s)  >", dialog->str_default, text);
    }
    lv_obj_set_style_text_color(label, lv_color_hex(custom ? 0xFFFFFF : 0x9CA3AF), 0);
}

static int step_index(int index, int count, int dir) {
    return (index + dir + count) % count;
}

static bool resolution_supported(const game_dialog_t *dialog, int index) {
    const SS4S_VideoCapabilities *cap = &dialog->app->ss4s.video_cap;
    return (cap->maxWidth == 0 || resolutions[index][0] <= (int) cap->maxWidth) &&
           (cap->maxHeight == 0 || resolutions[index][1] <= (int) cap->maxHeight);
}

static bool frame_rate_supported(const game_dialog_t *dialog, int index) {
    const unsigned max = dialog->app->ss4s.video_cap.maxFps;
    return max == 0 || frame_rates[index] <= (int) max;
}

static bool codec_supported(const game_dialog_t *dialog, int codec) {
    const unsigned codecs = dialog->app->ss4s.video_cap.codecs;
    return codec == GAME_CODEC_DEFAULT || (codecs & (codec == GAME_CODEC_AV1 ? SS4S_VIDEO_AV1 : SS4S_VIDEO_H265));
}

static void value_step(game_dialog_t *dialog, game_row_t row, int dir) {
    game_settings_t *game = &dialog->settings;
    switch (row) {
        case ROW_RESOLUTION: {
            int index = 0;
            for (int i = 1; i < COUNT_OF(resolutions); i++) {
                if (resolutions[i][0] == game->width && resolutions[i][1] == game->height) {
                    index = i;
                }
            }
            do {
                index = step_index(index, COUNT_OF(resolutions), dir);
            } while (!resolution_supported(dialog, index));
            game->width = resolutions[index][0];
            game->height = resolutions[index][1];
            break;
        }
        case ROW_FPS: {
            int index = 0;
            for (int i = 1; i < COUNT_OF(frame_rates); i++) {
                if (frame_rates[i] == game->fps) {
                    index = i;
                }
            }
            do {
                index = step_index(index, COUNT_OF(frame_rates), dir);
            } while (!frame_rate_supported(dialog, index));
            game->fps = frame_rates[index];
            break;
        }
        case ROW_BITRATE: {
            const int from = game->bitrate > 0 ? game->bitrate : app_configuration->stream.bitrate;
            int steps = dir > 0 ? from / BITRATE_STEP_KBPS + 1 : (from - 1) / BITRATE_STEP_KBPS;
            game->bitrate = LV_CLAMP(SETTINGS_BITRATE_MIN_KBPS, steps * BITRATE_STEP_KBPS, SETTINGS_BITRATE_MAX_KBPS);
            break;
        }
        default:
            do {
                game->codec = step_index(game->codec, GAME_CODEC_COUNT, dir);
            } while (!codec_supported(dialog, game->codec));
            break;
    }
    value_refresh(dialog, row);
}

static void value_reset(game_dialog_t *dialog, game_row_t row) {
    game_settings_t *game = &dialog->settings;
    switch (row) {
        case ROW_RESOLUTION:
            game->width = game->height = 0;
            break;
        case ROW_FPS:
            game->fps = 0;
            break;
        case ROW_BITRATE:
            game->bitrate = 0;
            break;
        default:
            game->codec = GAME_CODEC_DEFAULT;
            break;
    }
    value_refresh(dialog, row);
}

static void row_event_cb(lv_event_t *e) {
    game_dialog_t *dialog = lv_event_get_user_data(e);
    const game_row_t row = (game_row_t) (intptr_t) lv_obj_get_user_data(lv_event_get_current_target(e));
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY) {
        switch (lv_event_get_key(e)) {
            case LV_KEY_LEFT:
                value_step(dialog, row, -1);
                break;
            case LV_KEY_RIGHT:
                value_step(dialog, row, 1);
                break;
            case UI_KEY_X:
                value_reset(dialog, row);
                break;
            default:
                break;
        }
        return;
    }
    if (code != LV_EVENT_SHORT_CLICKED && !(code == LV_EVENT_LONG_PRESSED_REPEAT && row == ROW_BITRATE)) {
        return;
    }
    int dir = 1;
    lv_indev_t *indev = lv_indev_get_act();
    if (indev != NULL && lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
        /* The pointer steps back on the left half of the value. */
        lv_point_t point;
        lv_area_t area;
        lv_indev_get_point(indev, &point);
        lv_obj_get_coords(dialog->values[row], &area);
        dir = point.x < (area.x1 + area.x2) / 2 ? -1 : 1;
    }
    value_step(dialog, row, dir);
}

static void reset_all_cb(lv_event_t *e) {
    game_dialog_t *dialog = lv_event_get_user_data(e);
    for (int row = 0; row < ROW_COUNT; row++) {
        value_reset(dialog, row);
    }
}

static void done_cb(lv_event_t *e) {
    game_dialog_t *dialog = lv_event_get_user_data(e);
    lv_msgbox_close_async(dialog->mbox);
}

static void cancel_cb(lv_event_t *e) {
    if (lv_event_get_target(e)->parent != lv_event_get_current_target(e)) { return; }
    lv_msgbox_close(lv_event_get_current_target(e)->parent);
}

static void deleted_cb(lv_event_t *e) {
    game_dialog_t *dialog = lv_event_get_user_data(e);
    game_settings_set((const char *) &dialog->host, dialog->app_id, &dialog->settings);
    free(dialog);
}

void game_settings_dialog_open(app_t *app, const uuidstr_t *host, int app_id, const char *name) {
    game_dialog_t *dialog = calloc(1, sizeof(game_dialog_t));
    dialog->app = app;
    dialog->host = *host;
    dialog->app_id = app_id;
    dialog->settings = game_settings_get((const char *) host, app_id);
    dialog->str_default = locstr("Default");

    lv_obj_t *content = apps_menu_card(locstr("Stream settings for this game"), name, NULL);
    lv_obj_t *mbox = lv_obj_get_parent(content);
    dialog->mbox = mbox;
    lv_obj_set_width(mbox, LV_DPX(500));
    lv_obj_add_event_cb(mbox, deleted_cb, LV_EVENT_DELETE, dialog);
    lv_obj_add_event_cb(content, cancel_cb, LV_EVENT_CANCEL, NULL);

    const char *titles[ROW_COUNT] = {locstr("Resolution"), locstr("Frame rate"), locstr("Bitrate"), locstr("Codec")};
    for (int i = 0; i < ROW_COUNT; i++) {
        lv_obj_t *row = apps_menu_row(content, NULL, titles[i], lv_color_white(), false, (void *) (intptr_t) i);
        dialog->rows[i] = row;
        dialog->values[i] = lv_label_create(row);
        lv_obj_add_event_cb(row, row_event_cb, LV_EVENT_KEY, dialog);
        lv_obj_add_event_cb(row, row_event_cb, LV_EVENT_SHORT_CLICKED, dialog);
        lv_obj_add_event_cb(row, row_event_cb, LV_EVENT_LONG_PRESSED_REPEAT, dialog);
        value_refresh(dialog, i);
    }
    lv_obj_t *reset = apps_menu_row(content, MAT_SYMBOL_SETTINGS, locstr("Use the general settings"),
                                    lv_color_hex(0x9CA3AF), false, NULL);
    lv_obj_add_event_cb(reset, reset_all_cb, LV_EVENT_SHORT_CLICKED, dialog);
    lv_obj_t *done = apps_menu_row(content, MAT_SYMBOL_CLOSE, locstr("Close"), lv_color_hex(0x9CA3AF), false, NULL);
    lv_obj_add_event_cb(done, done_cb, LV_EVENT_SHORT_CLICKED, dialog);

    lv_obj_t *note = lv_label_create(content);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_font(note, lv_theme_get_font_small(note), 0);
    lv_obj_set_style_text_color(note, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note, locstr("Used the next time you start or resume this game. Left and right change a value."));

    lv_obj_t *hints = button_hint_bar_create(content);
    button_hint_bar_add(hints, UI_BUTTON_X, dialog->str_default);
    button_hint_bar_add(hints, UI_BUTTON_B, locstr("Close"));
    lv_obj_center(mbox);
}
