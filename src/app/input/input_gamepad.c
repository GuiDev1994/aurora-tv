#include "input_gamepad.h"

#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <SDL_version.h>
#include <Limelight.h>
#include <assert.h>
#include <ctype.h>
#include <string.h>

#include "logging.h"
#include "app_input.h"
#include "app.h"
#include "stream/session.h"
#include "stream/input/session_input.h"
#if TARGET_WEBOS
#include "platform/webos/dualsense_audio.h"
#endif
#if FEATURE_GAMEPAD_TOUCHPAD_GRAB
#include "gamepad_touchpad.h"
#endif

static int new_gamepad_state_index(app_input_t *input, SDL_GameController *controller);

static short next_gamepad_gs_id(app_input_t *input);

static bool is_same_gamepad(const app_gamepad_state_t *state, SDL_GameController *controller);

static void set_last_used_gamepad(app_input_t *input, const app_gamepad_state_t *state);

static void set_config_id(const app_input_t *input, app_gamepad_state_t *state);

/** Past half way, so a drifting or barely touched stick does not count as using the controller. */
#define GAMEPAD_USE_AXIS_THRESHOLD 16384

/* Hotplugged DualSense: SDL switches the pad's report mode right after it opens it. Our own
 * hidraw writes (Bluetooth audio probe, lightbar) landing in the middle of that left the pad
 * sending nothing until it was turned off and Aurora restarted; the pads present at start,
 * long settled, never did. */
#define GAMEPAD_EXTRAS_DELAY_MS 2000
/* After the DualSense or controller type setting changes; also lets the host finish removing the old pad. */
#define GAMEPAD_SETTING_DELAY_MS 1000
#define GAMEPAD_RETRY_INTERVAL_MS 700
#define GAMEPAD_RETRY_MAX 5

/* Set by app_input_init_gamepad when it gave up for a reason that can pass (no mapping yet,
 * weak shape, open failed), not for a device that is no gamepad by name. */
static bool init_retryable;

#ifdef TARGET_WEBOS
static bool str_contains_ci(const char *haystack, const char *needle);
static bool webos_name_is_non_gamepad(const char *name);
static bool webos_should_ignore_controller_like_device(const char *name, const char *guidstr, SDL_Joystick *joystick);
#endif

bool app_input_init_gamepad(app_input_t *input, int device_index) {
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(device_index);
    char guidstr[33];
    SDL_JoystickGetGUIDString(guid, guidstr, 33);
    const char *name = SDL_JoystickNameForIndex(device_index);
#if SDL_VERSION_ATLEAST(2, 0, 6)
    /* Scan at init/stream start plus JOY/CONTROLLER DEVICEADDED can all see the
     * same pad. Bail before Open if we already track this instance. */
    {
        SDL_JoystickID existing_id = SDL_JoystickGetDeviceInstanceID(device_index);
        if (existing_id >= 0 && app_input_gamepad_state_by_instance_id(input, existing_id) != NULL) {
            return false;
        }
    }
#endif
    if (SDL_IsGameController(device_index)) {
        SDL_GameController *controller = SDL_GameControllerOpen(device_index);
        if (!controller) {
            commons_log_error("Input", "Could not open gamecontroller %i. GUID: %s, error: %s", device_index, guidstr,
                              SDL_GetError());
            init_retryable = true;
            return false;
        }
        SDL_Joystick *joystick = SDL_GameControllerGetJoystick(controller);
#ifdef TARGET_WEBOS
        if (webos_should_ignore_controller_like_device(name, guidstr, joystick)) {
            SDL_GameControllerClose(controller);
            init_retryable = !webos_name_is_non_gamepad(name);
            return false;
        }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 6)
        /* SDL_GameControllerOpen on an already-open device returns the same
         * handle. Without this check we allocate a second gs_id for one pad
         * (host shows P1 twice; P2 needs double reconnect). Do not Close. */
        {
            SDL_JoystickID sdl_id = SDL_JoystickInstanceID(joystick);
            if (sdl_id >= 0 && app_input_gamepad_state_by_instance_id(input, sdl_id) != NULL) {
                return false;
            }
        }
#endif

        app_gamepad_state_t *state = app_input_gamepad_state_init(input, controller);
        if (state == NULL) {
            SDL_GameControllerClose(controller);
            return false;
        }
        assert(state->gs_id >= 0);
#if FEATURE_GAMEPAD_TOUCHPAD_GRAB
        // Keep the platform's input stack away from the controller touchpad, so it
        // can't consume swipes as system gestures. SDL's own touchpad events are
        // unaffected.
        state->touchpad = gamepad_touchpad_grab(controller);
#endif
        input->activeGamepadMask |= 1 << state->gs_id;
        input->gamepads_count++;
        set_last_used_gamepad(input, state);
        return true;
    } else {
        commons_log_warn("Input", "Unrecognized game controller %s. GUID: %s", name, guidstr);
        init_retryable = true;
    }
    return false;
}

static void schedule_retry(app_input_t *input, int device_index);

void app_input_gamepad_device_added(app_input_t *input, int device_index) {
    init_retryable = false;
    if (app_input_init_gamepad(input, device_index) || !init_retryable) {
        return;
    }
    schedule_retry(input, device_index);
}

static void schedule_retry(app_input_t *input, int device_index) {
    SDL_JoystickID instance_id = SDL_JoystickGetDeviceInstanceID(device_index);
    if (instance_id < 0) {
        return;
    }
    for (int i = 0; i < APP_GAMEPAD_RETRY_SLOTS; i++) {
        if (input->retries[i].instance_id == -1 || input->retries[i].instance_id == instance_id) {
            input->retries[i].instance_id = instance_id;
            input->retries[i].attempts = 0;
            input->retries[i].due = SDL_GetTicks() + GAMEPAD_RETRY_INTERVAL_MS;
            commons_log_info("Input", "Joystick %d not ready, trying again shortly", instance_id);
            return;
        }
    }
}

static int device_index_of_instance(SDL_JoystickID instance_id) {
    for (int i = 0, n = SDL_NumJoysticks(); i < n; i++) {
        if (SDL_JoystickGetDeviceInstanceID(i) == instance_id) {
            return i;
        }
    }
    return -1;
}

static stream_input_t *gamepad_stream_input(app_input_t *input) {
    if (input->app == NULL || input->app->session == NULL) {
        return NULL;
    }
    return session_get_input(input->app->session);
}

#if TARGET_WEBOS
static bool gamepad_wants_extras(const app_gamepad_state_t *state) {
    return app_configuration->dualsense_audio &&
           SDL_GameControllerGetType(state->controller) == SDL_CONTROLLER_TYPE_PS5;
}

static void gamepad_attach_extras(app_gamepad_state_t *state) {
    state->extras_pending = false;
    if (!gamepad_wants_extras(state) || state->ds_hid != NULL) {
        return;
    }
    state->ds_hid = dualsense_hid_open(state->controller);
    if (state->ds_hid != NULL) {
        bool bt = dualsense_hid_is_bluetooth(state->ds_hid);
        int bt_fd = bt ? dualsense_hid_dup_fd(state->ds_hid) : -1;
        state->ds_audio = (!bt || bt_fd >= 0) &&
                          dualsense_audio_attach(state->gs_id, dualsense_hid_path(state->ds_hid), bt_fd);
    }
}
#endif

void app_input_gamepad_tick(app_input_t *input) {
    Uint32 now = SDL_GetTicks();
#if TARGET_WEBOS
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        app_gamepad_state_t *state = &input->gamepads[i];
        if (state->instance_id == -1 || state->controller == NULL || !state->extras_pending ||
            !SDL_TICKS_PASSED(now, state->extras_due)) {
            continue;
        }
        gamepad_attach_extras(state);
        stream_input_t *stream_input = gamepad_stream_input(input);
        if (stream_input != NULL && stream_input->started) {
            /* Held back until now (stream_input_gamepad_sends_moonlight): the host gets one
             * arrival with everything in it. Removing the pad and announcing it again right
             * away made the host unplug a controller it had just plugged in. */
            stream_input_send_gamepad_arrive(stream_input, state);
        }
    }
#endif
    for (int i = 0; i < APP_GAMEPAD_RETRY_SLOTS; i++) {
        app_gamepad_retry_t *retry = &input->retries[i];
        if (retry->instance_id == -1 || !SDL_TICKS_PASSED(now, retry->due)) {
            continue;
        }
        SDL_JoystickID instance_id = retry->instance_id;
        int device_index = device_index_of_instance(instance_id);
        if (device_index < 0 || app_input_gamepad_state_by_instance_id(input, instance_id) != NULL ||
            app_input_get_gamepads_count(input) >= app_input_get_max_gamepads(input)) {
            retry->instance_id = -1;
            continue;
        }
        init_retryable = false;
        if (app_input_init_gamepad(input, device_index)) {
            retry->instance_id = -1;
            commons_log_info("Input", "Joystick %d opened on retry %d", instance_id, retry->attempts + 1);
            app_gamepad_state_t *state = app_input_gamepad_state_by_instance_id(input, instance_id);
            stream_input_t *stream_input = gamepad_stream_input(input);
            if (state != NULL && stream_input != NULL) {
                stream_input_send_gamepad_arrive(stream_input, state);
            }
            continue;
        }
        if (!init_retryable || ++retry->attempts >= GAMEPAD_RETRY_MAX) {
            retry->instance_id = -1;
            continue;
        }
        retry->due = now + GAMEPAD_RETRY_INTERVAL_MS;
    }
}

void app_input_dualsense_setting_changed(app_input_t *input) {
#if TARGET_WEBOS
    stream_input_t *stream_input = gamepad_stream_input(input);
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        app_gamepad_state_t *state = &input->gamepads[i];
        if (state->instance_id == -1 || state->controller == NULL ||
            SDL_GameControllerGetType(state->controller) != SDL_CONTROLLER_TYPE_PS5) {
            continue;
        }
        /* The host learns what the pad can do on arrival only: take it away now, and the tick
         * announces it again, with or without the DualSense features. */
        if (stream_input != NULL) {
            stream_input_send_gamepad_remove(stream_input, state);
        }
        if (!app_configuration->dualsense_audio) {
            if (state->ds_audio) {
                dualsense_audio_detach(state->gs_id);
                state->ds_audio = false;
            }
            dualsense_hid_close(state->ds_hid, true);
            state->ds_hid = NULL;
            state->rumble_held = false;
        }
        state->extras_pending = true;
        state->extras_due = SDL_GetTicks() + GAMEPAD_SETTING_DELAY_MS;
    }
#else
    (void) input;
#endif
}

static void gamepad_announce_again(app_input_t *input, app_gamepad_state_t *state) {
#if TARGET_WEBOS
    stream_input_t *stream_input = gamepad_stream_input(input);
    if (stream_input == NULL || !stream_input->started) {
        return;
    }
    /* The tick announces it with the new type, once for a quick run through the choices. */
    stream_input_send_gamepad_remove(stream_input, state);
    state->buttons = 0;
    state->extras_pending = true;
    state->extras_due = SDL_GetTicks() + GAMEPAD_SETTING_DELAY_MS;
#else
    (void) input;
    (void) state;
#endif
}

void app_input_set_gamepad_type(app_input_t *input, const char *id, int type) {
    int before[SDL_arraysize(input->gamepads)];
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        before[i] = settings_gamepad_type(app_configuration, input->gamepads[i].config_id);
    }
    settings_set_gamepad_type(app_configuration, id, type);
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        app_gamepad_state_t *state = &input->gamepads[i];
        if (state->instance_id != -1 && state->controller != NULL &&
            settings_gamepad_type(app_configuration, state->config_id) != before[i]) {
            gamepad_announce_again(input, state);
        }
    }
}

int app_input_scan_gamepads(app_input_t *input) {
    int opened = 0;
    /* A pad that left without a REMOVED event keeps its slot and its place on the host. */
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        const app_gamepad_state_t *state = &input->gamepads[i];
        if (state->instance_id != -1 && state->controller != NULL &&
            !SDL_GameControllerGetAttached(state->controller)) {
            commons_log_warn("Input", "Controller #%d is gone, closing it", state->gs_id);
            app_input_close_gamepad(input, state->instance_id);
        }
    }
    input->scanning = true;
    int num = SDL_NumJoysticks();
    for (int device_index = 0; device_index < num; device_index++) {
        if (app_input_get_gamepads_count(input) >= app_input_get_max_gamepads(input)) {
            break;
        }
#if SDL_VERSION_ATLEAST(2, 0, 6)
        SDL_JoystickID instance_id = SDL_JoystickGetDeviceInstanceID(device_index);
        if (instance_id >= 0 && app_input_gamepad_state_by_instance_id(input, instance_id) != NULL) {
            continue;
        }
#endif
        init_retryable = false;
        if (app_input_init_gamepad(input, device_index)) {
            opened++;
        } else if (init_retryable) {
            /* Its ADDED event is dropped below, so nothing else would try it again. */
            schedule_retry(input, device_index);
        }
    }
    input->scanning = false;
    /* Drop ADDED events queued while we opened during scan — otherwise the
     * event loop re-opens / re-announces the same DualSense as a second pad. */
    SDL_FlushEvent(SDL_JOYDEVICEADDED);
    SDL_FlushEvent(SDL_CONTROLLERDEVICEADDED);
    if (opened > 0) {
        commons_log_info("Input", "Gamepad scan opened %d additional controller(s); mask=0x%x count=%d",
                         opened, input->activeGamepadMask, app_input_get_gamepads_count(input));
    }
    return opened;
}

void app_input_close_gamepad(app_input_t *input, SDL_JoystickID sdl_id) {
    app_gamepad_state_t *state = app_input_gamepad_state_by_instance_id(input, sdl_id);
    if (!state) {
        return;
    }
    assert(state->gs_id >= 0);
    if (!state->controller) {
        commons_log_warn("Input", "Could not find gamecontroller %i: %s", sdl_id, SDL_GetError());
        return;
    }
    // Reduce number of connected gamepads
    input->gamepads_count--;
    // Remove gamepad mask
    input->activeGamepadMask &= ~(1 << state->gs_id);
#if !SDL_VERSION_ATLEAST(2, 0, 9)
    if (state->haptic) {
        SDL_HapticClose(state->haptic);
    }
#endif
#if FEATURE_GAMEPAD_TOUCHPAD_GRAB
    gamepad_touchpad_release(state->touchpad);
    state->touchpad = NULL;
#endif
    SDL_GameControllerClose(state->controller);
    commons_log_info("Input", "Controller #%d disconnected, sdl_id: %d", state->gs_id, sdl_id);
    app_input_gamepad_state_deinit(state);
    if (input->last_used_gamepad == sdl_id) {
        input->last_used_gamepad = -1;
        for (int i = 0; i < (int) input->max_num_gamepads; i++) {
            const app_gamepad_state_t *other = app_input_gamepad_state_by_index(input, i);
            if (other != NULL) {
                set_last_used_gamepad(input, other);
                break;
            }
        }
    }
}

void app_input_track_gamepad_use(app_input_t *input, const SDL_Event *event) {
    SDL_JoystickID id;
    switch (event->type) {
        case SDL_CONTROLLERBUTTONDOWN:
            id = event->cbutton.which;
            break;
        case SDL_CONTROLLERAXISMOTION:
            if (event->caxis.value > -GAMEPAD_USE_AXIS_THRESHOLD && event->caxis.value < GAMEPAD_USE_AXIS_THRESHOLD) {
                return;
            }
            id = event->caxis.which;
            break;
        default:
            return;
    }
    if (id == input->last_used_gamepad || id < 0) {
        return;
    }
    const app_gamepad_state_t *state = app_input_gamepad_state_by_instance_id(input, id);
    if (state != NULL) {
        set_last_used_gamepad(input, state);
    }
}

static void set_last_used_gamepad(app_input_t *input, const app_gamepad_state_t *state) {
    input->last_used_gamepad = state->instance_id;
    input->last_used_family = controller_family_from_type(SDL_GameControllerGetType(state->controller));
}

static void set_config_id(const app_input_t *input, app_gamepad_state_t *state) {
    char base[GAMEPAD_ID_MAX - 4];
    uint32_t serial = 0;
#if SDL_VERSION_ATLEAST(2, 0, 14)
    serial = state->serial_crc;
#endif
    if (serial != 0) {
        SDL_snprintf(base, sizeof(base), "%04x%04x-%08x", SDL_GameControllerGetVendor(state->controller),
                     SDL_GameControllerGetProduct(state->controller), (unsigned) serial);
    } else {
        SDL_JoystickGetGUIDString(state->guid, base, sizeof(base));
    }
    /* Two pads of a model that reports no serial: tell them apart by the order they connected. */
    int nth = 1;
    bool taken;
    do {
        if (nth == 1) {
            SDL_strlcpy(state->config_id, base, sizeof(state->config_id));
        } else {
            SDL_snprintf(state->config_id, sizeof(state->config_id), "%s-%d", base, nth);
        }
        taken = false;
        for (size_t i = 0; i < input->max_num_gamepads; i++) {
            const app_gamepad_state_t *other = &input->gamepads[i];
            if (other != state && other->instance_id != -1 && strcmp(other->config_id, state->config_id) == 0) {
                taken = true;
                break;
            }
        }
        nth++;
    } while (taken);
}

app_gamepad_state_t *app_input_gamepad_state_init(app_input_t *input, SDL_GameController *controller) {
    int index = new_gamepad_state_index(input, controller);
    if (index < 0) {
        return NULL;
    }
    app_gamepad_state_t *state = &input->gamepads[index];
    /* A remembered id may have gone to another pad meanwhile. */
    if (state->gs_id < 0 || (input->activeGamepadMask & (1 << state->gs_id)) != 0) {
        short gsId = next_gamepad_gs_id(input);
        if (gsId < 0) {
            return NULL;
        }
        state->gs_id = gsId;
    }
    SDL_Joystick *joystick = SDL_GameControllerGetJoystick(controller);
    SDL_JoystickID sdl_id = SDL_JoystickInstanceID(joystick);

#if !SDL_VERSION_ATLEAST(2, 0, 9)
    /* Only for the SDL_Haptic rumble path. It was opened on newer SDL too, and never closed:
     * one more handle on the pad's device for every reconnection, until Aurora quit. */
    SDL_Haptic *haptic = SDL_HapticOpenFromJoystick(joystick);
    unsigned int haptic_bits = SDL_HapticQuery(haptic);
    commons_log_debug("Input", "Controller #%d has supported haptic bits: %x", state->gs_id, haptic_bits);
    if (haptic && (haptic_bits & SDL_HAPTIC_LEFTRIGHT) == 0) {
        SDL_HapticClose(haptic);
        haptic = NULL;
    }
#endif
    state->instance_id = sdl_id;
    state->controller = controller;
    state->guid = SDL_JoystickGetGUID(joystick);
#if SDL_VERSION_ATLEAST(2, 0, 14)
    const char *serial = SDL_JoystickGetSerial(joystick);
    state->serial_crc = serial != NULL ? SDL_crc32(0, (const void *) serial, strlen(serial)) : 0;
#endif
    set_config_id(input, state);
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_GameControllerSetPlayerIndex(controller, state->gs_id);
#endif
#if !SDL_VERSION_ATLEAST(2, 0, 9)
    state->haptic = haptic;
    state->haptic_effect_id = -1;
#endif
#if TARGET_WEBOS
    if (!gamepad_wants_extras(state)) {
        state->extras_pending = false;
    } else if (input->scanning) {
        gamepad_attach_extras(state);
    } else {
        /* Hotplugged: let SDL finish bringing the pad up before we write to it. */
        state->extras_pending = true;
        state->extras_due = SDL_GetTicks() + GAMEPAD_EXTRAS_DELAY_MS;
    }
#endif
    commons_log_info("Input", "Controller #%d (%s) connected", state->gs_id,
                     SDL_JoystickName(joystick));
#if SDL_VERSION_ATLEAST(2, 24, 0)
    const char *path = SDL_JoystickPath(joystick);
    commons_log_info("Input", "Controller #%d device: %s, rumble: %s, writable: %s", state->gs_id,
                     path != NULL ? path : "(unknown)",
                     SDL_GameControllerHasRumble(controller) ? "yes" : "no",
                     path == NULL ? "unknown" : (access(path, W_OK) == 0 ? "yes" : "NO"));
#endif
    return state;
}

void app_input_gamepad_state_deinit(app_gamepad_state_t *state) {
#if TARGET_WEBOS
    if (state->ds_audio) {
        dualsense_audio_detach(state->gs_id);
    }
    /* The pad is gone: no last report to a link that is closing. */
    dualsense_hid_close(state->ds_hid, false);
    state->ds_hid = NULL;
#endif
    short gsId = state->gs_id;
    SDL_JoystickGUID guid = state->guid;
    uint32_t serialCrc = state->serial_crc;
    memset(state, 0, sizeof(app_gamepad_state_t));
    // Set to invalid ID so it can be reused
    state->instance_id = -1;
    // Restore the ID so if the same controller is reconnected it will be assigned the same ID
    state->gs_id = gsId;
    state->guid = guid;
    state->serial_crc = serialCrc;
}

app_gamepad_state_t *app_input_gamepad_state_by_index(app_input_t *input, int index) {
    if (index < 0 || index >= input->max_num_gamepads || input->gamepads[index].instance_id == -1) {
        return NULL;
    }
    return &input->gamepads[index];
}

app_gamepad_state_t *app_input_gamepad_state_by_instance_id(app_input_t *input, SDL_JoystickID instance_id) {
    for (short i = 0; i < (short) input->max_num_gamepads; i++) {
        app_gamepad_state_t *gamepad = &input->gamepads[i];
        if (gamepad->instance_id == instance_id) {
            return gamepad;
        }
    }
    return NULL;
}

app_gamepad_state_t *app_input_gamepad_state_by_gs_id(app_input_t *input, unsigned short gs_id) {
    for (short i = 0; i < (short) input->max_num_gamepads; i++) {
        app_gamepad_state_t *gamepad = &input->gamepads[i];
        if (gamepad->instance_id != -1 && gamepad->gs_id == (short) gs_id) {
            return gamepad;
        }
    }
    return NULL;
}

int app_input_get_gamepads_count(app_input_t *input) {
    return (int) input->gamepads_count;
}

short app_input_get_max_gamepads(app_input_t *input) {
    return (short) input->max_num_gamepads;
}

short app_input_gamepads_mask(app_input_t *input) {
    return input->activeGamepadMask;
}

void app_input_gamepad_rumble(app_input_t *input, unsigned short controller_id,
                              unsigned short low_freq_motor, unsigned short high_freq_motor) {
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controller_id);
    if (state == NULL || state->controller == NULL) {
        return;
    }

#if TARGET_WEBOS
    state->rumble_low = low_freq_motor;
    state->rumble_high = high_freq_motor;
    if (state->ds_audio && dualsense_audio_haptics_active(state->gs_id)) {
        /* Waveform haptics own the actuators; app_input_gamepad_haptics_tick() restores this. */
        state->rumble_held = true;
        return;
    }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 9)
    if (!state->rumble_requested) {
        state->rumble_requested = true;
        commons_log_info("Input", "Controller #%d first rumble request: low %u, high %u", state->gs_id,
                         low_freq_motor, high_freq_motor);
    }
    if (SDL_GameControllerRumble(state->controller, low_freq_motor, high_freq_motor, SDL_HAPTIC_INFINITY) != 0 &&
        !state->rumble_failed) {
        state->rumble_failed = true;
        commons_log_warn("Input", "Controller #%d cannot rumble: %s", state->gs_id, SDL_GetError());
    }
#else
    SDL_Haptic *haptic = state->haptic;
    if (!haptic) {
        return;
    }

    if (state->haptic_effect_id >= 0) {
        SDL_HapticDestroyEffect(haptic, state->haptic_effect_id);
    }

    if (low_freq_motor == 0 && high_freq_motor == 0) {
        return;
    }

    SDL_HapticEffect effect;
    SDL_memset(&effect, 0, sizeof(effect));
    effect.type = SDL_HAPTIC_LEFTRIGHT;
    effect.leftright.length = SDL_HAPTIC_INFINITY;

    // SDL haptics range from 0-32767 but XInput uses 0-65535, so divide by 2 to correct for SDL's scaling
    effect.leftright.large_magnitude = low_freq_motor / 2;
    effect.leftright.small_magnitude = high_freq_motor / 2;

    state->haptic_effect_id = SDL_HapticNewEffect(haptic, &effect);
    if (state->haptic_effect_id >= 0) {
        SDL_HapticRunEffect(haptic, state->haptic_effect_id, 1);
    }
#endif
}


void app_input_gamepad_haptics_tick(app_input_t *input) {
#if TARGET_WEBOS
    static Uint32 last_tick = 0;
    Uint32 now = SDL_GetTicks();
    if (now - last_tick < 20) {
        return;
    }
    last_tick = now;
    for (size_t i = 0; i < input->max_num_gamepads; i++) {
        app_gamepad_state_t *state = &input->gamepads[i];
        if (state->instance_id == -1 || state->controller == NULL || !state->ds_audio) {
            continue;
        }
        bool active = dualsense_audio_haptics_active(state->gs_id);
        if (active && !state->rumble_held && (state->rumble_low != 0 || state->rumble_high != 0)) {
            /* Motors off: SDL's PS5 driver drops its "rumble emulation" bits at zero,
             * which lets the audio actuators through. */
            SDL_GameControllerRumble(state->controller, 0, 0, 0);
            state->rumble_held = true;
        } else if (!active && state->rumble_held) {
            state->rumble_held = false;
            SDL_GameControllerRumble(state->controller, state->rumble_low, state->rumble_high,
                                     SDL_HAPTIC_INFINITY);
        }
    }
#else
    (void) input;
#endif
}

void app_input_gamepad_rumble_triggers(app_input_t *input, unsigned short controllerNumber, unsigned short leftTrigger,
                                       unsigned short rightTrigger) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state == NULL || state->controller == NULL) {
        return;
    }
    SDL_GameControllerRumbleTriggers(state->controller, leftTrigger, rightTrigger, SDL_HAPTIC_INFINITY);
#else
    (void) input;
    (void) controllerNumber;
    (void) leftTrigger;
    (void) rightTrigger;
#endif
}

void app_input_gamepad_set_motion_event_state(app_input_t *input, unsigned short controllerNumber, uint8_t motionType,
                                              uint16_t reportRateHz) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    app_gamepad_state_t *gamepad = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (gamepad == NULL || gamepad->controller == NULL) {
        return;
    }
    SDL_SensorType sensor_type = SDL_SENSOR_INVALID;
    switch (motionType) {
        case LI_MOTION_TYPE_ACCEL:
            sensor_type = SDL_SENSOR_ACCEL;
            gamepad->accelState.periodMs = reportRateHz > 0 ? 1000 / reportRateHz : 0;
            break;
        case LI_MOTION_TYPE_GYRO:
            sensor_type = SDL_SENSOR_GYRO;
            gamepad->gyroState.periodMs = reportRateHz > 0 ? 1000 / reportRateHz : 0;
            break;
        default:
            break;
    }
    if (sensor_type == SDL_SENSOR_INVALID) {
        return;
    }
    SDL_GameControllerSetSensorEnabled(gamepad->controller, sensor_type, reportRateHz > 0 ? SDL_TRUE : SDL_FALSE);
    commons_log_info("Input", "Setting motion event state for controller %d, motionType: %d, reportRateHz: %d",
                     controllerNumber, motionType, reportRateHz);
#else
    (void) input;
    (void) controllerNumber;
    (void) motionType;
    (void) reportRateHz;
#endif
}


void app_input_gamepad_set_controller_led(app_input_t *input, unsigned short controllerNumber, uint8_t r, uint8_t g,
                                          uint8_t b) {
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state == NULL || state->controller == NULL) {
        return;
    }
#if TARGET_WEBOS
    if (state->ds_hid != NULL && dualsense_hid_set_lightbar(state->ds_hid, r, g, b)) {
        return;
    }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 14)
    SDL_GameControllerSetLED(state->controller, r, g, b);
#else
    (void) r;
    (void) g;
    (void) b;
#endif
}

static bool app_input_gamepad_is_ps5(SDL_GameController *controller) {
#if SDL_VERSION_ATLEAST(2, 0, 16)
    return SDL_GameControllerGetType(controller) == SDL_CONTROLLER_TYPE_PS5;
#else
    (void) controller;
    return false;
#endif
}

static int app_input_gamepad_send_ps5_effect(app_input_t *input, unsigned short controllerNumber,
                                             const void *data, int size) {
#if TARGET_WEBOS
    /* DualSense features off: the pad gets nothing but SDL's own rumble and light. */
    if (!app_configuration->dualsense_audio) {
        return -1;
    }
#endif
#if SDL_VERSION_ATLEAST(2, 0, 18)
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state == NULL || state->controller == NULL || !app_input_gamepad_is_ps5(state->controller)) {
        return -1;
    }
    return SDL_GameControllerSendEffect(state->controller, data, size);
#else
    (void) input;
    (void) controllerNumber;
    (void) data;
    (void) size;
    return -1;
#endif
}

void app_input_gamepad_set_adaptive_triggers(app_input_t *input, unsigned short controllerNumber, uint8_t eventFlags,
                                             uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right) {
#if TARGET_WEBOS
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state != NULL && state->ds_hid != NULL &&
        dualsense_hid_set_adaptive_triggers(state->ds_hid, eventFlags, typeLeft, typeRight, left, right)) {
        return;
    }
#endif
    /* Fallback: SDL SendEffect (often a no-op on webOS Bluetooth DualSense). */
    uint8_t report[2 + 1 + DS_EFFECT_PAYLOAD_SIZE + 1 + DS_EFFECT_PAYLOAD_SIZE];
    memset(report, 0, sizeof(report));
    report[0] = 0x02;
    report[1] = 0x00;
    int offset = 2;
    if (eventFlags & DS_EFFECT_LEFT_TRIGGER) {
        report[1] |= 0x08;
        report[offset++] = typeLeft;
        if (left != NULL) {
            memcpy(&report[offset], left, DS_EFFECT_PAYLOAD_SIZE);
        }
        offset += DS_EFFECT_PAYLOAD_SIZE;
    }
    if (eventFlags & DS_EFFECT_RIGHT_TRIGGER) {
        report[1] |= 0x04;
        report[offset++] = typeRight;
        if (right != NULL) {
            memcpy(&report[offset], right, DS_EFFECT_PAYLOAD_SIZE);
        }
        offset += DS_EFFECT_PAYLOAD_SIZE;
    }
    if (offset > 2) {
        app_input_gamepad_send_ps5_effect(input, controllerNumber, report, offset);
    }
}

void app_input_gamepad_set_player_led(app_input_t *input, unsigned short controllerNumber, uint8_t ledValue) {
#if TARGET_WEBOS
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state != NULL && state->ds_hid != NULL && dualsense_hid_set_player_led(state->ds_hid, ledValue)) {
        return;
    }
#endif
    uint8_t report[2] = {0x05, ledValue};
    app_input_gamepad_send_ps5_effect(input, controllerNumber, report, sizeof(report));
}

void app_input_gamepad_set_mic_led(app_input_t *input, unsigned short controllerNumber, uint8_t ledState) {
#if TARGET_WEBOS
    app_gamepad_state_t *state = app_input_gamepad_state_by_gs_id(input, controllerNumber);
    if (state != NULL && state->ds_hid != NULL && dualsense_hid_set_mic_led(state->ds_hid, ledState)) {
        return;
    }
#endif
    uint8_t report[2] = {0x06, ledState};
    app_input_gamepad_send_ps5_effect(input, controllerNumber, report, sizeof(report));
}

int new_gamepad_state_index(app_input_t *input, SDL_GameController *controller) {
    int index = -1;
    for (short i = 0, j = app_input_get_max_gamepads(input); i < j; i++) {
        if (input->gamepads[i].instance_id != -1) {
            continue;
        }
        if (index == -1) {
            index = i;
        }
        if (is_same_gamepad(&input->gamepads[i], controller)) {
            return i;
        }
    }
    return index;
}

static short next_gamepad_gs_id(app_input_t *input) {
    for (short i = 0, j = app_input_get_max_gamepads(input); i < j; i++) {
        if ((input->activeGamepadMask & (1 << i)) == 0) {
            return i;
        }
    }
    return -1;
}

static bool is_same_gamepad(const app_gamepad_state_t *state, SDL_GameController *controller) {
    SDL_Joystick *joystick = SDL_GameControllerGetJoystick(controller);
    SDL_JoystickGUID guid = SDL_JoystickGetGUID(joystick);
    if (memcmp(&state->guid, &guid, sizeof(SDL_JoystickGUID)) != 0) {
        return false;
    }
#if SDL_VERSION_ATLEAST(2, 0, 14)
    const char *serial = SDL_JoystickGetSerial(joystick);
    /* DualSense on webOS often has a NULL serial. Matching by GUID alone would
     * make two identical pads share reconnect identity and steal each other's
     * gs_id. Only reuse a slot when we have a real serial to key on. */
    if (serial == NULL || serial[0] == '\0') {
        return false;
    }
    return state->serial_crc == SDL_crc32(0, (const void *) serial, strlen(serial));
#else
    return false;
#endif
}

#ifdef TARGET_WEBOS

static bool str_contains_ci(const char *haystack, const char *needle) {
    if (haystack == NULL || needle == NULL || *needle == '\0') {
        return false;
    }
    size_t needle_len = strlen(needle);
    for (const char *cur = haystack; *cur != '\0'; cur++) {
        size_t i = 0;
        while (i < needle_len && cur[i] != '\0' &&
               tolower((unsigned char) cur[i]) == tolower((unsigned char) needle[i])) {
            i++;
        }
        if (i == needle_len) {
            return true;
        }
    }
    return false;
}

static bool webos_name_is_non_gamepad(const char *name) {
    return str_contains_ci(name, "remote") ||
           str_contains_ci(name, "keyboard") ||
           str_contains_ci(name, "mouse") ||
           str_contains_ci(name, "pointer") ||
           str_contains_ci(name, "touch") ||
           str_contains_ci(name, "air mouse") ||
           str_contains_ci(name, "webos") ||
           str_contains_ci(name, "lge") ||
           str_contains_ci(name, "lg electronics");
}

static bool webos_should_ignore_controller_like_device(const char *name, const char *guidstr, SDL_Joystick *joystick) {
    const char *display_name = name != NULL ? name : "Unknown";
    int axes = SDL_JoystickNumAxes(joystick);
    int buttons = SDL_JoystickNumButtons(joystick);
    int hats = SDL_JoystickNumHats(joystick);
    commons_log_info("Input", "Controller-like device candidate: %s. GUID: %s, axes: %d, buttons: %d, hats: %d",
                     display_name, guidstr, axes, buttons, hats);
    if (webos_name_is_non_gamepad(name)) {
        commons_log_info("Input", "Ignoring non-gamepad webOS input device by name: %s. GUID: %s", display_name,
                         guidstr);
        return true;
    }
    if (axes < 4 || buttons < 8) {
        commons_log_info("Input",
                         "Ignoring controller-like device with weak gamepad shape: %s. GUID: %s, axes: %d, buttons: %d, hats: %d",
                         display_name, guidstr, axes, buttons, hats);
        return true;
    }
    return false;
}

#endif