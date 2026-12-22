#pragma once

#include <stdbool.h>

/**
 * Picture calibration for the stream (ProsperoLight's brightness / contrast / saturation /
 * temperature) through the TV's own picture settings. The video is on NDL's hardware plane, so
 * the offsets cannot go into a shader as on ProsperoLight: they are added to the TV's settings
 * for the duration of the stream and the TV's values come back when it ends.
 *
 * Two ways in: Homebrew Channel's root exec on a rooted TV, or the TV's control API (lg_ssap.c)
 * on any TV, after it asks the user once. The film (ui/streaming/picture_film.c) covers what this
 * cannot reach. Luna and SSAP calls take a few hundred ms, so a worker thread does them.
 */

typedef enum picture_tv_status_t {
    /** No stream, or the method is the film. */
    PICTURE_TV_OFF,
    /** Nothing to apply yet: the TV is left alone until an offset is not zero. */
    PICTURE_TV_IDLE,
    PICTURE_TV_CONNECTING,
    /** The TV is showing its "allow this app" prompt. */
    PICTURE_TV_PROMPT,
    PICTURE_TV_ROOT,
    PICTURE_TV_LG_API,
    /** The control API is missing, was refused, or the prompt went unanswered. */
    PICTURE_TV_UNAVAILABLE,
} picture_tv_status_t;

/** True on webOS: the control API needs no root. Kept for callers that predate it. */
bool webos_picture_calibration_supported(void);

/** Any thread. What the TV path is doing right now. */
picture_tv_status_t webos_picture_calibration_status(void);

/** True while the TV's own settings carry the offsets (root or control API). */
bool webos_picture_calibration_tv_active(void);

/** Session worker, after Game mode: read the TV's values and apply the offsets. */
void webos_picture_calibration_begin(void);

/** Before the picture mode changes (HDR): put the TV's values back, synchronously. */
void webos_picture_calibration_suspend(void);

/** After the picture mode changed: read the new mode's values and apply again. */
void webos_picture_calibration_resume(void);

/** UI thread: the offsets or the method in app_configuration changed. Returns at once. */
void webos_picture_calibration_update(void);

/** Session worker, before Game mode is restored: put the TV's values back, stop the worker. */
void webos_picture_calibration_end(void);
