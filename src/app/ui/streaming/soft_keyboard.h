#pragma once

#include <lvgl.h>
#include <stdbool.h>

typedef struct stream_input_t stream_input_t;
typedef struct session_t session_t;

/* Controller buttons the keyboard takes directly (ProsperoLight's bindings, Xbox names):
 * X deletes, Y latches Shift, LB types a space, Start sends Enter, RB switches the layout.
 * A types the selected key and B closes; those reach it as LVGL keys. */
typedef enum {
    SOFT_KBD_GP_BACKSPACE = 1,
    SOFT_KBD_GP_SPACE,
    SOFT_KBD_GP_ENTER,
    SOFT_KBD_GP_SHIFT,
    SOFT_KBD_GP_LAYOUT,
} soft_kbd_gp_action_t;

/** Create and show the full-size keyboard (US or ABNT2, Settings → Input). */
lv_obj_t *soft_keyboard_create(lv_obj_t *parent, session_t *session,
                               void (*on_close_cb)(void *userdata), void *userdata);

/** The keyboard's focus group: pass it to app_input_set_group when it opens. */
lv_group_t *soft_keyboard_get_group(lv_obj_t *keyboard_container);

/** Focus the keys (for gamepad navigation). */
void soft_keyboard_focus_keys(lv_obj_t *keyboard_container);

/**
 * A controller button while the keyboard is open. Keys follow pressed/released, so holding
 * X or LB repeats on the PC like a held key. Returns true if the action was handled.
 */
bool soft_keyboard_gamepad_shortcut(soft_kbd_gp_action_t action, bool pressed);

/** Closes the keyboard from the next LVGL timer pass (the close deletes the widget). */
void soft_keyboard_request_close(void);
