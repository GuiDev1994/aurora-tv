#pragma once

#include "lvgl.h"

/** What a controller button does in the UI. The cap shows the Xbox letter for it, which swaps
 *  with Settings → Input → "Swap ABXY" (Nintendo layout). */
typedef enum ui_button_t {
    UI_BUTTON_A,
    UI_BUTTON_B,
    UI_BUTTON_X,
    UI_BUTTON_Y,
    UI_BUTTON_LB,
    UI_BUTTON_RB,
} ui_button_t;

/* The LVGL keys those buttons arrive as (lv_drv_sdl_key.c read_event). A is LV_KEY_ENTER and
 * B is LV_KEY_ESC / LV_EVENT_CANCEL. Home/End were picked for the bumpers because widgets that
 * do not know them ignore them, and a text area only moves its cursor. */
#define UI_KEY_X LV_KEY_DEL
#define UI_KEY_Y LV_KEY_BACKSPACE
#define UI_KEY_LB LV_KEY_HOME
#define UI_KEY_RB LV_KEY_END

/** A round Xbox face-button cap (A green, B red, X blue, Y yellow) or an LB/RB bumper cap. */
lv_obj_t *button_hint_cap(lv_obj_t *parent, ui_button_t button);

/** A row of "cap + label" hints, for the bottom of a screen or panel. */
lv_obj_t *button_hint_bar_create(lv_obj_t *parent);

void button_hint_bar_add(lv_obj_t *bar, ui_button_t button, const char *label);
