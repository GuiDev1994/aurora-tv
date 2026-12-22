#pragma once

#include "lvgl.h"

/**
 * Full-screen Gamepad settings (Settings → Input, first row), with Nightjar's "Controller test"
 * beside them: every button, both sticks with the deadzone, the triggers, gyro, accelerometer
 * and touchpad of the pad touched last, what it supports. The list on the right holds the
 * layout, the controller type the PC sees, ABXY swap, deadzone, battery and DualSense options.
 *
 * "Test all buttons" hands every button to the test (LB + RB rumble, LT + RT trigger rumble):
 * the UI ignores them until the cancel button (B, or A with Swap ABXY) is held for a second,
 * or the remote's Back is pressed.
 */
void gamepad_tester_open(void);
