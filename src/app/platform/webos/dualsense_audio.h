#pragma once

/**
 * DualSense waveform haptics and controller speaker (Vibepollo 0x5601 / 0x5602).
 *
 * USB: the pad is also a USB audio device, 4 channels at 48 kHz S16LE (1/2 speaker,
 * 3/4 actuators). The ALSA card on the same USB device as the pad's hidraw node is fed
 * from one writer thread per pad; libasound is loaded at runtime.
 *
 * Bluetooth: every 10.67 ms the writer sends one HID output report on the pad's hidraw
 * node: 0x32 with 32 stereo frames of 8-bit 3 kHz actuator samples (SAxense layout), or
 * 0x36 carrying those plus 10 ms of Opus speaker audio. webOS sends Bluetooth HID output
 * one report at a time (~62/s instead of ~94/s), so blocks are dropped unless the root
 * ds5_txd raw-ACL forwarder (webos-ds5-raw-acl) is running; see ds5_acl_tx.h.
 *
 * Slots are Moonlight controller numbers. Attach/detach run on the main thread; the
 * push functions run on Limelight's control receive thread and only copy into bounded
 * queues under a short lock.
 */

#include <stdbool.h>
#include <stdint.h>

#define DUALSENSE_AUDIO_MAX_SLOTS 16

/**
 * Starts output for slot. With bt_fd < 0 the pad is on USB and hidraw_path finds its
 * sound card; otherwise bt_fd is a Bluetooth hidraw descriptor the module now owns.
 */
bool dualsense_audio_attach(int slot, const char *hidraw_path, int bt_fd);

void dualsense_audio_detach(int slot);

/** True when slot can play waveform haptics: advertise LI_CCAP_HAPTICS_PCM. */
bool dualsense_audio_available(int slot);

/** True when slot can also play speaker audio: advertise LI_CCAP_PS_SPEAKER_PCM. */
bool dualsense_audio_speaker_available(int slot);

/**
 * Fresh nonzero speaker owner for the next arrival of slot (Vibepollo requires a new one
 * per allocation). 0 when the slot has no speaker output.
 */
uint64_t dualsense_audio_new_speaker_owner(int slot);

/** True while waveform haptics are playing on slot; ordinary rumble should stay off then. */
bool dualsense_audio_haptics_active(int slot);

void dualsense_audio_push_haptics(int slot, uint32_t sequence, const uint8_t *pcm, uint16_t frames);

void dualsense_audio_push_speaker(int slot, uint64_t owner, uint32_t generation, uint32_t sequence,
                                  uint16_t flags, const uint8_t *pcm, uint16_t frames);
