#pragma once

/**
 * USB keyboard EVIOCGRAB on webOS: take /dev/input/event* keyboards away from
 * surface-manager so F-keys / Home / Insert reach the stream (punktfunk approach).
 * Magic Remote stays on SDL (name denylist LGE*).
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct keyboard_evdev_t keyboard_evdev_t;

typedef void (*keyboard_evdev_key_fn)(short vk, bool down, char modifiers, void *userdata);

/** Start reader thread; returns NULL if no keyboard node could be opened. */
keyboard_evdev_t *keyboard_evdev_start(keyboard_evdev_key_fn cb, void *userdata);

/** Open keyboards without a grab or a reader thread. */
keyboard_evdev_t *keyboard_evdev_open_gui_monitor(void);

/** Return the physical GUI modifier bits, or -1 if state could not be read. */
int keyboard_evdev_gui_state(const keyboard_evdev_t *kbd);

void keyboard_evdev_stop(keyboard_evdev_t *kbd);

/** True if a HID keyboard event was seen recently (use to drop SDL echoes). */
bool keyboard_evdev_busy(const keyboard_evdev_t *kbd);
