#pragma once

#include <stdbool.h>

#include <SDL_haptic.h>
#include <SDL_joystick.h>
#include <SDL_version.h>
#include "config.h"
#include "gamecontrollerdb_updater.h"
#include "app_settings.h"
#include "controller_layout.h"

#include "lvgl.h"
#include "lvgl/input/lv_drv_sdl_key.h"

#if TARGET_WEBOS
#include "platform/webos/dualsense_hid.h"
#endif

typedef struct app_t app_t;

typedef struct app_gamepad_sensor_state_t {
    uint32_t periodMs;
    uint32_t lastTimestamp;
    float data[3];
} app_gamepad_sensor_state_t;

typedef struct app_gamepad_state_t {
    SDL_JoystickID instance_id;
    SDL_GameController *controller;
#if FEATURE_GAMEPAD_TOUCHPAD_GRAB
    struct gamepad_touchpad_t *touchpad;
#endif // FEATURE_GAMEPAD_TOUCHPAD_GRAB
    SDL_JoystickGUID guid;
#if SDL_VERSION_ATLEAST(2, 0, 14)
    uint32_t serial_crc;
#endif
    short gs_id;
    /** Names this controller in the settings, so its type survives a reconnection. */
    char config_id[GAMEPAD_ID_MAX];
    /** Set when it is announced to the PC, along with its type. */
    controller_remap_t remap;
    char leftTrigger, rightTrigger;
    short leftStickX, leftStickY;
    short rightStickX, rightStickY;
    int buttons;
#if !SDL_VERSION_ATLEAST(2, 0, 9)
    SDL_Haptic *haptic;
    int haptic_effect_id;
#else
    bool rumble_requested;
    bool rumble_failed;
#endif
#if SDL_VERSION_ATLEAST(2, 0, 14)
    app_gamepad_sensor_state_t accelState;
    app_gamepad_sensor_state_t gyroState;
#endif
    uint8_t lastBatteryState;
    uint8_t lastBatteryPercentage;
#if TARGET_WEBOS
    /** DualSense hidraw feedback (USB or Bluetooth); NULL when no node opened. */
    dualsense_hid_t *ds_hid;
    /** Plays Vibepollo waveform haptics (and speaker audio) on its sound card or Bluetooth reports. */
    bool ds_audio;
    /** Last rumble the host asked for, held back while waveform haptics own the actuators. */
    unsigned short rumble_low, rumble_high;
    bool rumble_held;
    /** Hotplugged pad: DualSense feedback (own hidraw fd, Bluetooth audio reports) waits until
     * extras_due, so its writes do not land while SDL is still bringing the pad up. */
    bool extras_pending;
    uint32_t extras_due;
#endif
} app_gamepad_state_t;

/* A pad that showed up half-formed (no mapping yet, too few axes) is opened again shortly. */
typedef struct app_gamepad_retry_t {
    SDL_JoystickID instance_id; /* -1 when free */
    uint8_t attempts;
    uint32_t due;
} app_gamepad_retry_t;

#define APP_GAMEPAD_RETRY_SLOTS 4

typedef struct app_input_t {
    struct app_t *app;
    commons_gcdb_updater_t gcdb_updater;
    SDL_Surface *blank_cursor_surface;
    size_t max_num_gamepads;
    app_gamepad_state_t gamepads[16];
    size_t gamepads_count;
    short activeGamepadMask;
    /** The controller used last (-1: none connected), and its family for the button icons.
     *  The family outlives the controller, so the icons stay put when it goes to sleep. */
    SDL_JoystickID last_used_gamepad;
    controller_family_t last_used_family;
    /** True while app_input_scan_gamepads runs: pads present before are opened in full at once. */
    bool scanning;
    app_gamepad_retry_t retries[APP_GAMEPAD_RETRY_SLOTS];
    /* What the stream asked for; held back while the window is unfocused. */
    bool mouse_grab;
    bool focused;
} app_input_t;


void app_input_init(app_input_t *input, app_t *app);

void app_input_deinit(app_input_t *input);

void app_input_handle_event(app_input_t *input, const SDL_Event *event);

/** Releases the stream's mouse grab while the window is unfocused and restores it after. */
void app_input_set_focused(app_input_t *input, bool focused);
