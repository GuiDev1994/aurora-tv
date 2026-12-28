#include "keyboard_input.h"

#include "session_input.h"
#include "vk.h"
#include "util/shortcuts.h"

#include <Limelight.h>

bool keyboard_input_available(const stream_input_t *input) {
    return input != NULL && input->started && !input->view_only;
}

char keyboard_input_mods_to_flags(const keyboard_modifier_state_t *mods, bool syskey_capture) {
    char m = 0;
    if (mods == NULL) {
        return 0;
    }
    if (mods->shift) {
        m |= MODIFIER_SHIFT;
    }
    if (mods->ctrl) {
        m |= MODIFIER_CTRL;
    }
    if (mods->alt) {
        m |= MODIFIER_ALT;
    }
    if (mods->win && syskey_capture) {
        m |= MODIFIER_META;
    }
    return m;
}

void keyboard_input_send_key(stream_input_t *input, short keyCode, bool keyDown,
                             const keyboard_modifier_state_t *mods, bool syskey_capture) {
    if (!keyboard_input_available(input)) {
        return;
    }
    stream_input_send_key_event(input, keyCode, keyDown,
                                keyboard_input_mods_to_flags(mods, syskey_capture));
}

void keyboard_input_send_modifier(stream_input_t *input, short vk, bool down) {
    if (!keyboard_input_available(input)) {
        return;
    }
    stream_input_send_key_event(input, vk, down, 0);
}

void keyboard_input_force_release_all_modifiers(stream_input_t *input, bool syskey_capture) {
    if (input == NULL) {
        return;
    }
    keyboard_input_send_modifier(input, VK_LSHIFT, false);
    keyboard_input_send_modifier(input, VK_RSHIFT, false);
    keyboard_input_send_modifier(input, 0x10 /* VK_SHIFT (generic) */, false);
    keyboard_input_send_modifier(input, VK_LCONTROL, false);
    keyboard_input_send_modifier(input, VK_RCONTROL, false);
    keyboard_input_send_modifier(input, 0x11 /* VK_CONTROL (generic) */, false);
    keyboard_input_send_modifier(input, VK_LMENU, false);
    keyboard_input_send_modifier(input, VK_RMENU, false);
    keyboard_input_send_modifier(input, 0x12 /* VK_MENU (generic) */, false);
    if (syskey_capture) {
        keyboard_input_send_modifier(input, VK_LWIN, false);
        keyboard_input_send_modifier(input, VK_RWIN, false);
    }
}

void keyboard_input_release_toggles(stream_input_t *input, keyboard_modifier_state_t *mods,
                                    bool syskey_capture) {
    if (mods == NULL) {
        return;
    }
    if (mods->shift) {
        mods->shift = false;
        keyboard_input_send_modifier(input, VK_SHIFT, false);
        keyboard_input_send_modifier(input, VK_LSHIFT, false);
        keyboard_input_send_modifier(input, VK_RSHIFT, false);
    }
    if (mods->ctrl) {
        mods->ctrl = false;
        keyboard_input_send_modifier(input, VK_LCONTROL, false);
        keyboard_input_send_modifier(input, VK_RCONTROL, false);
    }
    if (mods->alt) {
        mods->alt = false;
        keyboard_input_send_modifier(input, VK_LMENU, false);
        keyboard_input_send_modifier(input, VK_RMENU, false);
    }
    if (mods->win && syskey_capture) {
        mods->win = false;
        keyboard_input_send_modifier(input, VK_LWIN, false);
        keyboard_input_send_modifier(input, VK_RWIN, false);
    }
}

void keyboard_input_send_combo(stream_input_t *input, const keyboard_combo_step_t *steps, size_t count,
                             bool syskey_capture) {
    if (!keyboard_input_available(input) || steps == NULL || count == 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        if (!keyboard_input_available(input)) {
            break;
        }
        stream_input_send_key_event(input, steps[i].vk, steps[i].down, steps[i].modifiers);
    }
    keyboard_input_force_release_all_modifiers(input, syskey_capture);
}

static char shortcut_modifier_flag(short vk) {
    switch (vk) {
        case VK_LSHIFT:
        case VK_RSHIFT:
            return MODIFIER_SHIFT;
        case VK_LCONTROL:
        case VK_RCONTROL:
            return MODIFIER_CTRL;
        case VK_LMENU:
        case VK_RMENU:
            return MODIFIER_ALT;
        case VK_LWIN:
        case VK_RWIN:
            return MODIFIER_META;
        default:
            return 0;
    }
}

#define SHORTCUT_HOLD_MS 50

/** The shortcut whose keys are still down. Main thread only. */
static struct {
    short keys[SHORTCUT_MAX_KEYS];
    int count;
    char held;
    Uint32 pressed_at;
} shortcut_down;

static void shortcut_release(stream_input_t *input) {
    char held = shortcut_down.held;
    for (int i = shortcut_down.count - 1; i >= 0; i--) {
        held &= (char) ~shortcut_modifier_flag(shortcut_down.keys[i]);
        stream_input_send_key_event(input, shortcut_down.keys[i], false, held);
    }
    shortcut_down.count = 0;
    /* Win was pressed on purpose here, so release it even without system key capture. */
    keyboard_input_force_release_all_modifiers(input, true);
}

void keyboard_input_send_shortcut(stream_input_t *input, const short *keys, int count) {
    if (!keyboard_input_available(input) || keys == NULL || count <= 0) {
        return;
    }
    if (shortcut_down.count > 0) {
        shortcut_release(input);
    }
    if (count > SHORTCUT_MAX_KEYS) {
        count = SHORTCUT_MAX_KEYS;
    }
    /* Modifiers go down first and come up last, each key carrying the modifiers held at
     * that moment, as a real keyboard would send them. */
    char held = 0;
    for (int i = 0; i < count; i++) {
        stream_input_send_key_event(input, keys[i], true, held);
        held |= shortcut_modifier_flag(keys[i]);
        shortcut_down.keys[i] = keys[i];
    }
    shortcut_down.count = count;
    shortcut_down.held = held;
    shortcut_down.pressed_at = SDL_GetTicks();
}

void keyboard_input_shortcut_tick(stream_input_t *input) {
    if (shortcut_down.count > 0 && SDL_GetTicks() - shortcut_down.pressed_at >= SHORTCUT_HOLD_MS) {
        shortcut_release(input);
    }
}
