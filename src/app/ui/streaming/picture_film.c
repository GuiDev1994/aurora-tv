#include "picture_film.h"

#include "app.h"
#include "app_settings.h"
#include "util/i18n.h"

#if TARGET_WEBOS
#include "platform/webos/picture_calibration.h"
#endif

#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t color;
    lv_opa_t opa;
} film_layer_t;

typedef struct {
    film_layer_t layers[3];
    int count;
} film_t;

/* What the offsets ask of the film, bottom layer first. */
static void film_compute(film_t *film) {
    memset(film, 0, sizeof(*film));
    if (app_configuration == NULL) {
        return;
    }
    int b = app_configuration->picture_brightness;
    int c = app_configuration->picture_contrast;
    int s = app_configuration->picture_saturation;
    int t = app_configuration->picture_temperature;

    /* Contrast and saturation down: towards mid grey. Two pulls a and b make 1-(1-a)(1-b). */
    float pull_c = c < 0 ? (float) -c / PICTURE_CONTRAST_LIMIT * 0.5f : 0.0f;
    float pull_s = s < 0 ? (float) -s / PICTURE_SATURATION_LIMIT * 0.6f : 0.0f;
    float grey = 1.0f - (1.0f - pull_c) * (1.0f - pull_s);
    if (grey > 0.004f) {
        film->layers[film->count++] = (film_layer_t) {0x808080, (lv_opa_t) (grey * 255.0f + 0.5f)};
    }
    /* Brightness: down darkens everything by up to half, up lifts the blacks by up to 15%. */
    if (b < 0) {
        film->layers[film->count++] = (film_layer_t) {0x000000,
                                                      (lv_opa_t) ((float) -b / PICTURE_BRIGHTNESS_LIMIT * 0.5f *
                                                                  255.0f + 0.5f)};
    } else if (b > 0) {
        film->layers[film->count++] = (film_layer_t) {0xFFFFFF,
                                                      (lv_opa_t) ((float) b / PICTURE_BRIGHTNESS_LIMIT * 0.15f *
                                                                  255.0f + 0.5f)};
    }
    /* Temperature: an amber or blue tint. */
    if (t != 0) {
        float amount = (float) (t < 0 ? -t : t) / PICTURE_TEMPERATURE_LIMIT * 0.18f;
        film->layers[film->count++] = (film_layer_t) {t > 0 ? 0xFF8A3D : 0x4D8BFF,
                                                      (lv_opa_t) (amount * 255.0f + 0.5f)};
    }
}

bool picture_film_active(void) {
    if (app_configuration == NULL) {
        return false;
    }
    switch (app_configuration->picture_method) {
        case PICTURE_METHOD_FILM:
            return true;
        case PICTURE_METHOD_TV:
            return false;
        default:
#if TARGET_WEBOS
            return !webos_picture_calibration_tv_active();
#else
            return true;
#endif
    }
}

static void film_draw_over(lv_draw_ctx_t *ctx, const lv_area_t *area) {
    film_t film;
    film_compute(&film);
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    for (int i = 0; i < film.count; i++) {
        rect.bg_color = lv_color_hex(film.layers[i].color);
        rect.bg_opa = film.layers[i].opa;
        lv_draw_rect(ctx, &rect, area);
    }
}

/* ---- film over the video ---- */

typedef struct {
    film_t drawn;
    bool shown;
    lv_timer_t *timer;
} film_state_t;

static void film_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    film_draw_over(lv_event_get_draw_ctx(e), &area);
}

static void film_delete_cb(lv_event_t *e) {
    film_state_t *state = lv_event_get_user_data(e);
    if (state->timer != NULL) {
        lv_timer_del(state->timer);
    }
    lv_mem_free(state);
}

/* The TV path connects, pairs or fails on its own thread: follow it. */
static void film_timer_cb(lv_timer_t *timer) {
    picture_film_refresh(timer->user_data);
}

lv_obj_t *picture_film_create(lv_obj_t *parent) {
    lv_obj_t *film = lv_obj_create(parent);
    lv_obj_remove_style_all(film);
    lv_obj_set_size(film, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(film, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_to_index(film, 0);
    film_state_t *state = lv_mem_alloc(sizeof(film_state_t));
    memset(state, 0, sizeof(*state));
    lv_obj_set_user_data(film, state);
    lv_obj_add_event_cb(film, film_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(film, film_delete_cb, LV_EVENT_DELETE, state);
    lv_obj_add_flag(film, LV_OBJ_FLAG_HIDDEN);
    state->timer = lv_timer_create(film_timer_cb, 500, film);
    picture_film_refresh(film);
    return film;
}

void picture_film_refresh(lv_obj_t *film) {
    if (film == NULL) {
        return;
    }
    film_state_t *state = lv_obj_get_user_data(film);
    film_t now;
    film_compute(&now);
    bool show = picture_film_active() && now.count > 0;
    if (show == state->shown && (!show || memcmp(&now, &state->drawn, sizeof(now)) == 0)) {
        return;
    }
    state->shown = show;
    state->drawn = now;
    if (show) {
        lv_obj_clear_flag(film, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(film);
    } else {
        lv_obj_add_flag(film, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---- test pattern ---- */

typedef struct {
    lv_obj_t *canvas;
    lv_obj_t *status;
    lv_timer_t *timer;
    const char *s_title, *s_blacks, *s_whites, *s_ramp, *s_film, *s_film_limits, *s_tv_root, *s_tv_api,
            *s_tv_prompt, *s_tv_connecting, *s_tv_unavailable, *s_tv_idle, *s_tv_off;
} pattern_t;

static void fill(lv_draw_ctx_t *ctx, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2, lv_coord_t y2, lv_coord_t radius,
                 lv_color_t color) {
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_opa = LV_OPA_COVER;
    rect.bg_color = color;
    rect.radius = radius;
    lv_area_t area = {x1, y1, x2, y2};
    lv_draw_rect(ctx, &rect, &area);
}

static lv_color_t level(float r, float g, float b) {
    return lv_color_make((uint8_t) (r * 255.0f + 0.5f), (uint8_t) (g * 255.0f + 0.5f), (uint8_t) (b * 255.0f + 0.5f));
}

static lv_coord_t caption(lv_draw_ctx_t *ctx, const lv_font_t *font, lv_coord_t x1, lv_coord_t x2, lv_coord_t y,
                          const char *text) {
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = lv_color_hex(0xC8CCD4);
    lv_coord_t h = lv_font_get_line_height(font);
    lv_area_t area = {x1, y, x2, (lv_coord_t) (y + h)};
    lv_draw_label(ctx, &dsc, &area, text, NULL);
    return (lv_coord_t) (y + h + LV_DPX(4));
}

static void steps(lv_draw_ctx_t *ctx, lv_coord_t x1, lv_coord_t x2, lv_coord_t y, lv_coord_t h, const float *levels,
                  int count) {
    float back = levels[0] < 0.5f ? 0.0f : 1.0f;
    fill(ctx, x1, y, x2, (lv_coord_t) (y + h), LV_DPX(6), level(back, back, back));
    lv_coord_t gap = LV_DPX(6);
    lv_coord_t w = (lv_coord_t) ((x2 - x1 - gap * (count + 1)) / count);
    for (int i = 0; i < count; i++) {
        lv_coord_t bx = (lv_coord_t) (x1 + gap + i * (w + gap));
        fill(ctx, bx, (lv_coord_t) (y + gap), (lv_coord_t) (bx + w), (lv_coord_t) (y + h - gap), LV_DPX(4),
             level(levels[i], levels[i], levels[i]));
    }
}

static void pattern_draw_cb(lv_event_t *e) {
    pattern_t *p = lv_event_get_user_data(e);
    lv_obj_t *canvas = lv_event_get_target(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t c;
    lv_obj_get_content_coords(canvas, &c);
    const lv_font_t *font = lv_theme_get_font_small(canvas);
    lv_coord_t h = lv_area_get_height(&c);
    lv_coord_t line = (lv_coord_t) (lv_font_get_line_height(font) + LV_DPX(4));
    /* Three captions, two step boxes and two bands share the height. */
    lv_coord_t box_h = (lv_coord_t) LV_MAX(LV_DPX(24), (h - line * 3 - LV_DPX(28)) * 22 / 100);
    lv_coord_t band_h = (lv_coord_t) LV_MAX(LV_DPX(16), (h - line * 3 - LV_DPX(28)) * 17 / 100);
    lv_area_t drawn = c;

    static const float blacks[] = {0.0f, 0.02f, 0.04f, 0.06f, 0.08f, 0.10f, 0.12f};
    static const float whites[] = {0.88f, 0.90f, 0.92f, 0.94f, 0.96f, 0.98f, 1.0f};
    lv_coord_t y = c.y1;
    y = caption(ctx, font, c.x1, c.x2, y, p->s_blacks);
    steps(ctx, c.x1, c.x2, y, box_h, blacks, 7);
    y = (lv_coord_t) (y + box_h + LV_DPX(10));
    y = caption(ctx, font, c.x1, c.x2, y, p->s_whites);
    steps(ctx, c.x1, c.x2, y, box_h, whites, 7);
    y = (lv_coord_t) (y + box_h + LV_DPX(10));
    y = caption(ctx, font, c.x1, c.x2, y, p->s_ramp);
    lv_coord_t w = lv_area_get_width(&c);
    for (int i = 0; i < 11; i++) {
        float v = (float) i / 10.0f;
        fill(ctx, (lv_coord_t) (c.x1 + w * i / 11), y, (lv_coord_t) (c.x1 + w * (i + 1) / 11), (lv_coord_t) (y + band_h),
             0, level(v, v, v));
    }
    y = (lv_coord_t) (y + band_h + LV_DPX(4));
    static const float bars[7][3] = {{0.75f, 0.0f, 0.0f}, {0.0f, 0.75f, 0.0f}, {0.0f, 0.0f, 0.75f},
                                     {0.0f, 0.75f, 0.75f}, {0.75f, 0.0f, 0.75f}, {0.75f, 0.75f, 0.0f},
                                     {0.87f, 0.67f, 0.55f}};
    for (int i = 0; i < 7; i++) {
        fill(ctx, (lv_coord_t) (c.x1 + w * i / 7), y, (lv_coord_t) (c.x1 + w * (i + 1) / 7), (lv_coord_t) (y + band_h), 0,
             level(bars[i][0], bars[i][1], bars[i][2]));
    }
    drawn.y2 = (lv_coord_t) (y + band_h);
    /* With the film, the pattern goes through the same layers as the stream does. The TV path
     * changes the TV's picture instead, which is seen on the game itself. */
    if (picture_film_active()) {
        film_draw_over(ctx, &drawn);
    }
}

static const char *pattern_status_text(pattern_t *p);

static void pattern_delete_cb(lv_event_t *e) {
    pattern_t *p = lv_event_get_user_data(e);
    if (p->timer != NULL) {
        lv_timer_del(p->timer);
    }
    lv_mem_free(p);
}

static void pattern_timer_cb(lv_timer_t *timer) {
    lv_obj_t *pattern = timer->user_data;
    pattern_t *p = lv_obj_get_user_data(pattern);
    if (lv_obj_has_flag(pattern, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    /* Only the status line: the pattern itself changes with the values. */
    const char *text = pattern_status_text(p);
    if (strcmp(lv_label_get_text(p->status), text) != 0) {
        lv_label_set_text(p->status, text);
        lv_obj_invalidate(p->canvas);
    }
}

static const char *pattern_status_text(pattern_t *p) {
    if (picture_film_active()) {
        return app_configuration != NULL &&
               (app_configuration->picture_contrast > 0 || app_configuration->picture_saturation > 0)
               ? p->s_film_limits : p->s_film;
    }
#if TARGET_WEBOS
    switch (webos_picture_calibration_status()) {
        case PICTURE_TV_ROOT:
            return p->s_tv_root;
        case PICTURE_TV_LG_API:
            return p->s_tv_api;
        case PICTURE_TV_PROMPT:
            return p->s_tv_prompt;
        case PICTURE_TV_CONNECTING:
            return p->s_tv_connecting;
        case PICTURE_TV_UNAVAILABLE:
            return p->s_tv_unavailable;
        case PICTURE_TV_IDLE:
            return p->s_tv_idle;
        default:
            return p->s_tv_off;
    }
#else
    return p->s_film;
#endif
}

lv_obj_t *picture_pattern_create(lv_obj_t *parent) {
    pattern_t *p = lv_mem_alloc(sizeof(pattern_t));
    memset(p, 0, sizeof(*p));
    p->s_title = locstr("Picture calibration");
    p->s_blacks = locstr("Brightness: all but the first box just visible");
    p->s_whites = locstr("Contrast: all but the last box just visible");
    p->s_ramp = locstr("Gray ramp and colors");
    p->s_film = locstr("Applied by a film over the video. The pattern shows its effect.");
    p->s_film_limits = locstr("The film can only lower contrast and saturation: raising them needs the TV method.");
    p->s_tv_root = locstr("Applied to the TV's picture settings (root). Judge it on the game.");
    p->s_tv_api = locstr("Applied to the TV's picture settings. Judge it on the game.");
    p->s_tv_prompt = locstr("Allow Aurora on the TV's prompt to change its picture settings.");
    p->s_tv_connecting = locstr("Connecting to the TV's picture settings...");
    p->s_tv_unavailable = locstr("The TV refused its picture settings. Use the film method.");
    p->s_tv_idle = locstr("Change a value to apply it to the TV's picture settings.");
    p->s_tv_off = "";

    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x0E1116), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, LV_DPX(14), 0);
    lv_obj_set_style_pad_all(panel, LV_DPX(16), 0);
    lv_obj_set_style_pad_row(panel, LV_DPX(10), 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(panel, p);
    lv_obj_add_event_cb(panel, pattern_delete_cb, LV_EVENT_DELETE, p);

    lv_obj_t *title = lv_label_create(panel);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_label_set_text(title, p->s_title);

    p->canvas = lv_obj_create(panel);
    lv_obj_remove_style_all(p->canvas);
    lv_obj_set_width(p->canvas, LV_PCT(100));
    lv_obj_set_flex_grow(p->canvas, 1);
    lv_obj_clear_flag(p->canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(p->canvas, pattern_draw_cb, LV_EVENT_DRAW_MAIN, p);

    p->status = lv_label_create(panel);
    lv_obj_set_width(p->status, LV_PCT(100));
    lv_obj_set_style_text_font(p->status, lv_theme_get_font_small(panel), 0);
    lv_obj_set_style_text_color(p->status, lv_color_hex(0xF2C318), 0);
    lv_label_set_long_mode(p->status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(p->status, "");

    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    p->timer = lv_timer_create(pattern_timer_cb, 300, panel);
    return panel;
}

void picture_pattern_show(lv_obj_t *pattern, bool show) {
    if (pattern == NULL) {
        return;
    }
    if (show) {
        lv_obj_clear_flag(pattern, LV_OBJ_FLAG_HIDDEN);
        picture_pattern_refresh(pattern);
    } else {
        lv_obj_add_flag(pattern, LV_OBJ_FLAG_HIDDEN);
    }
}

void picture_pattern_refresh(lv_obj_t *pattern) {
    if (pattern == NULL || lv_obj_has_flag(pattern, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    pattern_t *p = lv_obj_get_user_data(pattern);
    const char *text = pattern_status_text(p);
    if (strcmp(lv_label_get_text(p->status), text) != 0) {
        lv_label_set_text(p->status, text);
    }
    lv_obj_invalidate(p->canvas);
}
