#pragma once

#include "lvgl.h"

/**
 * Picture calibration without the TV's settings: a "film" of up to three translucent layers on
 * the UI plane, above the video. Alpha blending can only pull the picture towards a colour, so it
 * darkens or lifts blacks (brightness), lowers contrast and saturation (towards mid grey) and
 * tints (temperature); raising contrast or saturation is beyond it and is left to the TV path.
 *
 * picture_pattern_* is ProsperoLight's test pattern (near-black and near-white steps, a grey ramp
 * and colour bars), shown beside the stream menu while a calibration row is focused.
 */

/** True when the film carries the calibration now: method Film, or Auto while the TV path is not active. */
bool picture_film_active(void);

/** A full-screen film over the video, under everything else of the stream's UI. */
lv_obj_t *picture_film_create(lv_obj_t *parent);

/** Settings or the TV path changed: show, hide or redraw the film. Cheap when nothing changed. */
void picture_film_refresh(lv_obj_t *film);

/** The test pattern panel, hidden until picture_pattern_show(). */
lv_obj_t *picture_pattern_create(lv_obj_t *parent);

void picture_pattern_show(lv_obj_t *pattern, bool show);

/** Redraws the pattern and its status line after a change. */
void picture_pattern_refresh(lv_obj_t *pattern);
