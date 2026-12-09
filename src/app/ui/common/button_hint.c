#include "button_hint.h"

#include "app.h"

#define CAP_BG 0x1C1F26
#define BUMPER_BG 0x2A2E37
#define HINT_TEXT 0xC8CCD4

typedef struct {
    const char *letter;
    uint32_t color;
} face_t;

static const face_t faces[] = {
        {"A", 0x5DC21E},
        {"B", 0xE8403A},
        {"X", 0x3A8BF0},
        {"Y", 0xF2C318},
};

static ui_button_t physical_button(ui_button_t button) {
    if (app_configuration == NULL || !app_configuration->swap_abxy) {
        return button;
    }
    switch (button) {
        case UI_BUTTON_A:
            return UI_BUTTON_B;
        case UI_BUTTON_B:
            return UI_BUTTON_A;
        case UI_BUTTON_X:
            return UI_BUTTON_Y;
        case UI_BUTTON_Y:
            return UI_BUTTON_X;
        default:
            return button;
    }
}

lv_obj_t *button_hint_cap(lv_obj_t *parent, ui_button_t button) {
    button = physical_button(button);
    const lv_font_t *font = lv_theme_get_font_small(parent);
    lv_coord_t size = lv_font_get_line_height(font) + LV_DPX(6);

    lv_obj_t *cap = lv_obj_create(parent);
    lv_obj_remove_style_all(cap);
    lv_obj_clear_flag(cap, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
    lv_obj_set_height(cap, size);

    lv_obj_t *label = lv_label_create(cap);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_center(label);

    if (button <= UI_BUTTON_Y) {
        const face_t *face = &faces[button];
        lv_obj_set_width(cap, size);
        lv_obj_set_style_radius(cap, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(cap, lv_color_hex(CAP_BG), 0);
        lv_obj_set_style_border_width(cap, LV_DPX(2), 0);
        lv_obj_set_style_border_color(cap, lv_color_hex(face->color), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(face->color), 0);
        lv_label_set_text_static(label, face->letter);
    } else {
        lv_obj_set_width(cap, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(cap, LV_DPX(6), 0);
        lv_obj_set_style_radius(cap, LV_DPX(6), 0);
        lv_obj_set_style_bg_color(cap, lv_color_hex(BUMPER_BG), 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_label_set_text_static(label, button == UI_BUTTON_LB ? "LB" : "RB");
    }
    return cap;
}

lv_obj_t *button_hint_bar_create(lv_obj_t *parent) {
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(bar, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, LV_DPX(18), 0);
    return bar;
}

void button_hint_bar_add(lv_obj_t *bar, ui_button_t button, const char *label) {
    lv_obj_t *item = lv_obj_create(bar);
    lv_obj_remove_style_all(item);
    lv_obj_clear_flag(item, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(item, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(item, LV_DPX(6), 0);

    button_hint_cap(item, button);
    lv_obj_t *text = lv_label_create(item);
    lv_obj_set_style_text_font(text, lv_theme_get_font_small(bar), 0);
    lv_obj_set_style_text_color(text, lv_color_hex(HINT_TEXT), 0);
    lv_label_set_text(text, label);
}
