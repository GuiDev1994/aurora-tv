#pragma once

#include "lvgl.h"

typedef struct app_fontset_t {
    int small_size;
    int normal_size;
    int large_size;
    /** Text fonts only (NULL in the icon set): labels that must fit a fixed box, like keyboard caps. */
    int tiny_size;
    lv_font_t *tiny;
    lv_font_t *small;
    lv_font_t *normal;
    lv_font_t *large;
    struct app_fontset_t *fallback;
} app_fontset_t;

typedef struct app_fonts_t {
    app_fontset_t fonts;
    app_fontset_t icons;
} app_fonts_t;

int app_font_init(app_fonts_t *fonts, int dpi);

void app_font_deinit(app_fonts_t *fonts);
