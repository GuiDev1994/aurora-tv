#pragma once

#include <stdbool.h>
#include <SDL_joystick.h>
#include <SDL_gamecontroller.h>
#include <SDL_events.h>

typedef struct app_input_t app_input_t;
typedef struct app_gamepad_state_t app_gamepad_state_t;

bool app_input_init_gamepad(app_input_t *input, int device_index);

/** JOYDEVICEADDED: opens the pad, or schedules a few retries if it showed up half-formed. */
void app_input_gamepad_device_added(app_input_t *input, int device_index);

/** Main loop: deferred DualSense feedback for hotplugged pads and the open retries. */
void app_input_gamepad_tick(app_input_t *input);

/** The DualSense features were turned on or off: attach or let go of the connected ones. */
void app_input_dualsense_setting_changed(app_input_t *input);

void app_input_close_gamepad(app_input_t *input, SDL_JoystickID sdl_id);

/**
 * Open any SDL joysticks that are present but not tracked yet.
 * Needed when JOYDEVICEADDED was missed (common with a second BT DualSense on webOS).
 * @return number of newly opened gamepads
 */
int app_input_scan_gamepads(app_input_t *input);

int app_input_get_gamepads_count(app_input_t *input);

short app_input_get_max_gamepads(app_input_t *input);

short app_input_gamepads_mask(app_input_t *input);

/** Remembers which controller is in use, from its button presses and stick pushes. */
void app_input_track_gamepad_use(app_input_t *input, const SDL_Event *event);

/** Picks the type the PC is told, for one controller (its config_id) or, with NULL, for all. During a
 *  stream, the ones that change are taken away and announced again. */
void app_input_set_gamepad_type(app_input_t *input, const char *id, int type);

void app_input_gamepad_rumble(app_input_t *input, unsigned short controllerNumber, unsigned short lowFreqMotor,
                              unsigned short highFreqMotor);

/** Holds or restores host rumble while Vibepollo waveform haptics play (main thread). */
void app_input_gamepad_haptics_tick(app_input_t *input);

void app_input_gamepad_rumble_triggers(app_input_t *input, unsigned short controllerNumber, unsigned short leftTrigger,
                                       unsigned short rightTrigger);

void app_input_gamepad_set_motion_event_state(app_input_t *input, unsigned short controllerNumber, uint8_t motionType,
                                              uint16_t reportRateHz);

void app_input_gamepad_set_controller_led(app_input_t *input, unsigned short controllerNumber, uint8_t r, uint8_t g,
                                          uint8_t b);

void app_input_gamepad_set_adaptive_triggers(app_input_t *input, unsigned short controllerNumber, uint8_t eventFlags,
                                             uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right);

void app_input_gamepad_set_player_led(app_input_t *input, unsigned short controllerNumber, uint8_t ledValue);

void app_input_gamepad_set_mic_led(app_input_t *input, unsigned short controllerNumber, uint8_t ledState);

app_gamepad_state_t * app_input_gamepad_state_init(app_input_t *input, SDL_GameController *controller);
void app_input_gamepad_state_deinit(app_gamepad_state_t *state);

app_gamepad_state_t *app_input_gamepad_state_by_index(app_input_t *input, int index);

app_gamepad_state_t *app_input_gamepad_state_by_instance_id(app_input_t *input, SDL_JoystickID instance_id);

/** Host controllerNumber is gs_id, not the sparse gamepads[] slot index. */
app_gamepad_state_t *app_input_gamepad_state_by_gs_id(app_input_t *input, unsigned short gs_id);