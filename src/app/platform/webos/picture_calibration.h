#pragma once

#include <stdbool.h>

/**
 * Picture calibration for the stream (ProsperoLight's brightness / contrast / saturation /
 * temperature). The video is on NDL's hardware plane, so the offsets cannot go into a shader
 * as on ProsperoLight: they are added to the TV's own picture settings for the duration of the
 * stream and the TV's values come back when it ends. Needs a rooted TV (Homebrew Channel
 * exec), like Game mode. Luna calls take a few hundred ms, so a worker thread does them.
 */

bool webos_picture_calibration_supported(void);

/** Session worker, after Game mode: read the TV's values and apply the offsets. */
void webos_picture_calibration_begin(void);

/** Before the picture mode changes (HDR): put the TV's values back, synchronously. */
void webos_picture_calibration_suspend(void);

/** After the picture mode changed: read the new mode's values and apply again. */
void webos_picture_calibration_resume(void);

/** UI thread: the offsets in app_configuration changed. Returns at once. */
void webos_picture_calibration_update(void);

/** Session worker, before Game mode is restored: put the TV's values back, stop the worker. */
void webos_picture_calibration_end(void);
