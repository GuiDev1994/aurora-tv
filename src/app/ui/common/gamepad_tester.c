/*
 * Gamepad settings (Settings -> Input, first row): a full-screen page that draws the pad touched
 * last, live, from SDL's own state (not the stream path), so it shows what the TV hands Aurora
 * before any mapping. Beside it, the gamepad settings: layout, the type the PC sees, ABXY,
 * deadzone. "Test all buttons" hands every button to the test until B is held for a second.
 *
 * Drawing uses only filled rectangles, circles and polygons, like button_hint.c: LVGL's SDL
 * lv_draw_line crashed the app on the TV.
 */
#include "gamepad_tester.h"

#include "app.h"
#include "app_settings.h"
#include "button_hint.h"
#include "input/app_input.h"
#include "input/input_gamepad.h"
#include "ui/root.h"
#include "ui/ui_input.h"
#include "util/i18n.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GT_BG 0x0E1015
#define GT_PART 0x232733
#define GT_PART_EDGE 0x3A3F4D
#define GT_LIT 0x4C8DFF
#define GT_TEXT 0xE6E8EE
#define GT_DIM 0x8A90A0
#define GT_TICK_MS 16
#define GT_EXIT_HOLD_MS 1000
#define GT_RUMBLE_MS 700
#define GT_MAX_PADS 16

#if SDL_VERSION_ATLEAST(2, 0, 14)
#define GT_HAS_SENSORS 1
#else
#define GT_HAS_SENSORS 0
#endif

#if SDL_VERSION_ATLEAST(2, 0, 18)
#define GT_HAS_RUMBLE_QUERY 1
#else
#define GT_HAS_RUMBLE_QUERY 0
#endif

typedef struct {
    SDL_JoystickID id;
    uint32_t buttons;
    Sint16 axes[SDL_CONTROLLER_AXIS_MAX];
} gt_snapshot_t;

typedef struct {
    float x, y;
    bool down;
} gt_finger_t;

typedef enum {
    GT_ROW_TEST,
    GT_ROW_LAYOUT,
    GT_ROW_PAD,
    GT_ROW_TYPE,
    GT_ROW_SWAP,
    GT_ROW_DEADZONE,
    GT_ROW_BATTERY,
#if TARGET_WEBOS
    GT_ROW_DS_AUDIO,
#endif
    GT_ROW_COUNT,
} gt_row_t;

typedef struct {
    lv_obj_t *root;
    lv_obj_t *rows[GT_ROW_COUNT];
    lv_obj_t *row_values[GT_ROW_COUNT];
    lv_obj_t *settings_hints, *test_hints, *test_banner;
    lv_obj_t *rumble_hint, *trigger_hint;
    controller_family_t shown_family;
    int selected;
    /* Whose type the "type" row changes: a config_id, or empty for all controllers. */
    char type_pad[GAMEPAD_ID_MAX];
    short shown_mask;
    /* Every button goes to the test; only holding B (or the remote's Back) leaves it. */
    bool testing;
    lv_obj_t *canvas;
    lv_obj_t *title;
    lv_obj_t *info;
    lv_obj_t *values;
    lv_obj_t *result;
    lv_obj_t *exit_bar;
    lv_group_t *group;
    lv_timer_t *timer;

    SDL_GameController *pad;
    SDL_JoystickID pad_id;
    gt_snapshot_t snaps[GT_MAX_PADS];

    /* Live state of the active pad, read once per tick. */
    bool buttons[SDL_CONTROLLER_BUTTON_MAX];
    bool has_button[SDL_CONTROLLER_BUTTON_MAX];
    Sint16 axes[SDL_CONTROLLER_AXIS_MAX];
    float gyro[3], accel[3];
    bool has_gyro, has_accel;
    bool gyro_enabled_by_us, accel_enabled_by_us;
    gt_finger_t fingers[2];
    bool has_touchpad;

    Uint32 exit_hold_since;
    bool rumble_armed, trigger_rumble_armed;
    bool rumbling;
    bool closing;

    char info_text[512];
    char values_text[512];

    /* locstr() once: on webOS each call returns a fresh copy that is never freed. */
    const char *s_title, *s_no_pad, *s_yes, *s_no, *s_model, *s_battery, *s_layout, *s_rumble,
            *s_trigger_rumble, *s_led, *s_gyro, *s_accel, *s_touchpad, *s_rumble_sent, *s_rumble_refused,
            *s_trigger_sent, *s_trigger_unsupported, *s_hint_rumble, *s_hint_trigger, *s_hint_exit,
            *s_swapped, *s_not_swapped, *s_xbox, *s_playstation, *s_wired, *s_unknown, *s_battery_levels[4],
            *s_row_titles[GT_ROW_COUNT], *s_on, *s_off, *s_auto, *s_nintendo, *s_start_test, *s_testing,
            *s_hint_change, *s_hint_back, *s_hint_stop, *s_all_pads, *s_mixed;
} gamepad_tester_t;

static gamepad_tester_t *g_tester = NULL;

static void gt_set_testing(gamepad_tester_t *t, bool testing);

static void gt_refresh_rows(gamepad_tester_t *t);

static void gt_refresh_hints(gamepad_tester_t *t);

/* Labels printed on each maker's pads, by controller_family_t. */
typedef struct {
    const char *l2, *r2, *l1, *r1, *back, *guide, *start, *misc, *l3, *r3;
} gt_labels_t;

static const gt_labels_t *gt_labels(void) {
    static const gt_labels_t labels[] = {
            [CONTROLLER_FAMILY_XBOX] = {"LT", "RT", "LB", "RB", "View", "Guide", "Menu", "Share", "LS", "RS"},
            [CONTROLLER_FAMILY_PLAYSTATION] = {"L2", "R2", "L1", "R1", "Create", "PS", "Options", "Mic", "L3", "R3"},
            [CONTROLLER_FAMILY_NINTENDO] = {"ZL", "ZR", "L", "R", "-", "Home", "+", "Capture", "LS", "RS"},
    };
    return &labels[button_hint_family()];
}

static const char *gt_family_name(const gamepad_tester_t *t) {
    switch (button_hint_family()) {
        case CONTROLLER_FAMILY_PLAYSTATION:
            return t->s_playstation;
        case CONTROLLER_FAMILY_NINTENDO:
            return t->s_nintendo;
        default:
            return t->s_xbox;
    }
}

static app_input_t *gt_input(void) {
    return global != NULL ? &global->input : NULL;
}

static int gt_exit_button(void) {
    return app_configuration != NULL && app_configuration->swap_abxy ? SDL_CONTROLLER_BUTTON_A
                                                                     : SDL_CONTROLLER_BUTTON_B;
}

static void gt_release_pad(gamepad_tester_t *t) {
    if (t->pad == NULL) {
        return;
    }
#if GT_HAS_SENSORS
    if (t->gyro_enabled_by_us) {
        SDL_GameControllerSetSensorEnabled(t->pad, SDL_SENSOR_GYRO, SDL_FALSE);
    }
    if (t->accel_enabled_by_us) {
        SDL_GameControllerSetSensorEnabled(t->pad, SDL_SENSOR_ACCEL, SDL_FALSE);
    }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 9)
    if (t->rumbling) {
        SDL_GameControllerRumble(t->pad, 0, 0, 0);
    }
#endif
    t->rumbling = false;
    t->gyro_enabled_by_us = false;
    t->accel_enabled_by_us = false;
    t->pad = NULL;
    t->pad_id = -1;
}

static void gt_adopt_pad(gamepad_tester_t *t, SDL_GameController *pad) {
    if (pad == t->pad) {
        return;
    }
    gt_release_pad(t);
    t->pad = pad;
    t->pad_id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
    t->has_gyro = t->has_accel = t->has_touchpad = false;
#if GT_HAS_SENSORS
    if (SDL_GameControllerHasSensor(pad, SDL_SENSOR_GYRO)) {
        t->has_gyro = true;
        if (!SDL_GameControllerIsSensorEnabled(pad, SDL_SENSOR_GYRO)) {
            t->gyro_enabled_by_us = SDL_GameControllerSetSensorEnabled(pad, SDL_SENSOR_GYRO, SDL_TRUE) == 0;
        }
    }
    if (SDL_GameControllerHasSensor(pad, SDL_SENSOR_ACCEL)) {
        t->has_accel = true;
        if (!SDL_GameControllerIsSensorEnabled(pad, SDL_SENSOR_ACCEL)) {
            t->accel_enabled_by_us = SDL_GameControllerSetSensorEnabled(pad, SDL_SENSOR_ACCEL, SDL_TRUE) == 0;
        }
    }
    t->has_touchpad = SDL_GameControllerGetNumTouchpads(pad) > 0;
#endif
    for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
        t->has_button[b] = SDL_GameControllerHasButton(pad, (SDL_GameControllerButton) b) == SDL_TRUE;
#else
        t->has_button[b] = b <= SDL_CONTROLLER_BUTTON_DPAD_RIGHT;
#endif
    }
    memset(t->gyro, 0, sizeof(t->gyro));
    memset(t->accel, 0, sizeof(t->accel));
    memset(t->fingers, 0, sizeof(t->fingers));
    t->rumble_armed = t->trigger_rumble_armed = false;
}

static const char *gt_type_name(SDL_GameController *pad) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
    switch (SDL_GameControllerGetType(pad)) {
        case SDL_CONTROLLER_TYPE_XBOX360:
            return "Xbox 360";
        case SDL_CONTROLLER_TYPE_XBOXONE:
            return "Xbox One / Series";
        case SDL_CONTROLLER_TYPE_PS3:
            return "PlayStation 3";
        case SDL_CONTROLLER_TYPE_PS4:
            return "DualShock 4";
#if SDL_VERSION_ATLEAST(2, 0, 14)
        case SDL_CONTROLLER_TYPE_PS5:
            return "DualSense";
        case SDL_CONTROLLER_TYPE_VIRTUAL:
            return "Virtual";
#endif
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
            return "Switch Pro";
        default:
            break;
    }
#else
    (void) pad;
#endif
    return "?";
}

static const char *gt_battery(gamepad_tester_t *t) {
    switch (SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(t->pad))) {
        case SDL_JOYSTICK_POWER_EMPTY:
            return t->s_battery_levels[0];
        case SDL_JOYSTICK_POWER_LOW:
            return t->s_battery_levels[1];
        case SDL_JOYSTICK_POWER_MEDIUM:
            return t->s_battery_levels[2];
        case SDL_JOYSTICK_POWER_FULL:
            return t->s_battery_levels[3];
        case SDL_JOYSTICK_POWER_WIRED:
        case SDL_JOYSTICK_POWER_MAX:
            return t->s_wired;
        default:
            return t->s_unknown;
    }
}

/* The pad whose buttons or axes moved since the last tick becomes the one shown. */
static void gt_pick_pad(gamepad_tester_t *t) {
    app_input_t *input = gt_input();
    if (input == NULL) {
        return;
    }
    short max_pads = app_input_get_max_gamepads(input);
    SDL_GameController *moved = NULL, *first = NULL;
    bool current_alive = false;
    for (short i = 0; i < max_pads && i < GT_MAX_PADS; i++) {
        SDL_GameController *pad = input->gamepads[i].controller;
        gt_snapshot_t *snap = &t->snaps[i];
        if (pad == NULL) {
            snap->id = -1;
            continue;
        }
        if (first == NULL) {
            first = pad;
        }
        if (pad == t->pad) {
            current_alive = true;
        }
        SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
        uint32_t buttons = 0;
        for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX && b < 32; b++) {
            if (SDL_GameControllerGetButton(pad, (SDL_GameControllerButton) b)) {
                buttons |= 1u << b;
            }
        }
        bool changed = snap->id == id && buttons != snap->buttons && buttons != 0;
        for (int a = 0; a < SDL_CONTROLLER_AXIS_MAX; a++) {
            Sint16 v = SDL_GameControllerGetAxis(pad, (SDL_GameControllerAxis) a);
            if (snap->id == id && abs(v - snap->axes[a]) > 8000 && abs(v) > 12000) {
                changed = true;
            }
            snap->axes[a] = v;
        }
        snap->id = id;
        snap->buttons = buttons;
        if (changed && moved == NULL) {
            moved = pad;
        }
    }
    if (moved != NULL) {
        gt_adopt_pad(t, moved);
    } else if (!current_alive) {
        t->pad = NULL; /* closed under us: nothing to restore on it */
        t->gyro_enabled_by_us = t->accel_enabled_by_us = t->rumbling = false;
        if (first != NULL) {
            gt_adopt_pad(t, first);
        }
    }
}

static void gt_read_pad(gamepad_tester_t *t) {
    SDL_GameController *pad = t->pad;
    for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
        t->buttons[b] = SDL_GameControllerGetButton(pad, (SDL_GameControllerButton) b) != 0;
    }
    for (int a = 0; a < SDL_CONTROLLER_AXIS_MAX; a++) {
        t->axes[a] = SDL_GameControllerGetAxis(pad, (SDL_GameControllerAxis) a);
    }
#if GT_HAS_SENSORS
    if (t->has_gyro) {
        SDL_GameControllerGetSensorData(pad, SDL_SENSOR_GYRO, t->gyro, 3);
    }
    if (t->has_accel) {
        SDL_GameControllerGetSensorData(pad, SDL_SENSOR_ACCEL, t->accel, 3);
    }
    if (t->has_touchpad) {
        for (int f = 0; f < 2; f++) {
            Uint8 state = 0;
            float x = 0, y = 0, pressure = 0;
            if (SDL_GameControllerGetTouchpadFinger(pad, 0, f, &state, &x, &y, &pressure) == 0) {
                t->fingers[f].down = state != 0;
                t->fingers[f].x = x;
                t->fingers[f].y = y;
            } else {
                t->fingers[f].down = false;
            }
        }
    }
#endif
}

static void gt_actions(gamepad_tester_t *t) {
    /* LB + RB: body rumble. LT + RT pulled all the way: trigger rumble. Each fires once per press. */
    bool bumpers = t->buttons[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] && t->buttons[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER];
    if (bumpers && !t->rumble_armed) {
#if SDL_VERSION_ATLEAST(2, 0, 9)
        if (SDL_GameControllerRumble(t->pad, 0xC000, 0xC000, GT_RUMBLE_MS) == 0) {
            t->rumbling = true;
            lv_label_set_text(t->result, t->s_rumble_sent);
        } else {
            lv_label_set_text_fmt(t->result, "%s: %s", t->s_rumble_refused, SDL_GetError());
        }
#else
        lv_label_set_text(t->result, t->s_rumble_refused);
#endif
    }
    t->rumble_armed = bumpers;

    bool triggers = t->axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT] > 29000 &&
                    t->axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] > 29000;
    if (triggers && !t->trigger_rumble_armed) {
#if GT_HAS_RUMBLE_QUERY
        if (SDL_GameControllerHasRumbleTriggers(t->pad) &&
            SDL_GameControllerRumbleTriggers(t->pad, 0xC000, 0xC000, GT_RUMBLE_MS) == 0) {
            lv_label_set_text(t->result, t->s_trigger_sent);
        } else {
            lv_label_set_text(t->result, t->s_trigger_unsupported);
        }
#else
        lv_label_set_text(t->result, t->s_trigger_unsupported);
#endif
    }
    t->trigger_rumble_armed = triggers;
}

static void gt_update_text(gamepad_tester_t *t) {
    char buf[512];
    if (t->pad == NULL) {
        if (strcmp(t->info_text, t->s_no_pad) != 0) {
            snprintf(t->info_text, sizeof(t->info_text), "%s", t->s_no_pad);
            lv_label_set_text(t->info, t->info_text);
            lv_label_set_text(t->values, "");
            t->values_text[0] = '\0';
        }
        return;
    }
    bool rumble = true, trigger_rumble = false, led = false;
#if GT_HAS_RUMBLE_QUERY
    rumble = SDL_GameControllerHasRumble(t->pad);
    trigger_rumble = SDL_GameControllerHasRumbleTriggers(t->pad);
    led = SDL_GameControllerHasLED(t->pad);
#endif
    const char *name = SDL_GameControllerName(t->pad);
    const app_gamepad_state_t *state = app_input_gamepad_state_by_instance_id(gt_input(), t->pad_id);
    bool swapped = app_configuration != NULL && app_configuration->swap_abxy;
    snprintf(buf, sizeof(buf),
             "#%d %s\n%s: %s\n%s: %s\n%s: %s, %s\n\n%s: %s\n%s: %s\n%s: %s\n%s: %s\n%s: %s\n%s: %s",
             state != NULL ? state->gs_id + 1 : 1, name != NULL ? name : "?",
             t->s_model, gt_type_name(t->pad),
             t->s_battery, gt_battery(t),
             t->s_layout, gt_family_name(t), swapped ? t->s_swapped : t->s_not_swapped,
             t->s_rumble, rumble ? t->s_yes : t->s_no,
             t->s_trigger_rumble, trigger_rumble ? t->s_yes : t->s_no,
             t->s_led, led ? t->s_yes : t->s_no,
             t->s_gyro, t->has_gyro ? t->s_yes : t->s_no,
             t->s_accel, t->has_accel ? t->s_yes : t->s_no,
             t->s_touchpad, t->has_touchpad ? t->s_yes : t->s_no);
    if (strcmp(buf, t->info_text) != 0) {
        memcpy(t->info_text, buf, sizeof(buf));
        lv_label_set_text(t->info, t->info_text);
    }

    int n = snprintf(buf, sizeof(buf), "LX %6d  LY %6d\nRX %6d  RY %6d\nLT %5d  RT %5d",
                     t->axes[SDL_CONTROLLER_AXIS_LEFTX], t->axes[SDL_CONTROLLER_AXIS_LEFTY],
                     t->axes[SDL_CONTROLLER_AXIS_RIGHTX], t->axes[SDL_CONTROLLER_AXIS_RIGHTY],
                     t->axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT], t->axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT]);
    if (t->has_gyro && n > 0 && (size_t) n < sizeof(buf)) {
        /* rad/s from SDL, shown in degrees per second. */
        n += snprintf(buf + n, sizeof(buf) - n, "\nGyro  %6.0f %6.0f %6.0f", t->gyro[0] * 57.2958f,
                      t->gyro[1] * 57.2958f, t->gyro[2] * 57.2958f);
    }
    if (t->has_accel && n > 0 && (size_t) n < sizeof(buf)) {
        n += snprintf(buf + n, sizeof(buf) - n, "\nAccel %6.1f %6.1f %6.1f", t->accel[0], t->accel[1],
                      t->accel[2]);
    }
    for (int f = 0; f < 2 && t->has_touchpad && n > 0 && (size_t) n < sizeof(buf); f++) {
        if (t->fingers[f].down) {
            n += snprintf(buf + n, sizeof(buf) - n, "\nTouch %d  %.2f %.2f", f + 1, t->fingers[f].x,
                          t->fingers[f].y);
        }
    }
    if (strcmp(buf, t->values_text) != 0) {
        memcpy(t->values_text, buf, sizeof(buf));
        lv_label_set_text(t->values, t->values_text);
    }
}

static void gt_close(gamepad_tester_t *t) {
    if (t->root != NULL && !t->closing) {
        t->closing = true;
        lv_obj_del_async(t->root);
    }
}

static void gt_tick(lv_timer_t *timer) {
    gamepad_tester_t *t = timer->user_data;
    gt_pick_pad(t);
    if (t->pad != NULL) {
        gt_read_pad(t);
        if (t->testing) {
            gt_actions(t);
        }
        if (t->testing && t->buttons[gt_exit_button()]) {
            Uint32 now = SDL_GetTicks();
            if (t->exit_hold_since == 0) {
                t->exit_hold_since = now;
            }
            Uint32 held = now - t->exit_hold_since;
            lv_bar_set_value(t->exit_bar, (int32_t) LV_MIN(held, GT_EXIT_HOLD_MS), LV_ANIM_OFF);
            if (held >= GT_EXIT_HOLD_MS) {
                gt_set_testing(t, false);
            }
        } else if (t->exit_hold_since != 0) {
            t->exit_hold_since = 0;
            lv_bar_set_value(t->exit_bar, 0, LV_ANIM_OFF);
        }
    } else {
        memset(t->buttons, 0, sizeof(t->buttons));
        memset(t->axes, 0, sizeof(t->axes));
    }
    if (t->shown_family != button_hint_family() || t->shown_mask != app_input_gamepads_mask(gt_input())) {
        /* Changed by the layout row, in Auto by picking up another pad, or a pad came or went. */
        t->shown_mask = app_input_gamepads_mask(gt_input());
        t->shown_family = button_hint_family();
        gt_refresh_rows(t);
        gt_refresh_hints(t);
    }
    gt_update_text(t);
    lv_obj_invalidate(t->canvas);
}

/* ---- drawing ---- */

static void gt_fill(lv_draw_ctx_t *ctx, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2, lv_coord_t y2,
                    lv_coord_t radius, uint32_t color, lv_coord_t border, uint32_t border_color) {
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_opa = LV_OPA_COVER;
    rect.bg_color = lv_color_hex(color);
    rect.radius = radius;
    if (border > 0) {
        rect.border_width = border;
        rect.border_color = lv_color_hex(border_color);
        rect.border_opa = LV_OPA_COVER;
    }
    lv_area_t area = {x1, y1, x2, y2};
    lv_draw_rect(ctx, &rect, &area);
}

static void gt_text(lv_draw_ctx_t *ctx, lv_coord_t cx, lv_coord_t cy, const char *text, const lv_font_t *font,
                    uint32_t color) {
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = lv_color_hex(color);
    dsc.align = LV_TEXT_ALIGN_CENTER;
    dsc.flag = LV_TEXT_FLAG_EXPAND;
    lv_point_t size;
    lv_txt_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    lv_area_t area = {(lv_coord_t) (cx - size.x / 2), (lv_coord_t) (cy - size.y / 2),
                      (lv_coord_t) (cx - size.x / 2 + size.x), (lv_coord_t) (cy - size.y / 2 + size.y)};
    lv_draw_label(ctx, &dsc, &area, text, NULL);
}

/* A labelled pill (bumpers, Back/Start, paddles), lit while held. */
static void gt_pill(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t cx, lv_coord_t cy, lv_coord_t w,
                    lv_coord_t h, int button, const char *label, const lv_font_t *font) {
    bool present = t->pad == NULL || t->has_button[button];
    bool lit = t->buttons[button];
    gt_fill(ctx, (lv_coord_t) (cx - w / 2), (lv_coord_t) (cy - h / 2), (lv_coord_t) (cx + w / 2),
            (lv_coord_t) (cy + h / 2), (lv_coord_t) (h / 2), lit ? GT_LIT : GT_PART, LV_DPX(2),
            lit ? 0xFFFFFF : GT_PART_EDGE);
    gt_text(ctx, cx, cy, label, font, present ? GT_TEXT : GT_DIM);
}

static void gt_trigger(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2,
                       lv_coord_t y2, int axis, const char *label, const lv_font_t *font) {
    lv_coord_t radius = (lv_coord_t) ((y2 - y1) / 2);
    gt_fill(ctx, x1, y1, x2, y2, radius, GT_PART, LV_DPX(2), GT_PART_EDGE);
    int32_t value = LV_MAX(0, t->axes[axis]);
    lv_coord_t fill = (lv_coord_t) ((int32_t) (x2 - x1) * value / 32767);
    if (fill > radius) {
        gt_fill(ctx, x1, y1, (lv_coord_t) (x1 + fill), y2, radius, value > 16384 ? GT_LIT : 0x2F4F86, 0, 0);
    }
    gt_text(ctx, (lv_coord_t) ((x1 + x2) / 2), (lv_coord_t) ((y1 + y2) / 2), label, font, GT_TEXT);
}

static void gt_stick(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t cx, lv_coord_t cy, lv_coord_t r,
                     int axis_x, int button, const lv_font_t *font, const char *label) {
    bool pressed = t->buttons[button];
    gt_fill(ctx, (lv_coord_t) (cx - r), (lv_coord_t) (cy - r), (lv_coord_t) (cx + r), (lv_coord_t) (cy + r),
            LV_RADIUS_CIRCLE, pressed ? 0x22345A : GT_PART, LV_DPX(3), pressed ? GT_LIT : GT_PART_EDGE);
    /* The deadzone Aurora applies in the stream (Settings → Input). */
    int dz = app_configuration != NULL ? app_configuration->stick_deadzone : 0;
    if (dz > 0) {
        lv_coord_t dr = (lv_coord_t) (r * dz / 100);
        gt_fill(ctx, (lv_coord_t) (cx - dr), (lv_coord_t) (cy - dr), (lv_coord_t) (cx + dr), (lv_coord_t) (cy + dr),
                LV_RADIUS_CIRCLE, 0x2B303C, 0, 0);
    }
    gt_fill(ctx, (lv_coord_t) (cx - 1), (lv_coord_t) (cy - r + LV_DPX(4)), (lv_coord_t) (cx + 1),
            (lv_coord_t) (cy + r - LV_DPX(4)), 0, GT_PART_EDGE, 0, 0);
    gt_fill(ctx, (lv_coord_t) (cx - r + LV_DPX(4)), (lv_coord_t) (cy - 1), (lv_coord_t) (cx + r - LV_DPX(4)),
            (lv_coord_t) (cy + 1), 0, GT_PART_EDGE, 0, 0);
    lv_coord_t dot = (lv_coord_t) (r / 4);
    lv_coord_t dx = (lv_coord_t) ((int32_t) t->axes[axis_x] * (r - dot) / 32768);
    lv_coord_t dy = (lv_coord_t) ((int32_t) t->axes[axis_x + 1] * (r - dot) / 32768);
    gt_fill(ctx, (lv_coord_t) (cx + dx - dot), (lv_coord_t) (cy + dy - dot), (lv_coord_t) (cx + dx + dot),
            (lv_coord_t) (cy + dy + dot), LV_RADIUS_CIRCLE, pressed ? 0xFFFFFF : GT_LIT, 0, 0);
    gt_text(ctx, cx, (lv_coord_t) (cy + r + lv_font_get_line_height(font) * 3 / 4), label, font, GT_DIM);
}

static void gt_dpad(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t cx, lv_coord_t cy, lv_coord_t s) {
    static const int buttons[4] = {SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
                                   SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
    static const int dx[4] = {0, 0, -1, 1}, dy[4] = {-1, 1, 0, 0};
    gt_fill(ctx, (lv_coord_t) (cx - s / 2), (lv_coord_t) (cy - s / 2), (lv_coord_t) (cx + s / 2),
            (lv_coord_t) (cy + s / 2), 0, GT_PART, 0, 0);
    for (int i = 0; i < 4; i++) {
        lv_coord_t x = (lv_coord_t) (cx + dx[i] * s), y = (lv_coord_t) (cy + dy[i] * s);
        bool lit = t->buttons[buttons[i]];
        gt_fill(ctx, (lv_coord_t) (x - s / 2), (lv_coord_t) (y - s / 2), (lv_coord_t) (x + s / 2),
                (lv_coord_t) (y + s / 2), LV_DPX(4), lit ? GT_LIT : GT_PART, LV_DPX(2),
                lit ? 0xFFFFFF : GT_PART_EDGE);
    }
}

static void gt_faces(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t cx, lv_coord_t cy, lv_coord_t s,
                     const lv_font_t *font) {
    /* Indexed by letter. Xbox and PlayStation have A south, B east, X west, Y north; Nintendo
     * has A east, B south, X north, Y west. SDL names a Nintendo pad's buttons by their letter
     * and every other pad's by position, hence `crossed` (controller_labels_crossed). */
    bool nintendo = button_hint_family() == CONTROLLER_FAMILY_NINTENDO;
    bool crossed = button_hint_labels_crossed();
    static const int buttons[4] = {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X,
                                   SDL_CONTROLLER_BUTTON_Y};
    static const int dx[4] = {0, 1, -1, 0}, dy[4] = {1, 0, 0, -1};
    lv_coord_t r = (lv_coord_t) (s * 45 / 100);
    for (int i = 0; i < 4; i++) {
        int place = nintendo ? i ^ 1 : i; /* i ^ 1: A <-> B, X <-> Y */
        lv_coord_t x = (lv_coord_t) (cx + dx[place] * s), y = (lv_coord_t) (cy + dy[place] * s);
        lv_area_t circle = {(lv_coord_t) (x - r), (lv_coord_t) (y - r), (lv_coord_t) (x + r), (lv_coord_t) (y + r)};
        button_hint_draw_face(ctx, &circle, i, t->buttons[buttons[crossed ? i ^ 1 : i]], font);
    }
}

static void gt_touchpad(gamepad_tester_t *t, lv_draw_ctx_t *ctx, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2,
                        lv_coord_t y2) {
    bool click = t->buttons[SDL_CONTROLLER_BUTTON_TOUCHPAD];
    gt_fill(ctx, x1, y1, x2, y2, LV_DPX(10), click ? 0x22345A : GT_PART, LV_DPX(2), click ? GT_LIT : GT_PART_EDGE);
    lv_coord_t dot = LV_DPX(9);
    for (int f = 0; f < 2; f++) {
        if (!t->fingers[f].down) {
            continue;
        }
        lv_coord_t x = (lv_coord_t) (x1 + t->fingers[f].x * (x2 - x1));
        lv_coord_t y = (lv_coord_t) (y1 + t->fingers[f].y * (y2 - y1));
        gt_fill(ctx, (lv_coord_t) (x - dot), (lv_coord_t) (y - dot), (lv_coord_t) (x + dot), (lv_coord_t) (y + dot),
                LV_RADIUS_CIRCLE, f == 0 ? GT_LIT : 0xF2C318, 0, 0);
    }
}

static void gt_draw(lv_event_t *e) {
    gamepad_tester_t *t = lv_event_get_user_data(e);
    lv_obj_t *canvas = lv_event_get_target(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t c;
    lv_obj_get_content_coords(canvas, &c);
    lv_coord_t w = lv_area_get_width(&c), h = lv_area_get_height(&c);
    const lv_font_t *font = lv_theme_get_font_small(canvas);
    const gt_labels_t *l = gt_labels();
#define GX(f) ((lv_coord_t) (c.x1 + (int32_t) w * (f) / 1000))
#define GY(f) ((lv_coord_t) (c.y1 + (int32_t) h * (f) / 1000))
    lv_coord_t r = (lv_coord_t) LV_MIN(w * 11 / 100, h * 15 / 100);
    lv_coord_t pill_h = (lv_coord_t) (lv_font_get_line_height(font) + LV_DPX(10));

    gt_trigger(t, ctx, GX(60), GY(20), GX(330), (lv_coord_t) (GY(20) + pill_h), SDL_CONTROLLER_AXIS_TRIGGERLEFT,
               l->l2, font);
    gt_trigger(t, ctx, GX(670), GY(20), GX(940), (lv_coord_t) (GY(20) + pill_h), SDL_CONTROLLER_AXIS_TRIGGERRIGHT,
               l->r2, font);
    lv_coord_t by = (lv_coord_t) (GY(20) + pill_h * 2);
    gt_pill(t, ctx, GX(195), by, (lv_coord_t) (w * 27 / 100), pill_h, SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
            l->l1, font);
    gt_pill(t, ctx, GX(805), by, (lv_coord_t) (w * 27 / 100), pill_h, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
            l->r1, font);

    lv_coord_t my = GY(330);
    lv_coord_t mw = (lv_coord_t) (w * 12 / 100);
    gt_pill(t, ctx, GX(370), my, mw, pill_h, SDL_CONTROLLER_BUTTON_BACK, l->back, font);
    gt_pill(t, ctx, GX(500), my, mw, pill_h, SDL_CONTROLLER_BUTTON_GUIDE, l->guide, font);
    gt_pill(t, ctx, GX(630), my, mw, pill_h, SDL_CONTROLLER_BUTTON_START, l->start, font);
#if SDL_VERSION_ATLEAST(2, 0, 14)
    /* Share on Xbox Series, mic mute on DualSense, capture on Switch Pro. */
    gt_pill(t, ctx, GX(500), (lv_coord_t) (my + pill_h * 5 / 4), mw, pill_h, SDL_CONTROLLER_BUTTON_MISC1,
            l->misc, font);
    if (t->has_touchpad) {
        gt_touchpad(t, ctx, GX(390), (lv_coord_t) (my + pill_h * 2), GX(610), GY(640));
    }
#endif

    gt_stick(t, ctx, GX(190), GY(470), r, SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_BUTTON_LEFTSTICK, font,
             l->l3);
    gt_faces(t, ctx, GX(810), GY(470), (lv_coord_t) (r * 8 / 10), font);
    gt_dpad(t, ctx, GX(330), GY(790), (lv_coord_t) (r * 6 / 10));
    gt_stick(t, ctx, GX(670), GY(790), r, SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_BUTTON_RIGHTSTICK, font,
             l->r3);

#if SDL_VERSION_ATLEAST(2, 0, 14)
    /* Paddles (Elite, DualSense Edge), only when the pad has them. */
    static const char *paddle_names[4] = {"P1", "P2", "P3", "P4"};
    for (int i = 0; i < 4; i++) {
        int button = SDL_CONTROLLER_BUTTON_PADDLE1 + i;
        if (t->pad != NULL && t->has_button[button]) {
            gt_pill(t, ctx, GX(380 + i * 80), GY(965), (lv_coord_t) (w * 7 / 100), pill_h, button,
                    paddle_names[i], font);
        }
    }
#endif
#undef GX
#undef GY
}

/* ---- settings list ---- */

static int gt_cycle(int value, int count, int step) {
    return ((value + (step ? step : 1)) % count + count) % count;
}

/* The connected pad the type row is for; NULL for all of them. */
static const app_gamepad_state_t *gt_type_pad(gamepad_tester_t *t) {
    app_input_t *input = gt_input();
    for (int i = 0; t->type_pad[0] != '\0' && i < app_input_get_max_gamepads(input); i++) {
        const app_gamepad_state_t *state = app_input_gamepad_state_by_index(input, i);
        if (state != NULL && strcmp(state->config_id, t->type_pad) == 0) {
            return state;
        }
    }
    t->type_pad[0] = '\0'; /* it was turned off */
    return NULL;
}

/* All controllers, then each connected one. */
static void gt_cycle_type_pad(gamepad_tester_t *t, int step) {
    app_input_t *input = gt_input();
    const app_gamepad_state_t *current = gt_type_pad(t);
    const app_gamepad_state_t *choices[GT_MAX_PADS + 1] = {NULL};
    int count = 1, selected = 0;
    for (int i = 0; i < app_input_get_max_gamepads(input) && count <= GT_MAX_PADS; i++) {
        const app_gamepad_state_t *state = app_input_gamepad_state_by_index(input, i);
        if (state == NULL) {
            continue;
        }
        if (state == current) {
            selected = count;
        }
        choices[count++] = state;
    }
    const app_gamepad_state_t *next = choices[gt_cycle(selected, count, step)];
    snprintf(t->type_pad, sizeof(t->type_pad), "%s", next != NULL ? next->config_id : "");
}

/* "#2 Pro Controller", the name cut short to fit the row. */
static const char *gt_pad_name(const app_gamepad_state_t *state, char *buf, size_t len) {
    const char *name = SDL_GameControllerName(state->controller);
    size_t max = 14, n = name != NULL ? strlen(name) : 0;
    if (n > max) {
        /* Not in the middle of a UTF-8 character. */
        for (n = max; n > 0 && ((unsigned char) name[n] & 0xC0) == 0x80; n--) {}
    }
    snprintf(buf, len, "#%d %.*s", state->gs_id + 1, (int) n, name != NULL ? name : "");
    return buf;
}

static const char *gt_type_value(gamepad_tester_t *t) {
    app_input_t *input = gt_input();
    const app_gamepad_state_t *pad = gt_type_pad(t);
    int type = pad != NULL ? settings_gamepad_type(app_configuration, pad->config_id)
                           : app_configuration->gamepad_type;
    for (int i = 0; pad == NULL && i < app_input_get_max_gamepads(input); i++) {
        const app_gamepad_state_t *state = app_input_gamepad_state_by_index(input, i);
        if (state != NULL && settings_gamepad_type(app_configuration, state->config_id) != type) {
            return t->s_mixed;
        }
    }
    switch (type) {
        case GAMEPAD_TYPE_XBOX:
            return t->s_xbox;
        case GAMEPAD_TYPE_PLAYSTATION:
            return t->s_playstation;
        case GAMEPAD_TYPE_NINTENDO:
            return t->s_nintendo;
        default:
            return t->s_auto;
    }
}

static const char *gt_row_value(gamepad_tester_t *t, int row, char *buf, size_t len) {
    switch (row) {
        case GT_ROW_TEST:
            return t->s_start_test;
        case GT_ROW_LAYOUT:
            if (app_configuration->controller_layout == CONTROLLER_LAYOUT_AUTO) {
                snprintf(buf, len, "%s (%s)", t->s_auto, gt_family_name(t));
                return buf;
            }
            return gt_family_name(t);
        case GT_ROW_PAD: {
            const app_gamepad_state_t *pad = gt_type_pad(t);
            return pad != NULL ? gt_pad_name(pad, buf, len) : t->s_all_pads;
        }
        case GT_ROW_TYPE:
            return gt_type_value(t);
        case GT_ROW_SWAP:
            return app_configuration->swap_abxy ? t->s_on : t->s_off;
        case GT_ROW_DEADZONE:
            snprintf(buf, len, "%d%%", app_configuration->stick_deadzone);
            return buf;
        case GT_ROW_BATTERY:
            return app_configuration->report_gamepad_battery ? t->s_on : t->s_off;
#if TARGET_WEBOS
        case GT_ROW_DS_AUDIO:
            return app_configuration->dualsense_audio ? t->s_on : t->s_off;
#endif
        default:
            return "";
    }
}

static void gt_refresh_rows(gamepad_tester_t *t) {
    char buf[64];
    for (int i = 0; i < GT_ROW_COUNT; i++) {
        const char *value = gt_row_value(t, i, buf, sizeof(buf));
        if (i == GT_ROW_TEST) {
            lv_label_set_text(t->row_values[i], value);
        } else {
            lv_label_set_text_fmt(t->row_values[i], "<  %s  >", value);
        }
        bool sel = i == t->selected && !t->testing;
        lv_obj_set_style_bg_opa(t->rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_opa(t->rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

/* The hints spell out bumper and trigger names, so they follow the layout by hand. */
static void gt_refresh_hints(gamepad_tester_t *t) {
    const gt_labels_t *l = gt_labels();
    lv_label_set_text_fmt(t->rumble_hint, "+ %s: %s", l->r1, t->s_hint_rumble);
    lv_label_set_text_fmt(t->trigger_hint, "%s + %s: %s", l->l2, l->r2, t->s_hint_trigger);
}

static void gt_select(gamepad_tester_t *t, int row) {
    t->selected = row;
    gt_refresh_rows(t);
}

/* step: -1 Left, +1 Right, 0 A. */
static void gt_change(gamepad_tester_t *t, int step) {
    switch (t->selected) {
        case GT_ROW_TEST:
            if (step == 0) {
                gt_set_testing(t, true);
            }
            return;
        case GT_ROW_LAYOUT:
            app_configuration->controller_layout = gt_cycle(app_configuration->controller_layout,
                                                            CONTROLLER_LAYOUT_COUNT, step);
            button_hint_refresh_all();
            break;
        case GT_ROW_PAD:
            gt_cycle_type_pad(t, step);
            break;
        case GT_ROW_TYPE: {
            const app_gamepad_state_t *pad = gt_type_pad(t);
            const char *id = pad != NULL ? pad->config_id : NULL;
            int type = id != NULL ? settings_gamepad_type(app_configuration, id) : app_configuration->gamepad_type;
            app_input_set_gamepad_type(gt_input(), id, gt_cycle(type, GAMEPAD_TYPE_COUNT, step));
            break;
        }
        case GT_ROW_SWAP:
            app_configuration->swap_abxy = !app_configuration->swap_abxy;
            button_hint_refresh_all();
            break;
        case GT_ROW_DEADZONE: {
            int dz = app_configuration->stick_deadzone + (step ? step : 1);
            app_configuration->stick_deadzone = dz < 0 ? 20 : dz > 20 ? 0 : dz;
            break;
        }
        case GT_ROW_BATTERY:
            app_configuration->report_gamepad_battery = !app_configuration->report_gamepad_battery;
            break;
#if TARGET_WEBOS
        case GT_ROW_DS_AUDIO:
            app_configuration->dualsense_audio = !app_configuration->dualsense_audio;
            app_input_dualsense_setting_changed(&global->input);
            break;
#endif
        default:
            break;
    }
    gt_refresh_rows(t);
    t->info_text[0] = '\0'; /* layout and ABXY show in the info text */
    lv_obj_invalidate(t->canvas);
}

static void gt_set_testing(gamepad_tester_t *t, bool testing) {
    t->testing = testing;
    t->exit_hold_since = 0;
    lv_bar_set_value(t->exit_bar, 0, LV_ANIM_OFF);
    if (testing) {
        lv_obj_add_flag(t->settings_hints, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(t->test_hints, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(t->exit_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(t->test_banner, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(t->result, "");
    } else {
        lv_obj_clear_flag(t->settings_hints, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(t->test_hints, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(t->exit_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(t->test_banner, LV_OBJ_FLAG_HIDDEN);
#if SDL_VERSION_ATLEAST(2, 0, 9)
        if (t->pad != NULL && t->rumbling) {
            SDL_GameControllerRumble(t->pad, 0, 0, 0);
        }
#endif
        t->rumbling = false;
    }
    gt_refresh_rows(t);
}

static lv_obj_t *gt_row(gamepad_tester_t *t, lv_obj_t *parent, int index, const lv_font_t *font) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(row, LV_DPX(12), 0);
    lv_obj_set_style_pad_ver(row, LV_DPX(4), 0);
    lv_obj_set_style_radius(row, LV_DPX(8), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(GT_PART), 0);
    lv_obj_set_style_border_color(row, lv_color_hex(GT_LIT), 0);
    lv_obj_set_style_border_width(row, LV_DPX(2), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(row);
    lv_obj_set_style_text_font(title, font, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(GT_TEXT), 0);
    lv_label_set_text(title, t->s_row_titles[index]);
    lv_obj_set_flex_grow(title, 1);

    lv_obj_t *value = lv_label_create(row);
    lv_obj_set_style_text_font(value, font, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(index == GT_ROW_TEST ? GT_LIT : GT_TEXT), 0);
    t->rows[index] = row;
    t->row_values[index] = value;
    return row;
}

/* ---- lifecycle ---- */

static void gt_key(lv_event_t *e) {
    gamepad_tester_t *t = lv_event_get_user_data(e);
    if (lv_event_get_code(e) != LV_EVENT_KEY) {
        return;
    }
    uint32_t key = lv_event_get_key(e);
    if (t->testing) {
        /* Back from the remote or a keyboard stops the test at once. From the pad it must be
         * held (gt_tick), since pressing it is part of the test. */
        if (key == LV_KEY_ESC && (t->pad == NULL || !t->buttons[gt_exit_button()])) {
            gt_set_testing(t, false);
        }
        return;
    }
    switch (key) {
        case LV_KEY_ESC:
            gt_close(t);
            break;
        case LV_KEY_UP:
            gt_select(t, (t->selected + GT_ROW_COUNT - 1) % GT_ROW_COUNT);
            break;
        case LV_KEY_DOWN:
            gt_select(t, (t->selected + 1) % GT_ROW_COUNT);
            break;
        case LV_KEY_LEFT:
            gt_change(t, -1);
            break;
        case LV_KEY_RIGHT:
            gt_change(t, 1);
            break;
        case LV_KEY_ENTER:
            gt_change(t, 0);
            break;
        default:
            break;
    }
}

static void gt_deleted(lv_event_t *e) {
    gamepad_tester_t *t = lv_event_get_user_data(e);
    if (t->timer != NULL) {
        lv_timer_del(t->timer);
    }
    gt_release_pad(t);
    if (global != NULL) {
        app_input_remove_modal_group(&global->ui.input, t->group);
    }
    lv_group_del(t->group);
    if (g_tester == t) {
        g_tester = NULL;
    }
    free(t);
}

static lv_obj_t *gt_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_label_set_text(label, "");
    return label;
}

static void gt_strings(gamepad_tester_t *t) {
    t->s_title = locstr("Gamepad settings");
    t->s_row_titles[GT_ROW_TEST] = locstr("Button test");
    t->s_row_titles[GT_ROW_LAYOUT] = locstr("Controller layout");
    t->s_row_titles[GT_ROW_PAD] = locstr("Controller");
    t->s_row_titles[GT_ROW_TYPE] = locstr("Controller type sent to the PC");
    t->s_row_titles[GT_ROW_SWAP] = locstr("Swap ABXY buttons");
    t->s_row_titles[GT_ROW_DEADZONE] = locstr("Analog stick deadzone");
    t->s_row_titles[GT_ROW_BATTERY] = locstr("Report battery to host");
#if TARGET_WEBOS
    t->s_row_titles[GT_ROW_DS_AUDIO] = locstr("DualSense features");
#endif
    t->s_on = locstr("On");
    t->s_off = locstr("Off");
    t->s_auto = locstr("Automatic");
    t->s_nintendo = "Nintendo";
    t->s_all_pads = locstr("All controllers");
    t->s_mixed = locstr("Different");
    t->s_start_test = locstr("Test all buttons");
    t->s_testing = locstr("Testing: every button goes to the test. Hold B for a second to stop.");
    t->s_hint_change = locstr("Change");
    t->s_hint_back = locstr("Back");
    t->s_hint_stop = locstr("Hold to stop the test");
    t->s_no_pad = locstr("No gamepad connected. Connect one, or press a button on it.");
    t->s_yes = locstr("yes");
    t->s_no = locstr("no");
    t->s_model = locstr("Model");
    t->s_battery = locstr("Battery");
    t->s_layout = locstr("Layout");
    t->s_rumble = locstr("Rumble");
    t->s_trigger_rumble = locstr("Trigger rumble");
    t->s_led = locstr("Light bar");
    t->s_gyro = locstr("Gyroscope");
    t->s_accel = locstr("Accelerometer");
    t->s_touchpad = locstr("Touchpad");
    t->s_rumble_sent = locstr("Rumble sent. If nothing moved, the pad ignored it.");
    t->s_rumble_refused = locstr("SDL refused the rumble");
    t->s_trigger_sent = locstr("Trigger rumble sent.");
    t->s_trigger_unsupported = locstr("This gamepad has no trigger rumble.");
    t->s_hint_rumble = locstr("Rumble");
    t->s_hint_trigger = locstr("trigger rumble");
    t->s_hint_exit = locstr("Hold to exit");
    t->s_swapped = locstr("ABXY swapped");
    t->s_not_swapped = locstr("ABXY as printed");
    t->s_xbox = "Xbox";
    t->s_playstation = "PlayStation";
    t->s_wired = locstr("wired");
    t->s_unknown = locstr("unknown");
    t->s_battery_levels[0] = locstr("empty");
    t->s_battery_levels[1] = locstr("low");
    t->s_battery_levels[2] = locstr("medium");
    t->s_battery_levels[3] = locstr("full");
}

void gamepad_tester_open(void) {
    if (g_tester != NULL || global == NULL) {
        return;
    }
    gamepad_tester_t *t = calloc(1, sizeof(gamepad_tester_t));
    if (t == NULL) {
        return;
    }
    g_tester = t;
    t->pad_id = -1;
    for (int i = 0; i < GT_MAX_PADS; i++) {
        t->snaps[i].id = -1;
    }
    gt_strings(t);

    lv_obj_t *parent = lv_layer_top();
    const lv_font_t *font = lv_theme_get_font_normal(parent);
    const lv_font_t *small = lv_theme_get_font_small(parent);

    lv_obj_t *root = lv_obj_create(parent);
    t->root = root;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root, lv_color_hex(GT_BG), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, LV_DPX(24), 0);
    lv_obj_set_style_pad_row(root, LV_DPX(10), 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(root, gt_deleted, LV_EVENT_DELETE, t);

    t->title = lv_label_create(root);
    lv_obj_set_style_text_font(t->title, lv_theme_get_font_large(parent), 0);
    lv_obj_set_style_text_color(t->title, lv_color_hex(GT_TEXT), 0);
    lv_label_set_text(t->title, t->s_title);

    lv_obj_t *body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, LV_DPX(24), 0);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);

    t->canvas = lv_obj_create(body);
    lv_obj_remove_style_all(t->canvas);
    lv_obj_set_height(t->canvas, LV_PCT(100));
    lv_obj_set_flex_grow(t->canvas, 64);
    lv_obj_set_style_bg_color(t->canvas, lv_color_hex(0x161920), 0);
    lv_obj_set_style_bg_opa(t->canvas, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t->canvas, LV_DPX(16), 0);
    lv_obj_set_style_pad_all(t->canvas, LV_DPX(16), 0);
    lv_obj_clear_flag(t->canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(t->canvas, gt_draw, LV_EVENT_DRAW_MAIN, t);

    lv_obj_t *side = lv_obj_create(body);
    lv_obj_remove_style_all(side);
    lv_obj_set_height(side, LV_PCT(100));
    lv_obj_set_flex_grow(side, 36);
    lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(side, LV_DPX(6), 0);
    lv_obj_add_flag(side, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(side, LV_SCROLLBAR_MODE_OFF);

    for (int i = 0; i < GT_ROW_COUNT; i++) {
        gt_row(t, side, i, small);
    }
    t->test_banner = gt_label(side, small, 0xF2C318);
    lv_label_set_text(t->test_banner, t->s_testing);
    lv_obj_add_flag(t->test_banner, LV_OBJ_FLAG_HIDDEN);

    t->info = gt_label(side, small, GT_TEXT);
    t->values = gt_label(side, small, GT_DIM);
    t->result = gt_label(side, small, 0xF2C318);

    lv_obj_t *footer = lv_obj_create(root);
    lv_obj_remove_style_all(footer);
    lv_obj_set_size(footer, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(footer, LV_OBJ_FLAG_SCROLLABLE);

    t->settings_hints = button_hint_bar_create(footer);
    button_hint_bar_add(t->settings_hints, UI_BUTTON_A, t->s_hint_change);
    button_hint_bar_add(t->settings_hints, UI_BUTTON_B, t->s_hint_back);

    lv_obj_t *hints = button_hint_bar_create(footer);
    t->test_hints = hints;
    t->rumble_hint = button_hint_bar_add(hints, UI_BUTTON_LB, "");
    t->trigger_hint = gt_label(hints, small, 0xC8CCD4);
    lv_obj_set_width(t->trigger_hint, LV_SIZE_CONTENT);
    t->shown_family = button_hint_family();
    t->shown_mask = app_input_gamepads_mask(gt_input());
    gt_refresh_hints(t);
    button_hint_bar_add(hints, UI_BUTTON_B, t->s_hint_stop);
    lv_obj_add_flag(hints, LV_OBJ_FLAG_HIDDEN);

    t->exit_bar = lv_bar_create(footer);
    lv_obj_set_size(t->exit_bar, LV_DPX(160), LV_DPX(8));
    lv_bar_set_range(t->exit_bar, 0, GT_EXIT_HOLD_MS);
    lv_bar_set_value(t->exit_bar, 0, LV_ANIM_OFF);
    lv_obj_add_flag(t->exit_bar, LV_OBJ_FLAG_HIDDEN);
    gt_refresh_rows(t);

    /* Its own group on top of the modal stack: no button reaches the settings underneath. */
    t->group = lv_group_create();
    lv_group_add_obj(t->group, root);
    lv_obj_add_event_cb(root, gt_key, LV_EVENT_KEY, t);
    app_input_push_modal_group(&global->ui.input, t->group);
    lv_group_focus_obj(root);

    t->timer = lv_timer_create(gt_tick, GT_TICK_MS, t);
    gt_tick(t->timer);
}
