#pragma once

#include <stdint.h>

/** Frames the pacing graph shows: one second at 120 fps. */
#define FRAME_INTERVALS_MAX 120

/** Forgets the last stream. */
void frame_intervals_reset(void);

/** A frame is about to go into the decoder. Called by the video thread only; never waits. */
void frame_intervals_add(uint64_t now_us);

/**
 * Copies the time between the latest frames, oldest first, in microseconds.
 * Any thread. Returns how many there are.
 */
int frame_intervals_read(uint32_t out[FRAME_INTERVALS_MAX]);
