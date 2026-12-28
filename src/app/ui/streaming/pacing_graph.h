#pragma once

#include "lvgl.h"

/**
 * The last second of frames as bars, one per frame: how long after the one before it reached the
 * decoder. Even bars are even pacing. `range_label` gets the shortest and longest time.
 */
lv_obj_t *pacing_graph_create(lv_obj_t *parent, lv_obj_t *range_label);

/** Takes the latest frames and draws them once. Called with the other stats, about once a second. */
void pacing_graph_refresh(lv_obj_t *graph);
