#pragma once

#include "lvgl.h"

/** What a controller button does in the UI. The cap shows the Xbox, PlayStation or Nintendo icon
 *  for it (Settings → "Controller layout", which follows the controller in use by default), and
 *  the face buttons swap with Settings → Input → "Swap ABXY". */
typedef enum ui_button_t {
    UI_BUTTON_A,
    UI_BUTTON_B,
    UI_BUTTON_X,
    UI_BUTTON_Y,
    UI_BUTTON_LB,
    UI_BUTTON_RB,
    UI_BUTTON_START,
} ui_button_t;

/* The LVGL keys those buttons arrive as (lv_drv_sdl_key.c read_event). A is LV_KEY_ENTER and
 * B is LV_KEY_ESC / LV_EVENT_CANCEL. Home/End were picked for the bumpers because widgets that
 * do not know them ignore them, and a text area only moves its cursor. */
#define UI_KEY_X LV_KEY_DEL
#define UI_KEY_Y LV_KEY_BACKSPACE
#define UI_KEY_LB LV_KEY_HOME
#define UI_KEY_RB LV_KEY_END

/** A face-button cap (Xbox: A green, B red, X blue, Y yellow; PlayStation: cross, circle,
 *  square, triangle; Nintendo: white letters) or a bumper / Start cap. It draws itself from the current settings, so
 *  button_hint_refresh_all() is enough after "Controller layout" or "Swap ABXY" changes. */
lv_obj_t *button_hint_cap(lv_obj_t *parent, ui_button_t button);

/** The button's name in the current layout, for text: "LB" / "L1" / "L", "Start" / "Options" / "+".
 *  Face buttons give their letter or PlayStation name ("Cross"). */
const char *button_hint_name(ui_button_t button);

/** Redraws every cap on screen after the layout settings changed. */
void button_hint_refresh_all(void);

/** Redraws the caps only if the controller in use changed what they show. */
void button_hint_sync(void);

/** A row of "cap + label" hints, for the bottom of a screen or panel. */
lv_obj_t *button_hint_bar_create(lv_obj_t *parent);

void button_hint_bar_add(lv_obj_t *bar, ui_button_t button, const char *label);
