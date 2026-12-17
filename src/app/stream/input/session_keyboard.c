#include "app.h"
#include "logging.h"
#include "stream/input/session_input.h"
#include "stream/session.h"

#include <Limelight.h>
#include <SDL.h>

#include "util/bus.h"
#include "util/user_event.h"

#include "vk.h"

#if TARGET_WEBOS
#include "platform/webos/keyboard_evdev.h"
#endif

enum KeyCombo {
    KeyComboQuit,
    KeyComboUngrabInput,
    KeyComboToggleFullScreen,
    KeyComboToggleStatsOverlay,
    KeyComboToggleMouseMode,
    KeyComboToggleCursorHide,
    KeyComboToggleMinimize,
    KeyComboMax
};

struct SpecialKeyCombo {
    enum KeyCombo keyCombo;
    SDL_Keycode keyCode;
    SDL_Scancode scanCode;
    bool enabled;
};

static struct SpecialKeyCombo m_SpecialKeyCombos[KeyComboMax] = {
        {KeyComboQuit,               SDLK_q, SDL_SCANCODE_Q, true},
        {KeyComboUngrabInput,        SDLK_z, SDL_SCANCODE_Z, true},
        {KeyComboToggleFullScreen,   SDLK_x, SDL_SCANCODE_X, true},
        {KeyComboToggleStatsOverlay, SDLK_s, SDL_SCANCODE_S, true},
        {KeyComboToggleMouseMode,    SDLK_m, SDL_SCANCODE_M, true},
        {KeyComboToggleCursorHide,   SDLK_c, SDL_SCANCODE_C, true},
        {KeyComboToggleMinimize,     SDLK_d, SDL_SCANCODE_D, true},
};

enum KeyCombo _pending_key_combo = KeyComboMax;

struct KeysDown {
    short keyCode;
    struct KeysDown *prev;
    struct KeysDown *next;
};

static struct KeysDown *_pressed_keys;

#define LINKEDLIST_IMPL

// Linked list functions for KeysDown
#define LINKEDLIST_TYPE struct KeysDown
#define LINKEDLIST_PREFIX keys
#define LINKEDLIST_DOUBLE 1

#include "linked_list.h"

#undef LINKEDLIST_TYPE
#undef LINKEDLIST_PREFIX
#undef LINKEDLIST_DOUBLE

static int keydown_count = 0;

#define REMOTE_OK_RIGHT_CLICK_HOLD_MS 600

#if TARGET_WEBOS

bool stream_input_webos_intercept_remote_keys(stream_input_t *input, const SDL_KeyboardEvent *event, short *keyCode);

#endif

static int keys_code_comparator(struct KeysDown *p, const void *fv) {
    return p->keyCode - *((short *) fv);
}

static bool isSystemKeyCaptureActive() {
    return app_configuration->syskey_capture;
}

#if TARGET_WEBOS

static bool track_webos_gui(const stream_input_t *input) {
    return input->input->app->os_info.version.major == 6 && isSystemKeyCaptureActive() &&
           !input->view_only;
}

static bool webos_gui_repeat_is_new_press(const stream_input_t *input, SDL_Scancode scancode) {
    unsigned bit;
    switch (scancode) {
        case SDL_SCANCODE_LGUI:
            bit = KMOD_LGUI;
            break;
        case SDL_SCANCODE_RGUI:
            bit = KMOD_RGUI;
            break;
        default:
            return false;
    }
    if (!(input->webos_gui_rearm & bit) || !track_webos_gui(input)) {
        return false;
    }
    int physical = keyboard_evdev_gui_state(input->keyboard_evdev);
    return physical >= 0 && (physical & bit);
}

static void reconcile_webos_gui(stream_input_t *input, SDL_Keymod modifiers, int physical) {
    /* A physical release is authoritative only after observing that same key down.
     * The keyboard device may be inaccessible or may belong to another keyboard. */
    const short win_keys[] = {VK_LWIN, VK_RWIN};
    const unsigned gui_bits[] = {KMOD_LGUI, KMOD_RGUI};
    for (unsigned i = 0; i < SDL_arraysize(win_keys); i++) {
        short vk = win_keys[i];
        unsigned bit = gui_bits[i];
        struct KeysDown *node = keys_find_by(_pressed_keys, &vk, &keys_code_comparator);
        if (node == NULL) {
            continue;
        }
        if (physical >= 0 && (physical & bit)) {
            input->physical_gui_seen |= bit;
        }
        bool physical_release = physical >= 0 && (input->physical_gui_seen & bit) && !(physical & bit);
        if (!physical_release && (modifiers & KMOD_GUI)) {
            continue;
        }
        int result = LiSendKeyboardEvent2(0x8000 | vk, KEY_ACTION_UP, 0, 0);
        if (result == 0) {
            _pressed_keys = keys_remove(_pressed_keys, node);
            free(node);
            keydown_count--;
            input->physical_gui_seen &= ~bit;
            if (physical_release) {
                /* SDL may still think this key is down and mark its next press as a repeat. */
                input->webos_gui_rearm |= bit;
            }
            if (app_configuration->show_logs) {
                commons_log_info("Input", "Win recovery UP vk=0x%02x mods=0x%x source=%s",
                                 (unsigned) vk, (unsigned) modifiers, physical_release ? "evdev" : "SDL");
            }
        }
    }
}

void stream_input_update_webos_gui(stream_input_t *input) {
    if (_pressed_keys == NULL || !track_webos_gui(input)) {
        return;
    }
    const short left = VK_LWIN, right = VK_RWIN;
    if ((!keys_find_by(_pressed_keys, &left, &keys_code_comparator) &&
         !keys_find_by(_pressed_keys, &right, &keys_code_comparator)) ||
        SDL_HasEvents(SDL_KEYDOWN, SDL_KEYUP)) {
        return;
    }
    Uint32 now = SDL_GetTicks();
    int physical = -1;
    if (now - input->physical_gui_poll_ticks >= 8) {
        input->physical_gui_poll_ticks = now;
        physical = keyboard_evdev_gui_state(input->keyboard_evdev);
    }
    reconcile_webos_gui(input, SDL_GetModState(), physical);
}

static bool is_webos_remote_ok_key(const SDL_KeyboardEvent *event) {
    return event->keysym.sym == SDLK_RETURN || event->keysym.sym == SDLK_KP_ENTER ||
           event->keysym.scancode == SDL_SCANCODE_RETURN || event->keysym.scancode == SDL_SCANCODE_KP_ENTER;
}

static bool stream_input_handle_remote_ok_long_press(stream_input_t *input, const SDL_KeyboardEvent *event,
                                                     char modifiers) {
    if (!is_webos_remote_ok_key(event)) {
        return false;
    }
    if (event->repeat) {
        return true;
    }
    if (event->state == SDL_PRESSED) {
        input->remoteOkPressed = true;
        input->remoteOkPressedAt = event->timestamp != 0 ? event->timestamp : SDL_GetTicks();
        input->remoteOkModifiers = modifiers;
        return true;
    }
    if (event->state != SDL_RELEASED || !input->remoteOkPressed) {
        return false;
    }

    uint32_t releasedAt = event->timestamp != 0 ? event->timestamp : SDL_GetTicks();
    uint32_t heldMs = releasedAt - input->remoteOkPressedAt;
    char downModifiers = input->remoteOkModifiers;
    input->remoteOkPressed = false;
    input->remoteOkPressedAt = 0;
    input->remoteOkModifiers = 0;

    if (input->view_only) {
        return true;
    }
    if (heldMs >= REMOTE_OK_RIGHT_CLICK_HOLD_MS) {
        LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_RIGHT);
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    } else {
        LiSendKeyboardEvent(0x8000 | VK_RETURN, KEY_ACTION_DOWN, downModifiers);
        LiSendKeyboardEvent(0x8000 | VK_RETURN, KEY_ACTION_UP, downModifiers);
    }
    return true;
}

#endif

void performPendingSpecialKeyCombo(stream_input_t *input) {
    // The caller must ensure all keys are up
    SDL_assert_release(keys_len(_pressed_keys) == 0);

    switch (_pending_key_combo) {
        case KeyComboQuit:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected quit key combo");
            session_interrupt(input->session, false, STREAMING_INTERRUPT_USER);
            break;

        case KeyComboUngrabInput:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected mouse capture toggle combo");
            break;

        case KeyComboToggleFullScreen:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected full-screen toggle combo");
            break;

        case KeyComboToggleStatsOverlay:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected stats toggle combo");
            bus_pushevent(USER_OPEN_OVERLAY, NULL, NULL);
            break;

        case KeyComboToggleMouseMode:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected mouse mode toggle combo");
            break;
        case KeyComboToggleCursorHide:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected show mouse combo");
            break;
        case KeyComboToggleMinimize:
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Detected minimize combo");
            break;
        default:
            break;
    }

    // Reset pending key combo
    _pending_key_combo = KeyComboMax;
}

void stream_input_handle_key(stream_input_t *input, const SDL_KeyboardEvent *event) {
    short keyCode = 0;
#if TARGET_WEBOS
    if (stream_input_webos_intercept_remote_keys(input, event, &keyCode)) {
        return;
    }
    /* USB keyboard is claimed via EVIOCGRAB; SDL still echoes those keys — drop them
     * so F6/Home are not double-sent. Magic Remote uses WEBOS_* scancodes and stays. */
    if (keyboard_evdev_busy(input->keyboard_evdev)) {
        switch ((unsigned) event->keysym.scancode) {
            case SDL_SCANCODE_WEBOS_EXIT:
            case SDL_SCANCODE_WEBOS_HOME:
            case SDL_SCANCODE_WEBOS_BACK:
            case SDL_SCANCODE_WEBOS_CH_UP:
            case SDL_SCANCODE_WEBOS_CH_DOWN:
            case SDL_SCANCODE_WEBOS_RED:
            case SDL_SCANCODE_WEBOS_GREEN:
            case SDL_SCANCODE_WEBOS_YELLOW:
            case SDL_SCANCODE_WEBOS_BLUE:
                break;
            default:
                return;
        }
    }
#endif
    char modifiers;

    // Check for our special key combos
    if ((event->state == SDL_PRESSED) &&
        (event->keysym.mod & KMOD_CTRL) &&
        (event->keysym.mod & KMOD_ALT) &&
        (event->keysym.mod & KMOD_SHIFT)) {
        // First we test the SDLK combos for matches,
        // that way we ensure that latin keyboard users
        // can match to the key they see on their keyboards.
        // If nothing matches that, we'll then go on to
        // checking scancodes so non-latin keyboard users
        // can have working hotkeys (though possibly in
        // odd positions). We must do all SDLK tests before
        // any scancode tests to avoid issues in cases
        // where the SDLK for one shortcut collides with
        // the scancode of another.

        if (_pending_key_combo == KeyComboMax) {
            for (int i = 0; i < KeyComboMax; i++) {
                if (m_SpecialKeyCombos[i].enabled && event->keysym.sym == m_SpecialKeyCombos[i].keyCode) {
                    _pending_key_combo = m_SpecialKeyCombos[i].keyCombo;
                    break;
                }
            }
        }

        if (_pending_key_combo == KeyComboMax) {
            for (int i = 0; i < KeyComboMax; i++) {
                if (m_SpecialKeyCombos[i].enabled && event->keysym.scancode == m_SpecialKeyCombos[i].scanCode) {
                    _pending_key_combo = m_SpecialKeyCombos[i].keyCombo;
                    break;
                }
            }
        }
    }

    if (event->state == SDL_PRESSED && _pending_key_combo != KeyComboMax) {
        // Ignore further key presses until the special combo is raised
        return;
    }

    if (event->repeat) {
        // Ignore repeat key down events
        SDL_assert_release(event->state == SDL_PRESSED);
#if TARGET_WEBOS
        if (!webos_gui_repeat_is_new_press(input, event->keysym.scancode)) {
            return;
        }
        if (app_configuration->show_logs) {
            commons_log_info("Input", "Win recovery DOWN scancode=%d (SDL repeat, physical press)",
                             (int) event->keysym.scancode);
        }
#else
        return;
#endif
    }

    // Set modifier flags
    modifiers = 0;
    if (event->keysym.mod & KMOD_CTRL) {
        modifiers |= MODIFIER_CTRL;
    }
    if (event->keysym.mod & KMOD_ALT) {
        modifiers |= MODIFIER_ALT;
    }
    if (event->keysym.mod & KMOD_SHIFT) {
        modifiers |= MODIFIER_SHIFT;
    }
    if (event->keysym.mod & KMOD_GUI) {
        if (isSystemKeyCaptureActive()) {
            modifiers |= MODIFIER_META;
        }
    }

#if TARGET_WEBOS
    if (stream_input_handle_remote_ok_long_press(input, event, modifiers)) {
        return;
    }
#endif

    // Set keycode. We explicitly use scancode here because GFE will try to correct
    // for AZERTY layouts on the host, but it depends on receiving VK_ values matching
    // a QWERTY layout to work.
    if (event->keysym.scancode >= SDL_SCANCODE_1 && event->keysym.scancode <= SDL_SCANCODE_9) {
        // SDL defines SDL_SCANCODE_0 > SDL_SCANCODE_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_1) + VK_0 + 1;
    } else if (event->keysym.scancode >= SDL_SCANCODE_A && event->keysym.scancode <= SDL_SCANCODE_Z) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_A) + VK_A;
    } else if (event->keysym.scancode >= SDL_SCANCODE_F1 && event->keysym.scancode <= SDL_SCANCODE_F12) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F1) + VK_F1;
    } else if (event->keysym.scancode >= SDL_SCANCODE_F13 && event->keysym.scancode <= SDL_SCANCODE_F24) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F13) + VK_F13;
    } else if (event->keysym.scancode >= SDL_SCANCODE_KP_1 && event->keysym.scancode <= SDL_SCANCODE_KP_9) {
        // SDL defines SDL_SCANCODE_KP_0 > SDL_SCANCODE_KP_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_KP_1) + VK_NUMPAD0 + 1;
    } else {
        switch (event->keysym.scancode) {
            case SDL_SCANCODE_BACKSPACE:
                keyCode = VK_BACK;
                break;
            case SDL_SCANCODE_TAB:
                keyCode = VK_TAB;
                break;
            case SDL_SCANCODE_CLEAR:
                keyCode = VK_CLEAR;
                break;
            case SDL_SCANCODE_KP_ENTER: // FIXME: Is this correct?
            case SDL_SCANCODE_RETURN:
                keyCode = VK_RETURN;
                break;
            case SDL_SCANCODE_PAUSE:
                keyCode = VK_PAUSE;
                break;
            case SDL_SCANCODE_CAPSLOCK:
                keyCode = VK_CAPITAL;
                break;
            case SDL_SCANCODE_ESCAPE:
                keyCode = VK_ESCAPE;
                break;
            case SDL_SCANCODE_SPACE:
                keyCode = VK_SPACE;
                break;
            case SDL_SCANCODE_PAGEUP:
                keyCode = VK_PRIOR;
                break;
            case SDL_SCANCODE_PAGEDOWN:
                keyCode = VK_NEXT;
                break;
            case SDL_SCANCODE_END:
                keyCode = VK_END;
                break;
            case SDL_SCANCODE_HOME:
                keyCode = VK_HOME;
                break;
            case SDL_SCANCODE_LEFT:
                keyCode = VK_LEFT;
                break;
            case SDL_SCANCODE_UP:
                keyCode = VK_UP;
                break;
            case SDL_SCANCODE_RIGHT:
                keyCode = VK_RIGHT;
                break;
            case SDL_SCANCODE_DOWN:
                keyCode = VK_DOWN;
                break;
            case SDL_SCANCODE_SELECT:
                keyCode = VK_SELECT;
                break;
            case SDL_SCANCODE_EXECUTE:
                keyCode = VK_EXECUTE;
                break;
            case SDL_SCANCODE_PRINTSCREEN:
                keyCode = VK_SNAPSHOT;
                break;
            case SDL_SCANCODE_INSERT:
                keyCode = VK_INSERT;
                break;
            case SDL_SCANCODE_DELETE:
                keyCode = VK_DELETE;
                break;
            case SDL_SCANCODE_HELP:
                keyCode = VK_HELP;
                break;
            case SDL_SCANCODE_KP_0:
                // See comment above about why we only handle SDL_SCANCODE_KP_0 here
                keyCode = VK_NUMPAD0;
                break;
            case SDL_SCANCODE_0:
                // See comment above about why we only handle SDL_SCANCODE_0 here
                keyCode = VK_0;
                break;
            case SDL_SCANCODE_KP_MULTIPLY:
                keyCode = VK_MULTIPLY;
                break;
            case SDL_SCANCODE_KP_PLUS:
                keyCode = VK_ADD;
                break;
            case SDL_SCANCODE_KP_COMMA:
                keyCode = VK_SEPARATOR;
                break;
            case SDL_SCANCODE_KP_MINUS:
                keyCode = VK_SUBTRACT;
                break;
            case SDL_SCANCODE_KP_PERIOD:
                keyCode = VK_DECIMAL;
                break;
            case SDL_SCANCODE_KP_DIVIDE:
                keyCode = VK_DIVIDE;
                break;
            case SDL_SCANCODE_NUMLOCKCLEAR:
                keyCode = VK_NUMLOCK;
                break;
            case SDL_SCANCODE_SCROLLLOCK:
                keyCode = VK_SCROLL;
                break;
            case SDL_SCANCODE_LSHIFT:
                keyCode = VK_LSHIFT;
                break;
            case SDL_SCANCODE_RSHIFT:
                keyCode = VK_RSHIFT;
                break;
            case SDL_SCANCODE_LCTRL:
                keyCode = VK_LCONTROL;
                break;
            case SDL_SCANCODE_RCTRL:
                keyCode = VK_RCONTROL;
                break;
            case SDL_SCANCODE_LALT:
                keyCode = VK_LMENU;
                break;
            case SDL_SCANCODE_RALT:
                keyCode = VK_RMENU;
                break;
            case SDL_SCANCODE_LGUI:
                if (!isSystemKeyCaptureActive()) {
                    return;
                }
                keyCode = VK_LWIN;
                break;
            case SDL_SCANCODE_RGUI:
                if (!isSystemKeyCaptureActive()) {
                    return;
                }
                keyCode = VK_RWIN;
                break;
            case SDL_SCANCODE_AC_BACK:
                keyCode = VK_BROWSER_BACK;
                break;
            case SDL_SCANCODE_AC_FORWARD:
                keyCode = VK_BROWSER_FORWARD;
                break;
            case SDL_SCANCODE_AC_REFRESH:
                keyCode = VK_BROWSER_REFRESH;
                break;
            case SDL_SCANCODE_AC_STOP:
                keyCode = VK_BROWSER_STOP;
                break;
            case SDL_SCANCODE_AC_SEARCH:
                keyCode = VK_BROWSER_SEARCH;
                break;
            case SDL_SCANCODE_AC_BOOKMARKS:
                keyCode = VK_BROWSER_FAVORITES;
                break;
            case SDL_SCANCODE_AC_HOME:
                keyCode = VK_BROWSER_HOME;
                break;
            case SDL_SCANCODE_SEMICOLON:
                keyCode = VK_OEM_1;
                break;
            case SDL_SCANCODE_EQUALS:
                keyCode = 0xBB;
                break;
            case SDL_SCANCODE_COMMA:
                keyCode = VK_OEM_COMMA;
                break;
            case SDL_SCANCODE_MINUS:
                keyCode = VK_OEM_MINUS;
                break;
            case SDL_SCANCODE_PERIOD:
                keyCode = VK_OEM_PERIOD;
                break;
            case SDL_SCANCODE_SLASH:
                keyCode = VK_OEM_2;
                break;
            case SDL_SCANCODE_GRAVE:
                keyCode = VK_OEM_3;
                break;
            case SDL_SCANCODE_LEFTBRACKET:
                keyCode = VK_OEM_4;
                break;
            case SDL_SCANCODE_BACKSLASH:
                keyCode = VK_OEM_5;
                break;
            case SDL_SCANCODE_RIGHTBRACKET:
                keyCode = VK_OEM_6;
                break;
            case SDL_SCANCODE_APOSTROPHE:
                keyCode = VK_OEM_7;
                break;
            case SDL_SCANCODE_INTERNATIONAL1:
                keyCode = VK_ABNT_C1;
                break;
            case SDL_SCANCODE_NONUSBACKSLASH:
                keyCode = VK_OEM_102;
                break;
            default:
                if (!keyCode) {
                    /* Some webOS keyboards deliver a usable keycode with a bad/unknown
                     * scancode. Fall back to SDLK so F-keys / Home / Insert still stream. */
                    switch (event->keysym.sym) {
                        case SDLK_F1: keyCode = VK_F1; break;
                        case SDLK_F2: keyCode = VK_F2; break;
                        case SDLK_F3: keyCode = VK_F3; break;
                        case SDLK_F4: keyCode = VK_F4; break;
                        case SDLK_F5: keyCode = VK_F5; break;
                        case SDLK_F6: keyCode = VK_F6; break;
                        case SDLK_F7: keyCode = VK_F7; break;
                        case SDLK_F8: keyCode = VK_F8; break;
                        case SDLK_F9: keyCode = VK_F9; break;
                        case SDLK_F10: keyCode = VK_F10; break;
                        case SDLK_F11: keyCode = VK_F11; break;
                        case SDLK_F12: keyCode = VK_F12; break;
                        case SDLK_HOME: keyCode = VK_HOME; break;
                        case SDLK_END: keyCode = VK_END; break;
                        case SDLK_INSERT: keyCode = VK_INSERT; break;
                        case SDLK_DELETE: keyCode = VK_DELETE; break;
                        case SDLK_PAGEUP: keyCode = VK_PRIOR; break;
                        case SDLK_PAGEDOWN: keyCode = VK_NEXT; break;
                        case SDLK_PRINTSCREEN: keyCode = VK_SNAPSHOT; break;
                        case SDLK_PAUSE: keyCode = VK_PAUSE; break;
                        default:
                            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                                        "Unhandled button event: scancode: %d, keycode: %d",
                                        event->keysym.scancode, event->keysym.sym);
                            return;
                    }
                }
        }
    }

#if TARGET_WEBOS
    bool trace_win = false;
    if (track_webos_gui(input)) {
        bool win_key = keyCode == VK_LWIN || keyCode == VK_RWIN;
        if (!win_key && event->state == SDL_PRESSED) {
            reconcile_webos_gui(input, event->keysym.mod, -1);
        }
        trace_win = app_configuration->show_logs && (win_key || (modifiers & MODIFIER_META));
        if (win_key) {
            unsigned bit = keyCode == VK_LWIN ? KMOD_LGUI : KMOD_RGUI;
            input->webos_gui_rearm &= ~bit;
            bool tracked = keys_find_by(_pressed_keys, &keyCode, &keys_code_comparator) != NULL;
            if (tracked == (event->state == SDL_PRESSED)) {
                if (trace_win) {
                    commons_log_info("Input", "Win SDL duplicate %s vk=0x%02x mods=0x%x",
                                     tracked ? "DOWN" : "UP", (unsigned) keyCode, (unsigned) event->keysym.mod);
                }
                return;
            }
            input->physical_gui_seen &= ~bit;
            if (event->state == SDL_PRESSED) {
                int physical = keyboard_evdev_gui_state(input->keyboard_evdev);
                if (physical >= 0 && (physical & bit)) {
                    input->physical_gui_seen |= bit;
                }
                if (trace_win) {
                    commons_log_info("Input", "Win physical state=%d", physical);
                }
            }
        } else if (modifiers & MODIFIER_META) {
            const short left = VK_LWIN, right = VK_RWIN;
            if (!keys_find_by(_pressed_keys, &left, &keys_code_comparator) &&
                !keys_find_by(_pressed_keys, &right, &keys_code_comparator)) {
                modifiers &= ~MODIFIER_META;
            }
        }
    }
#endif
    // Track the key state, so we always know which keys are down
    if (event->state == SDL_PRESSED) {
        struct KeysDown *node = keys_new();
        node->keyCode = keyCode;
        _pressed_keys = keys_append(_pressed_keys, node);
    } else {
        struct KeysDown *node = keys_find_by(_pressed_keys, &keyCode, &keys_code_comparator);
        if (node) {
            _pressed_keys = keys_remove(_pressed_keys, node);
            free(node);
        }
    }

    if (!input->view_only) {
        if (event->state == SDL_PRESSED) {
            keydown_count++;
        } else if (event->state == SDL_RELEASED) {
            keydown_count--;
        }
        char keyFlags = 0;
        if (event->keysym.scancode == SDL_SCANCODE_INTERNATIONAL1 ||
            event->keysym.scancode == SDL_SCANCODE_NONUSBACKSLASH) {
            keyFlags = SS_KBE_FLAG_NON_NORMALIZED;
        }
        /* Trace navigation / function keys — needed to tell "TV never delivered"
         * from "host game ignored SendInput". */
        if (keyCode == VK_HOME || keyCode == VK_INSERT || keyCode == VK_DELETE ||
            keyCode == VK_END || keyCode == VK_PRIOR || keyCode == VK_NEXT ||
            (keyCode >= VK_F1 && keyCode <= VK_F12)) {
            commons_log_info("Input", "Keyboard %s vk=0x%02x scancode=%d sym=%d",
                             event->state == SDL_PRESSED ? "DOWN" : "UP",
                             (unsigned) keyCode, (int) event->keysym.scancode,
                             (int) event->keysym.sym);
        }
        int result = LiSendKeyboardEvent2(0x8000 | keyCode,
                                         event->state == SDL_PRESSED ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                                         modifiers, keyFlags);
#if TARGET_WEBOS
        if (trace_win) {
            commons_log_info("Input", "Win stream %s %s SDL mods=0x%x packet mods=0x%02x send=%d",
                             keyCode == VK_LWIN ? "left" : keyCode == VK_RWIN ? "right" : "chord",
                             event->state == SDL_PRESSED ? "DOWN" : "UP",
                             (unsigned) event->keysym.mod, (unsigned char) modifiers, result);
        }
#else
        (void) result;
#endif
    }

    if (_pending_key_combo != KeyComboMax && keys_len(_pressed_keys) == 0) {
        int keys;
        const Uint8 *keyState = SDL_GetKeyboardState(&keys);

        // Make sure all client keys are up before we process the special key combo
        for (int i = 0; i < keys; i++) {
            if (keyState[i] == SDL_PRESSED) {
                return;
            }
        }

        // If we made it this far, no keys are pressed
        performPendingSpecialKeyCombo(input);
    }
}

void stream_input_handle_text(stream_input_t *input, const SDL_TextInputEvent *event) {
    if (keydown_count) {
        commons_log_verbose("Input", "Ignoring duplicated text input %s. Pressed keys: %d", event->text, keydown_count);
        return;
    }
    size_t len = strlen(event->text);
    if (!len) {
        return;
    }
    LiSendUtf8TextEvent(event->text, len);
}

void stream_input_send_key_event(stream_input_t *input, short keyCode, bool keyDown, char modifiers) {
    stream_input_send_key_event2(input, keyCode, keyDown, modifiers, 0);
}

void stream_input_send_key_event2(stream_input_t *input, short keyCode, bool keyDown, char modifiers, char flags) {
    if (input->view_only) {
        return;
    }
    if (keyDown) {
        struct KeysDown *node = keys_new();
        node->keyCode = keyCode;
        _pressed_keys = keys_append(_pressed_keys, node);
        keydown_count++;
    } else {
        struct KeysDown *node = keys_find_by(_pressed_keys, &keyCode, &keys_code_comparator);
        if (node) {
            _pressed_keys = keys_remove(_pressed_keys, node);
            free(node);
            keydown_count--;
        }
    }
    /* Soft keyboard / programmatic path (FullKeyboard) — same Limelight packet as SDL keys. */
    if (keyCode == VK_HOME || keyCode == VK_INSERT || keyCode == VK_DELETE ||
        keyCode == VK_END || keyCode == VK_PRIOR || keyCode == VK_NEXT ||
        (keyCode >= VK_F1 && keyCode <= VK_F12)) {
        commons_log_info("Input", "SoftKbd %s vk=0x%02x mods=0x%02x",
                         keyDown ? "DOWN" : "UP", (unsigned) keyCode, (unsigned) modifiers);
    }
    LiSendKeyboardEvent2(0x8000 | keyCode,
                         keyDown ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                         modifiers, flags);
}

void stream_input_flush_pressed_keys(stream_input_t *input) {
    if (input->view_only) {
        return;
    }
    while (_pressed_keys) {
        struct KeysDown *n = _pressed_keys;
        short kc = n->keyCode;
        LiSendKeyboardEvent(0x8000 | kc, KEY_ACTION_UP, 0);
        _pressed_keys = keys_remove(_pressed_keys, n);
        free(n);
    }
    keydown_count = 0;
    _pending_key_combo = KeyComboMax;
}
