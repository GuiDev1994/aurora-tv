#include "app.h"
#include "config.h"

#include "pref_obj.h"

#include "input/input_gamepad.h"
#include "util/i18n.h"
#include "ui/common/button_hint.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct input_pane_t {
    lv_fragment_t base;

    lv_obj_t *absmouse_toggle;
    lv_obj_t *deadzone_label;
    lv_obj_t *deadzone_slider;
    lv_obj_t *swap_abxy_toggle;

    pref_dropdown_int_entry_t touchpad_mode_entries[2];
    pref_dropdown_int_entry_t keyboard_layout_entries[KEYBOARD_LAYOUT_COUNT];
    lv_obj_t *touchpad_speed_label;

    lv_obj_t *gamepad_report_label;
    lv_obj_t *gamepad_test_result;
} input_pane_t;

static lv_obj_t *create_obj(lv_fragment_t *self, lv_obj_t *view);

static void pane_ctor(lv_fragment_t *self, void *args);

static void on_touchpad_speed_changed(lv_event_t *e);

static void update_touchpad_speed_label(input_pane_t *pane);

#if FEATURE_INPUT_EVMOUSE
static void hwmouse_state_update_cb(lv_event_t *e);

static void hwmouse_state_update(input_pane_t *pane);
#endif

static void update_deadzone_label(input_pane_t *pane);

static void on_deadzone_changed(lv_event_t *e);

static void gamepad_report_update(input_pane_t *pane);

static void on_gamepad_refresh_clicked(lv_event_t *e);

static void on_gamepad_rumble_clicked(lv_event_t *e);

const lv_fragment_class_t settings_pane_input_cls = {
        .constructor_cb = pane_ctor,
        .create_obj_cb = create_obj,
        .instance_size = sizeof(input_pane_t),
};

static void pane_ctor(lv_fragment_t *self, void *args) {
    (void) self;
    (void) args;
}

static void swap_abxy_changed_cb(lv_event_t *e) {
    LV_UNUSED(e);
    button_hint_refresh_all();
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

    pref_header(view, locstr("Gamepad"));

    lv_obj_t *dz_row = pref_focus_row(view, locstr("Analog stick deadzone"));
    pane->deadzone_label = lv_obj_get_child(dz_row, 0);
    pane->deadzone_slider = pref_slider(dz_row, &app_configuration->stick_deadzone, 0, 20, 1);
    pref_style_inline_control(pane->deadzone_slider);
    pref_row_bind_control(dz_row, pane->deadzone_slider);
    lv_obj_add_event_cb(pane->deadzone_slider, on_deadzone_changed, LV_EVENT_VALUE_CHANGED, pane);

    pref_checkbox(view, locstr("Virtual mouse"), &app_configuration->virtual_mouse, false);
    pane->swap_abxy_toggle = pref_checkbox(view, locstr("Swap ABXY buttons"), &app_configuration->swap_abxy, false);
    lv_obj_add_event_cb(pane->swap_abxy_toggle, swap_abxy_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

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

    pref_header(view, locstr("Controller"));
    pref_checkbox(view, locstr("Report battery to host"), &app_configuration->report_gamepad_battery, false);
#if TARGET_WEBOS
    pref_checkbox(view, locstr("DualSense haptics and speaker"), &app_configuration->dualsense_audio, false);
    pref_desc_label(view, locstr("Waveform haptics and controller speaker audio from Vibepollo, for a DualSense "
                                 "on a USB cable or Bluetooth. Reconnect the controller after changing this."),
                    false);
#endif

    pref_header(view, locstr("Gamepad test"));
    pane->gamepad_report_label = pref_desc_label(view, NULL, false);

    lv_obj_t *refresh_btn = lv_btn_create(view);
    pref_style_full_button(refresh_btn);
    lv_obj_t *refresh_lbl = lv_label_create(refresh_btn);
    lv_label_set_text(refresh_lbl, locstr("Detect connected gamepads"));
    lv_obj_center(refresh_lbl);
    lv_obj_add_event_cb(refresh_btn, on_gamepad_refresh_clicked, LV_EVENT_CLICKED, pane);

    lv_obj_t *rumble_btn = lv_btn_create(view);
    pref_style_full_button(rumble_btn);
    lv_obj_t *rumble_lbl = lv_label_create(rumble_btn);
    lv_label_set_text(rumble_lbl, locstr("Test rumble"));
    lv_obj_center(rumble_lbl);
    lv_obj_add_event_cb(rumble_btn, on_gamepad_rumble_clicked, LV_EVENT_CLICKED, pane);

    pane->gamepad_test_result = pref_desc_label(view, NULL, false);

    gamepad_report_update(pane);

#if FEATURE_INPUT_EVMOUSE
    hwmouse_state_update(pane);
#endif
    update_deadzone_label(pane);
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

static void update_deadzone_label(input_pane_t *pane) {
    lv_label_set_text_fmt(pane->deadzone_label, "%s - %d", locstr("Analog stick deadzone"),
                          app_configuration->stick_deadzone);
}

static void on_deadzone_changed(lv_event_t *e) {
    input_pane_t *pane = (input_pane_t *) lv_event_get_user_data(e);
    update_deadzone_label(pane);
}

static const char *gamepad_type_name(SDL_GameController *controller) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
    switch (SDL_GameControllerGetType(controller)) {
        case SDL_CONTROLLER_TYPE_XBOX360:
            return "Xbox 360";
        case SDL_CONTROLLER_TYPE_XBOXONE:
            return "Xbox One";
        case SDL_CONTROLLER_TYPE_PS3:
            return "PlayStation 3";
        case SDL_CONTROLLER_TYPE_PS4:
            return "DualShock 4";
#if SDL_VERSION_ATLEAST(2, 0, 14)
        case SDL_CONTROLLER_TYPE_PS5:
            return "DualSense";
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            return "Joy-Con (L)";
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            return "Joy-Con (R)";
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            return "Joy-Con pair";
#endif
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
            return "Switch Pro";
#if SDL_VERSION_ATLEAST(2, 0, 14)
        case SDL_CONTROLLER_TYPE_VIRTUAL:
            return "virtual";
#endif
        default:
            return "unrecognised";
    }
#else
    (void) controller;
    return "unknown";
#endif
}

static void gamepad_report_update(input_pane_t *pane) {
    char report[768];
    report[0] = '\0';
    size_t used = 0;
    int found = 0;
    app_input_t *input = global != NULL ? &global->input : NULL;
    short max_pads = input != NULL ? app_input_get_max_gamepads(input) : 0;

    for (short i = 0; i < max_pads && used + 1 < sizeof(report); i++) {
        app_gamepad_state_t *state = &input->gamepads[i];
        SDL_GameController *controller = state->controller;
        if (controller == NULL) {
            continue;
        }
        found++;
        const char *name = SDL_GameControllerName(controller);
        const char *path = NULL;
        const char *writable = locstr("unknown");
#if SDL_VERSION_ATLEAST(2, 24, 0)
        path = SDL_JoystickPath(SDL_GameControllerGetJoystick(controller));
        if (path != NULL) {
            writable = access(path, W_OK) == 0 ? locstr("writable") : locstr("READ-ONLY");
        }
#endif
        int rumble = 0;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        rumble = SDL_GameControllerHasRumble(controller) ? 1 : 0;
#endif
        int written = snprintf(report + used, sizeof(report) - used,
                               "#%d %s\n    %s: %s\n    %s: %s (%s)\n    %s: %s\n",
                               state->gs_id, name != NULL ? name : "?",
                               locstr("Model"), gamepad_type_name(controller),
                               locstr("Device"), path != NULL ? path : "?", writable,
                               locstr("Rumble"), rumble ? locstr("supported") : locstr("not supported"));
        if (written < 0) {
            break;
        }
        if ((size_t) written >= sizeof(report) - used) {
            used = sizeof(report) - 1;
            break;
        }
        used += (size_t) written;
    }
    if (found == 0) {
        lv_label_set_text(pane->gamepad_report_label, locstr("No gamepad connected."));
    } else {
        lv_label_set_text(pane->gamepad_report_label, report);
    }
}

static void on_gamepad_refresh_clicked(lv_event_t *e) {
    input_pane_t *pane = (input_pane_t *) lv_event_get_user_data(e);
    gamepad_report_update(pane);
    lv_label_set_text(pane->gamepad_test_result, "");
}

static void on_gamepad_rumble_clicked(lv_event_t *e) {
    input_pane_t *pane = (input_pane_t *) lv_event_get_user_data(e);
    app_input_t *input = global != NULL ? &global->input : NULL;
    short max_pads = input != NULL ? app_input_get_max_gamepads(input) : 0;

    for (short i = 0; i < max_pads; i++) {
        SDL_GameController *controller = input->gamepads[i].controller;
        if (controller == NULL) {
            continue;
        }
#if SDL_VERSION_ATLEAST(2, 0, 9)
        if (SDL_GameControllerRumble(controller, 0xC000, 0xC000, 1000) == 0) {
            lv_label_set_text(pane->gamepad_test_result,
                              locstr("Rumble sent. If nothing moved, the pad ignored it."));
        } else {
            lv_label_set_text_fmt(pane->gamepad_test_result, "%s: %s",
                                  locstr("SDL refused the rumble"), SDL_GetError());
        }
#else
        (void) controller;
        lv_label_set_text(pane->gamepad_test_result, locstr("SDL refused the rumble"));
#endif
        return;
    }
    lv_label_set_text(pane->gamepad_test_result, locstr("No gamepad connected."));
}
