#pragma once

/**
 * DualSense feedback on webOS via /dev/hidraw*, over USB (report 0x02) or Bluetooth
 * (report 0x31 with CRC32).
 *
 * Host (Vibepollo/Sunshine) still sends Moonlight 0x5503/LED packets; this module
 * applies them as full output reports. Rumble stays on SDL/EV_FF — reports never set
 * the compatible-vibration valid flag. When a pad's node is missing from the app jail
 * (paired after the jail was built), a root ds5_txd broker can supply it (ds5_hidfd.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL_gamecontroller.h>

typedef struct dualsense_hid_t dualsense_hid_t;

/** Open hidraw for this PS5 pad; NULL when no node is reachable. */
dualsense_hid_t *dualsense_hid_open(SDL_GameController *controller);

/** release: first send a report that lets go of the triggers. False when the pad is gone. */
void dualsense_hid_close(dualsense_hid_t *ds, bool release);

/** The pad's /dev/hidrawN node. */
const char *dualsense_hid_path(const dualsense_hid_t *ds);

bool dualsense_hid_is_bluetooth(const dualsense_hid_t *ds);

/** A second descriptor for the same node (caller closes it), or -1. */
int dualsense_hid_dup_fd(const dualsense_hid_t *ds);

/** CRC32 over the 0xA2 output prefix and report[0..len), as Bluetooth output reports carry. */
uint32_t dualsense_bt_crc32(const uint8_t *report, size_t len);

/** Writes that CRC into the last four bytes of a Bluetooth output report. */
void dualsense_bt_seal(uint8_t *report, size_t len);

bool dualsense_hid_set_adaptive_triggers(dualsense_hid_t *ds, uint8_t eventFlags,
                                         uint8_t typeLeft, uint8_t typeRight,
                                         const uint8_t *left, const uint8_t *right);

bool dualsense_hid_set_lightbar(dualsense_hid_t *ds, uint8_t r, uint8_t g, uint8_t b);

bool dualsense_hid_set_player_led(dualsense_hid_t *ds, uint8_t ledValue);

bool dualsense_hid_set_mic_led(dualsense_hid_t *ds, uint8_t ledState);
