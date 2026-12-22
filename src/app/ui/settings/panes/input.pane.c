#include "app.h"
#include "config.h"

#include "pref_obj.h"

#include "input/input_gamepad.h"
#include "util/i18n.h"
#include "ui/common/button_hint.h"
#include "ui/common/gamepad_tester.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct input_pane_t {
    lv_fragment_t base;

    lv_obj_t *absmouse_toggle;

    pref_dropdown_int_entry_t touchpad_mode_entries[2];
    pref_dropdown_int_entry_t keyboard_layout_entries[KEYBOARD_LAYOUT_COUNT];
    lv_obj_t *touchpad_speed_label;
} input_pane_t;

static lv_obj_t *create_obj(lv_fragment_t *self, lv_obj_t *view);

static void pane_ctor(lv_fragment_t *self, void *args);

static void on_touchpad_speed_changed(lv_event_t *e);

static void update_touchpad_speed_label(input_pane_t *pane);

#if FEATURE_INPUT_EVMOUSE
static void hwmouse_state_update_cb(lv_event_t *e);

static void hwmouse_state_update(input_pane_t *pane);
#endif

static void on_gamepad_tester_clicked(lv_event_t *e);

const lv_fragment_class_t settings_pane_input_cls = {
        .constructor_cb = pane_ctor,
        .create_obj_cb = create_obj,
        .instance_size = sizeof(input_pane_t),
};

static void pane_ctor(lv_fragment_t *self, void *args) {
    (void) self;
    (void) args;
}

static lv_obj_t *create_obj(lv_fragment_t *self, lv_obj_t *container) {
    input_pane_t *pane = (input_pane_t *) self;
    lv_obj_t *view = pref_pane_container(container);
    lv_obj_set_layout(view, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(view, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(view, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    pane->touchpad_mode_entries[0] = (pref_dropdown_int_entry_t) {
            locstr("Send as touchpad"), TOUCHPAD_MODE_NATIVE, true};
    pane->touchpad_mode_entries[1] = (pref_dropdown_int_entry_t) {
            locstr("Send as mouse"), TOUCHPAD_MODE_MOUSE, false};
    pane->keyboard_layout_entries[0] = (pref_dropdown_int_entry_t) {
            locstr("English (US)"), KEYBOARD_LAYOUT_US, true};
    pane->keyboard_layout_entries[1] = (pref_dropdown_int_entry_t) {
            locstr("Portuguese (Brazil, ABNT2)"), KEYBOARD_LAYOUT_ABNT2, false};

    lv_obj_t *tester_btn = lv_btn_create(view);
    pref_style_full_button(tester_btn);
    lv_obj_t *tester_lbl = lv_label_create(tester_btn);
    lv_label_set_text(tester_lbl, locstr("Gamepad settings"));
    lv_obj_center(tester_lbl);
    lv_obj_add_event_cb(tester_btn, on_gamepad_tester_clicked, LV_EVENT_CLICKED, NULL);
    pref_desc_label(view, locstr("Controller layout, the controller type the PC sees, ABXY, deadzone, and a "
                                 "live test of every button, stick, trigger, sensor and rumble."), false);

    pref_checkbox(view, locstr("View-only mode"), &app_configuration->viewonly, false);
    pref_checkbox(view, locstr("Capture system keys"), &app_configuration->syskey_capture, false);

    lv_obj_t *layout_row = pref_focus_row(view, locstr("On-screen keyboard layout"));
    lv_obj_t *layout_dropdown = pref_dropdown_int(layout_row, pane->keyboard_layout_entries, KEYBOARD_LAYOUT_COUNT,
                                                  &app_configuration->keyboard_layout, NULL);
    pref_style_inline_control(layout_dropdown);
    pref_row_bind_control(layout_row, layout_dropdown);
    char layout_desc[256];
    snprintf(layout_desc, sizeof(layout_desc),
             locstr("Pick the layout your PC uses. Keys are sent by position, so the PC's layout "
                    "decides the character. %s switches it inside the keyboard too."),
             button_hint_name(UI_BUTTON_RB));
    pref_desc_label(view, layout_desc, false);
#if TARGET_WEBOS
    pref_checkbox(view, locstr("Send Home button to the computer"), &app_configuration->home_key_to_host, false);
    pref_desc_label(view, locstr("On: the remote's Home button works as the Windows Home key during a stream. "
                                 "Off: it opens the TV home screen."), false);
    pref_checkbox(view, locstr("Block LG Gaming Portal while streaming"), &app_configuration->block_tv_app_keys,
                  false);
    pref_desc_label(view, locstr("Stops the gamepad View button from opening the Gaming Portal (webOS 26). "
                                 "The remote's Settings and \"...\" buttons also stop working during the stream."),
                    false);
#endif

    pref_header(view, locstr("Mouse"));

#if FEATURE_INPUT_EVMOUSE
    lv_obj_t *hwmouse_toggle = pref_checkbox(view, locstr("Use mouse hardware"),
                                             &app_configuration->hardware_mouse, false);
    lv_obj_add_event_cb(hwmouse_toggle, hwmouse_state_update_cb, LV_EVENT_VALUE_CHANGED, pane);
#endif

    pane->absmouse_toggle = pref_checkbox(view, locstr("Absolute mouse mode"),
                                          &app_configuration->absmouse, false);

    pref_checkbox(view, locstr("Virtual mouse"), &app_configuration->virtual_mouse, false);

    pref_header(view, locstr("Gamepad touchpad"));

    lv_obj_t *mode_row = pref_focus_row(view, locstr("Mode"));
    lv_obj_t *mode_dropdown = pref_dropdown_int(mode_row, pane->touchpad_mode_entries,
                                                sizeof(pane->touchpad_mode_entries) /
                                                        sizeof(*pane->touchpad_mode_entries),
                                                &app_configuration->touchpad_mode, NULL);
    pref_style_inline_control(mode_dropdown);
    pref_row_bind_control(mode_row, mode_dropdown);

    lv_obj_t *speed_row = pref_focus_row(view, locstr("Pointer speed"));
    pane->touchpad_speed_label = lv_obj_get_child(speed_row, 0);
    lv_obj_t *sensitivity_slider = pref_slider(speed_row, &app_configuration->touchpad_speed,
                                               TOUCHPAD_SPEED_MIN,
                                               TOUCHPAD_SPEED_MAX, 5);
    pref_style_inline_control(sensitivity_slider);
    pref_row_bind_control(speed_row, sensitivity_slider);
    lv_obj_add_event_cb(sensitivity_slider, on_touchpad_speed_changed,
                        LV_EVENT_VALUE_CHANGED, pane);

    pref_checkbox(view, locstr("Multi-touch gestures"),
                  &app_configuration->touchpad_multitouch, false);
    pref_checkbox(view, locstr("Natural scrolling"),
                  &app_configuration->touchpad_natural_scroll, false);

#if FEATURE_INPUT_EVMOUSE
    hwmouse_state_update(pane);
#endif
    update_touchpad_speed_label(pane);
    return view;
}

static void on_touchpad_speed_changed(lv_event_t *e) {
    input_pane_t *pane = lv_event_get_user_data(e);
    update_touchpad_speed_label(pane);
}

static void update_touchpad_speed_label(input_pane_t *pane) {
    lv_label_set_text_fmt(pane->touchpad_speed_label, "%s - %d%%",
                          locstr("Pointer speed"), app_configuration->touchpad_speed);
}

#if FEATURE_INPUT_EVMOUSE
static void hwmouse_state_update_cb(lv_event_t *e) {
    hwmouse_state_update((input_pane_t *) lv_event_get_user_data(e));
}

static void hwmouse_state_update(input_pane_t *pane) {
    if (app_configuration->hardware_mouse) {
        lv_obj_add_state(pane->absmouse_toggle, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(pane->absmouse_toggle, LV_STATE_DISABLED);
    }
}
#endif

static void on_gamepad_tester_clicked(lv_event_t *e) {
    (void) e;
    gamepad_tester_open();
}
