#include "lvgl.h"
#include "app.h"

#include "stream/session.h"
#include "stream/input/session_input.h"
#include "stream/input/vk.h"
#include "platform/sdl/navkey_sdl.h"
#include "ui/root.h"
#include "ui/root.h"
#include "ui/streaming/streaming.controller.h"
#include "ui/streaming/soft_keyboard.h"

#include "util/user_event.h"
#include "util/bus.h"
#include "util/log_overlay.h"
#include "lv_drv_sdl_key.h"
#include "stream/session_events.h"

#if TARGET_WEBOS

#include "platform/webos/app_webos.h"

static bool read_webos_key(app_ui_input_t *input, const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state);

static void webos_key_input_mode(app_ui_input_t *input, const SDL_KeyboardEvent *event);

#endif

static bool read_webos_channel_keys(const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state);

static bool ui_modal_consumes_input(void) {
    return streaming_soft_keyboard_shown();
}

/** Magic Remote often emits KEY + GAMEPAD for one press. Swallow the second
 *  press of the same LVGL key within this window so input mode does not flap. */
#define NAV_DUP_MS 50

static bool swallow_duplicate_nav_press(uint32_t key, bool pressed) {
    static uint32_t last_ticks;
    static uint32_t last_key;
    if (!pressed || key == 0) {
        return false;
    }
    uint32_t now = SDL_GetTicks();
    if (key == last_key && (now - last_ticks) < NAV_DUP_MS) {
        return true;
    }
    last_key = key;
    last_ticks = now;
    return false;
}

static bool read_keyboard(app_ui_input_t *input, const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state);

static bool read_event(const SDL_Event *event, lv_drv_sdl_key_t *state);

static int8_t stick_held_x; /* -1 left, 0, +1 right */
static int8_t stick_held_y; /* -1 up, 0, +1 down */

/** Left-stick edge → one LVGL key (punktfunk-style menu nav). */
static bool read_stick_menu_nav(const SDL_ControllerAxisEvent *axis, lv_drv_sdl_key_t *state) {
    enum { DEAD = 16000 };

    int8_t *held = NULL;
    lv_key_t neg_key = 0, pos_key = 0;
    if (axis->axis == SDL_CONTROLLER_AXIS_LEFTX) {
        held = &stick_held_x;
        neg_key = LV_KEY_LEFT;
        pos_key = LV_KEY_RIGHT;
    } else if (axis->axis == SDL_CONTROLLER_AXIS_LEFTY) {
        held = &stick_held_y;
        neg_key = LV_KEY_UP;
        pos_key = LV_KEY_DOWN;
    } else {
        return false;
    }

    int8_t dir = 0;
    if (axis->value <= -DEAD) {
        dir = -1;
    } else if (axis->value >= DEAD) {
        dir = 1;
    }
    if (dir == *held) {
        return false;
    }
    if (dir == 0) {
        *held = 0;
        return false;
    }
    *held = dir;
    state->key = dir < 0 ? neg_key : pos_key;
    state->state = LV_INDEV_STATE_PRESSED;
    return true;
}

static lv_key_t stick_auto_release_key;
static bool stick_auto_release;

static void sdl_input_read(lv_indev_drv_t *drv, lv_indev_data_t *data);

int lv_sdl_init_key_input(lv_drv_sdl_key_t *drv, app_ui_input_t *input) {
    lv_memset_00(drv, sizeof(*drv));
    lv_indev_drv_init(&drv->base);
    drv->base.user_data = input;
    drv->base.type = LV_INDEV_TYPE_KEYPAD;
    drv->base.read_cb = sdl_input_read;

    drv->state = LV_INDEV_STATE_RELEASED;
    return 0;
}

void lv_sdl_key_input_release_key(lv_indev_t *indev) {
    lv_drv_sdl_key_t *state = (lv_drv_sdl_key_t *) indev->driver;
    state->state = LV_INDEV_STATE_RELEASED;
}

void lv_sdl_key_input_release_gamepad(lv_indev_t *indev) {
    /* A pad that disconnects (powered off, Bluetooth drop) never sends the button-up for a
     * held D-pad direction, so LVGL kept repeating it for the rest of the session. */
    lv_sdl_key_input_release_key(indev);
    lv_indev_wait_release(indev);
    stick_held_x = 0;
    stick_held_y = 0;
    stick_auto_release = false;
}

/* A gap between two reads longer than this means the main loop stalled rather
 * than the user holding a key. Well above a normal frame, well below LVGL's
 * 400ms long_press_time, so a genuine hold is never mistaken for a stall. */
#define KEY_STALL_THRESHOLD_MS 100

static void sdl_input_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    app_ui_input_t *input = drv->user_data;
    app_t *app = input->ui->app;
    lv_drv_sdl_key_t *state = (lv_drv_sdl_key_t *) drv;

    /* A key held across a main-loop stall must not turn into a repeat. LVGL derives
     * long press purely from wall-clock time, so a stall longer than long_press_time
     * makes a tap indistinguishable from a hold. This must run before the stalled
     * read is processed: indev_keypad_proc() evaluates long press immediately after
     * this callback returns, within the same lv_timer_handler pass.
     *
     * Parking the press with lv_indev_wait_release() rather than merely discounting
     * the stalled time is deliberate: the UI is frozen and unresponsive during the
     * stall, so users keep holding, and any duration-based compensation eventually
     * loses to a long enough hold. LVGL clears the flag and resets its press state
     * on release, so the next deliberate press behaves normally. */
    if (state->last_read_tick != 0 && state->state == LV_INDEV_STATE_PRESSED &&
        input->key.indev != NULL && lv_tick_elaps(state->last_read_tick) >= KEY_STALL_THRESHOLD_MS) {
        lv_indev_wait_release(input->key.indev);
    }
    state->last_read_tick = lv_tick_get();

    /* Complete one-shot stick presses so LVGL sees press + release. */
    if (stick_auto_release) {
        state->key = stick_auto_release_key;
        state->state = LV_INDEV_STATE_RELEASED;
        stick_auto_release = false;
        data->key = state->key;
        data->state = state->state;
        data->continue_reading = true;
        return;
    }

    SDL_Event e;
    if (state->text_remain > 0) {
        if (state->state == LV_INDEV_STATE_PRESSED) {
            state->state = LV_INDEV_STATE_RELEASED;
            state->text_remain--;
            data->continue_reading = state->text_remain > 0;
        } else {
            state->key = 0;
            memcpy(&state->key, &state->text[state->text_next],
                   _lv_txt_encoded_size(&state->text[state->text_next]));
            _lv_txt_encoded_next(state->text, &state->text_next);
            state->state = LV_INDEV_STATE_PRESSED;
            data->continue_reading = true;
        }
    } else if (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYUP) > 0) {
#if TARGET_WEBOS
        webos_key_input_mode(input, &e.key);
        /* punktfunk-style: Yellow cycles on-screen log (Off → Live → Frozen). */
        if ((int) e.key.keysym.scancode == SDL_SCANCODE_WEBOS_YELLOW) {
            if (e.type == SDL_KEYDOWN) {
                log_overlay_cycle();
            }
            state->state = LV_INDEV_STATE_RELEASED;
            data->continue_reading = true;
            return;
        }
#endif
        bool nav_to_lvgl = false;
        bool back_closes_kbd = false;
#if TARGET_WEBOS
        if (app_ui_is_opened(&app->ui)
            && (app->session == NULL || ui_should_block_input())
            && read_webos_channel_keys(&e.key, state)) {
            nav_to_lvgl = true;
        }
#endif
        if (streaming_soft_keyboard_shown()) {
#if TARGET_WEBOS
            if (e.key.keysym.scancode == SDL_SCANCODE_WEBOS_BACK) {
                bus_pushevent(USER_CLOSE_SOFT_KEYBOARD, NULL, NULL);
                back_closes_kbd = true;
            } else
#endif
            {
                SDL_Keycode sym = e.key.keysym.sym;
                if (sym == SDLK_UP || sym == SDLK_DOWN || sym == SDLK_LEFT || sym == SDLK_RIGHT
                    || sym == SDLK_RETURN || sym == SDLK_KP_ENTER) {
                    nav_to_lvgl = read_keyboard(input, &e.key, state);
                }
            }
        }
        if (!nav_to_lvgl && !back_closes_kbd && app->session != NULL && session_handle_input_event(app->session, &e)) {
            state->state = LV_INDEV_STATE_RELEASED;
        } else if (!nav_to_lvgl && !back_closes_kbd && !ui_modal_consumes_input()) {
            if (read_keyboard(input, &e.key, state)) {
                if (swallow_duplicate_nav_press(state->key, state->state == LV_INDEV_STATE_PRESSED)) {
                    state->state = LV_INDEV_STATE_RELEASED;
                } else {
                    ui_set_input_mode(input, UI_INPUT_MODE_KEY);
                }
            }
        } else if (nav_to_lvgl) {
            ui_set_input_mode(input, UI_INPUT_MODE_KEY);
        }
        data->continue_reading = true;
    } else if (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERDEVICEREMAPPED) > 0) {
        bool handled_modal = false;
        /* LT edge while soft keyboard is open → toggle abc / &123 */
        static bool kbd_lt_held = false;
        if (!streaming_soft_keyboard_shown()) {
            kbd_lt_held = false;
        }
        if (streaming_soft_keyboard_shown() && e.type == SDL_CONTROLLERAXISMOTION
            && e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
            bool down = e.caxis.value > 16000;
            if (down != kbd_lt_held) {
                kbd_lt_held = down;
                if (down) {
                    soft_keyboard_gamepad_shortcut(SOFT_KBD_GP_TOGGLE_LAYER, true);
                }
            }
            handled_modal = true; /* swallow LT while keyboard is open */
        } else if (e.type == SDL_CONTROLLERAXISMOTION
                   && (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
                   && (ui_modal_consumes_input() || app->session == NULL
                       || ui_should_block_input())) {
            /* Settings / launcher UI: left stick = D-pad (edge detect). */
            if (read_stick_menu_nav(&e.caxis, state)) {
                stick_auto_release_key = state->key;
                stick_auto_release = true;
                handled_modal = true;
                ui_set_input_mode(input, UI_INPUT_MODE_GAMEPAD);
            } else {
                handled_modal = true; /* swallow stick noise in UI */
            }
        } else if (ui_modal_consumes_input()
            && (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP)) {
            bool pressed = (e.cbutton.state == SDL_PRESSED);
            NAVKEY navkey = navkey_from_sdl(&e, &pressed);
            if (streaming_soft_keyboard_shown() && app->session != NULL) {
                stream_input_t *si = session_get_input(app->session);
                short vk = 0;
                bool close_kbd = false;
                /* LB / RB → Left / Right (Windows OSK badges) */
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                    soft_keyboard_gamepad_shortcut(SOFT_KBD_GP_ARROW_LEFT, pressed);
                    handled_modal = true;
                } else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                    soft_keyboard_gamepad_shortcut(SOFT_KBD_GP_ARROW_RIGHT, pressed);
                    handled_modal = true;
                } else {
                switch (navkey) {
                    case NAVKEY_UP:
                    case NAVKEY_DOWN:
                    case NAVKEY_LEFT:
                    case NAVKEY_RIGHT:
                    case NAVKEY_CONFIRM:      /* A: select focused key */
                        read_event(&e, state);
                        handled_modal = true;
                        break;
                    case NAVKEY_ALTERNATIVE:  /* Y: Space */
                        vk = VK_SPACE;
                        break;
                    case NAVKEY_NEGATIVE:     /* X: Backspace */
                        vk = VK_BACK;
                        break;
                    case NAVKEY_START:        /* Start: Enter */
                        vk = VK_RETURN;
                        break;
                    case NAVKEY_CANCEL:       /* B: Escape + close */
                        vk = VK_ESCAPE;
                        if (pressed) close_kbd = true;
                        break;
                    default:
                        break;
                }
                if (vk != 0) {
                    stream_input_send_key_event(si, vk, pressed, 0);
                    if (close_kbd) {
                        bus_pushevent(USER_CLOSE_SOFT_KEYBOARD, NULL, NULL);
                    }
                    handled_modal = true;
                }
                }
            } else if (streaming_soft_keyboard_shown()) {
                switch (navkey) {
                    case NAVKEY_UP:
                    case NAVKEY_DOWN:
                    case NAVKEY_LEFT:
                    case NAVKEY_RIGHT:
                    case NAVKEY_CONFIRM:
                    case NAVKEY_CANCEL:
                        read_event(&e, state);
                        handled_modal = true;
                        break;
                    default:
                        break;
                }
            }
        }
        if (!handled_modal && app->session != NULL && _lv_ll_is_empty(&input->modal_groups)
            && session_handle_input_event(app->session, &e)) {
            state->state = LV_INDEV_STATE_RELEASED;
        } else if (!handled_modal && !ui_modal_consumes_input()) {
            /* Avoid switching input mode while soft keyboard is open – prevents KEY ↔ GAMEPAD
             * loop when remote sends both key and gamepad events for combos like Alt+Q. */
            if (read_event(&e, state)) {
                if (swallow_duplicate_nav_press(state->key, state->state == LV_INDEV_STATE_PRESSED)) {
                    state->state = LV_INDEV_STATE_RELEASED;
                } else {
                    ui_set_input_mode(input, UI_INPUT_MODE_GAMEPAD);
                }
            }
        } else if (handled_modal) {
            ui_set_input_mode(input, UI_INPUT_MODE_GAMEPAD);
        }
        data->continue_reading = true;
    } else if (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_TEXTINPUT, SDL_TEXTINPUT) > 0) {
        if (app->session != NULL && session_handle_input_event(app->session, &e)) {
            state->state = LV_INDEV_STATE_RELEASED;
        } else {
            uint8_t size = _lv_txt_get_encoded_length(e.text.text);
            if (size > 0) {
                state->text_len = strlen(e.text.text);
                state->text_remain = size;
                state->text_next = 0;
                SDL_memcpy(state->text, e.text.text, SDL_TEXTINPUTEVENT_TEXT_SIZE);
                state->key = 0;
                state->state = LV_INDEV_STATE_RELEASED;
            }
        }
        data->continue_reading = true;
    } else if (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_CONTROLLERTOUCHPADDOWN, SDL_CONTROLLERSENSORUPDATE) > 0) {
        if (app->session != NULL) {
            session_handle_input_event(app->session, &e);
        }
        data->continue_reading = true;
    } else {
        data->continue_reading = false;
    }
    data->key = state->key;
    data->state = state->state;
}

static bool read_event(const SDL_Event *event, lv_drv_sdl_key_t *state) {
    bool pressed = state->state == LV_INDEV_STATE_RELEASED;
    NAVKEY navkey = navkey_from_sdl(event, &pressed);
    switch (navkey) {
        case NAVKEY_UP:
            state->key = LV_KEY_UP;
            break;
        case NAVKEY_DOWN:
            state->key = LV_KEY_DOWN;
            break;
        case NAVKEY_LEFT:
            state->key = LV_KEY_LEFT;
            break;
        case NAVKEY_RIGHT:
            state->key = LV_KEY_RIGHT;
            break;
        case NAVKEY_MENU:
            state->key = LV_KEY_NEXT;
            break;
        case NAVKEY_CONFIRM:
            state->key = LV_KEY_ENTER;
            break;
        case NAVKEY_CANCEL:
            state->key = LV_KEY_ESC;
            break;
        case NAVKEY_NEGATIVE:
            state->key = LV_KEY_DEL;
            break;
        case NAVKEY_ALTERNATIVE:
            state->key = LV_KEY_BACKSPACE;
            break;
        default:
            /* LB / RB: menu shortcuts (stream menu, Settings sections). Same keys as UI_KEY_LB /
             * UI_KEY_RB in ui/common/button_hint.h. */
            if ((event->type == SDL_CONTROLLERBUTTONDOWN || event->type == SDL_CONTROLLERBUTTONUP)
                && (event->cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER
                    || event->cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) {
                state->key = event->cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? LV_KEY_HOME : LV_KEY_END;
                pressed = event->type == SDL_CONTROLLERBUTTONDOWN;
                goto handled;
            }
            switch (event->type) {
                case SDL_KEYDOWN:
                case SDL_KEYUP: {

                }
                default: {
                    break;
                }
            }
            return false;
    }

    handled:
    (void) 0;
    state->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    return true;
}

static bool read_keyboard(app_ui_input_t *input, const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state) {
    bool pressed = event->type == SDL_KEYDOWN;
    switch (event->keysym.sym) {
        case SDLK_UP:
            state->key = LV_KEY_UP;
            break;
        case SDLK_DOWN:
            state->key = LV_KEY_DOWN;
            break;
        case SDLK_RIGHT:
            state->key = LV_KEY_RIGHT;
            break;
        case SDLK_LEFT:
            state->key = LV_KEY_LEFT;
            break;
        case SDLK_ESCAPE:
            state->key = LV_KEY_ESC;
            break;
        case SDLK_DELETE:
            state->key = LV_KEY_DEL;
            break;
        case SDLK_BACKSPACE:
            state->key = LV_KEY_BACKSPACE;
            break;
        case SDLK_KP_ENTER:
        case SDLK_RETURN:
        case SDLK_RETURN2:
            state->key = LV_KEY_ENTER;
            break;
        case SDLK_TAB:
            state->key = (event->keysym.mod & KMOD_SHIFT) ? LV_KEY_PREV : LV_KEY_NEXT;
            break;
        case SDLK_HOME:
            state->key = LV_KEY_HOME;
            break;
        case SDLK_END:
            state->key = LV_KEY_END;
            break;
        default:
#if TARGET_WEBOS
            if (!read_webos_key(input, event, state)) {
                return false;
            }
#else
            return false;
#endif
    }
    state->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    return true;
}

#if TARGET_WEBOS

static bool read_webos_channel_keys(const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state) {
    bool pressed = event->type == SDL_KEYDOWN;
    switch ((int) event->keysym.scancode) {
        case SDL_SCANCODE_WEBOS_CH_DOWN:
            state->key = LV_KEY_DOWN;
            state->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
            return true;
        case SDL_SCANCODE_WEBOS_CH_UP:
            state->key = LV_KEY_UP;
            state->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
            return true;
        default:
            return false;
    }
}

static bool read_webos_key(app_ui_input_t *input, const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state) {
    app_t *app = input->ui->app;
    switch ((int) event->keysym.scancode) {
        case SDL_SCANCODE_WEBOS_BACK:
            if (streaming_soft_keyboard_shown()) {
                bus_pushevent(USER_CLOSE_SOFT_KEYBOARD, NULL, NULL);
                return true;
            }
            state->key = LV_KEY_ESC;
            return true;
        case SDL_SCANCODE_WEBOS_EXIT: {
            if (app->session == NULL) {
                app_request_exit();
            }
            return false;
        }
        case SDL_SCANCODE_WEBOS_HOME: {
            if (app->session == NULL) {
                app_webos_open_ribbon();
            }
            return false;
        }
        case SDL_SCANCODE_WEBOS_RED:
        case SDL_SCANCODE_WEBOS_GREEN:
        case SDL_SCANCODE_WEBOS_BLUE: {
            SDL_Event btn_event;
            SDL_memcpy(&btn_event.key, event, sizeof(SDL_KeyboardEvent));
            btn_event.type = USER_REMOTEBUTTONEVENT;
            SDL_PushEvent(&btn_event);
            return false;
        }
        case SDL_SCANCODE_WEBOS_YELLOW:
            /* Handled in sdl_input_read peep path. */
            return false;
        default:
            return false;
    }
}

static void webos_key_input_mode(app_ui_input_t *input, const SDL_KeyboardEvent *event) {
    (void) input;
    (void) event;
    /* Do not call SDL_webOSCursorVisibility. The backport SDL we compile against
     * disagrees with the TV's libSDL2; calling it aborts (splash never leaves).
     * Cursor auto-hide is SDL_HINT_WEBOS_CURSOR_SLEEP_TIME. */
}

#else

static bool read_webos_channel_keys(const SDL_KeyboardEvent *event, lv_drv_sdl_key_t *state) {
    (void) event;
    (void) state;
    return false;
}

#endif