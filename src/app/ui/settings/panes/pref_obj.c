//
// Created by Mariotaku on 2021/09/11.
//

#include "pref_obj.h"

#include "lvgl/theme/lv_theme_moonlight_colors.h"

#include <stdlib.h>
#include <string.h>

typedef union pref_attrs_t {
    struct {
        bool *ref;
        bool reverse;
    } checkbox;
    struct {
        int *ref;
        int step;
    } slider;

    struct {
        int *ref;
        const pref_dropdown_int_entry_t *entries;

        bool (*write_predicate)(int);
    } dropdown_int;

    struct {
        int *ref_a, *ref_b;
        const pref_dropdown_int_pair_entry_t *entries;

        pref_int_pair_write_predicate write_predicate;
    } dropdown_int_pair;

    struct {
        char **ref;
        const pref_dropdown_string_entry_t *entries;
    } dropdown_string;
} pref_attrs_t;

typedef struct pref_row_t {
    lv_obj_t obj;
    lv_obj_t *control;
} pref_row_t;

static const lv_obj_class_t pref_row_class = {
    .base_class = &lv_obj_class,
    .group_def = LV_OBJ_CLASS_GROUP_DEF_TRUE,
    .instance_size = sizeof(pref_row_t),
};

static void pref_apply_focus_ring(lv_obj_t *obj) {
    if (obj == NULL) {
        return;
    }
    lv_obj_set_style_outline_width(obj, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_pad(obj, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_FULL, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_width(obj, LV_DPX(2), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_color(obj, ml_color_hex(ML_COLOR_FOCUS), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
}

static void pref_row_sync_bound_focus_cb(lv_event_t *event) {
    lv_obj_t *row = lv_event_get_target(event);
    lv_obj_t *ctrl = pref_row_get_control(row);
    if (ctrl == NULL) {
        return;
    }
    if (lv_event_get_code(event) == LV_EVENT_FOCUSED) {
        lv_obj_add_state(ctrl, LV_STATE_FOCUS_KEY);
    } else if (lv_event_get_code(event) == LV_EVENT_DEFOCUSED) {
        lv_obj_clear_state(ctrl, LV_STATE_FOCUS_KEY);
    }
}

static const lv_obj_class_t pref_label_cls = {
    .base_class = &lv_label_class,
    .group_def = LV_OBJ_CLASS_GROUP_DEF_TRUE,
    .instance_size = sizeof(lv_label_t),
};

static void pref_attrs_free(lv_event_t *event);

static void pref_checkable_value_write_back(lv_event_t *event);

static void pref_checkable_activate(lv_event_t *event);

static bool pref_checkable_is_activate_event(lv_event_t *event);

static void pref_dropdown_int_change_cb(lv_event_t *event);

static void pref_dropdown_int_pair_change_cb(lv_event_t *event);

static void pref_dropdown_string_change_cb(lv_event_t *event);

static void pref_slider_value_write_back(lv_event_t *event);

lv_obj_t *pref_pane_container(lv_obj_t *parent) {
    lv_obj_t *view = lv_obj_create(parent);
    lv_obj_add_flag(view, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(view, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(view, 0, 0);
    lv_obj_set_style_border_opa(view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(view, 0, 0);
    lv_obj_set_style_pad_row(view, LV_DPX(4), 0);
    return view;
}

lv_obj_t *pref_focus_row(lv_obj_t *parent, const char *title) {
    lv_obj_t *row = lv_obj_class_create_obj(&pref_row_class, parent);
    lv_obj_class_init_obj(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, PREF_ROW_HEIGHT);
    lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(row, LV_DPX(16), 0);
    lv_obj_set_style_pad_gap(row, LV_DPX(12), 0);
    lv_obj_set_style_radius(row, LV_DPX(8), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);

    lv_obj_t *lab = lv_label_create(row);
    lv_label_set_text(lab, title);
    lv_label_set_long_mode(lab, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(lab, 1);
    lv_obj_set_style_text_font(lab, lv_theme_get_font_normal(row), 0);
    lv_obj_set_style_text_color(lab, ml_color_hex(ML_COLOR_TEXT), 0);
    return row;
}

bool pref_obj_is_focus_row(const lv_obj_t *obj) {
    return obj != NULL && lv_obj_check_type(obj, &pref_row_class);
}

lv_obj_t *pref_row_get_control(const lv_obj_t *row) {
    if (!pref_obj_is_focus_row(row)) {
        return NULL;
    }
    return ((const pref_row_t *) row)->control;
}

void pref_row_bind_control(lv_obj_t *row, lv_obj_t *control) {
    if (!pref_obj_is_focus_row(row) || control == NULL) {
        return;
    }
    ((pref_row_t *) row)->control = control;
    pref_apply_focus_ring(control);
    if (lv_obj_has_class(control, &lv_dropdown_class)) {
        /* Dropdown stays in the D-pad group; focus ring stays on the combobox, not the title. */
        return;
    }
    lv_obj_add_flag(control, PREF_ROW_BOUND_FLAG);
    if (lv_obj_get_group(control) != NULL) {
        lv_group_remove_obj(control);
    }
    lv_obj_add_event_cb(row, pref_row_sync_bound_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(row, pref_row_sync_bound_focus_cb, LV_EVENT_DEFOCUSED, NULL);
}

static void pref_checkable_pointer_cb(lv_event_t *event);

void pref_style_inline_control(lv_obj_t *ctrl) {
    if (ctrl == NULL) {
        return;
    }
    lv_obj_set_width(ctrl, PREF_CONTROL_WIDTH);
    lv_obj_clear_flag(ctrl, LV_OBJ_FLAG_FLEX_IN_NEW_TRACK);
    if (lv_obj_has_class(ctrl, &lv_dropdown_class)) {
        lv_obj_set_height(ctrl, LV_DPX(40));
    }
}

void pref_style_full_button(lv_obj_t *btn) {
    if (btn == NULL) {
        return;
    }
    lv_obj_set_width(btn, LV_PCT(100));
    lv_obj_set_height(btn, PREF_ROW_HEIGHT);
    lv_obj_set_style_pad_hor(btn, LV_DPX(16), 0);
    lv_obj_set_style_pad_ver(btn, 0, 0);
    lv_obj_set_style_radius(btn, LV_DPX(8), 0);
}

lv_obj_t *pref_checkbox(lv_obj_t *parent, const char *title, bool *value, bool reverse) {
    lv_obj_t *checkbox = lv_checkbox_create(parent);
    lv_checkbox_set_text(checkbox, title);
    lv_obj_set_size(checkbox, LV_PCT(100), PREF_ROW_HEIGHT);
    lv_obj_set_style_pad_hor(checkbox, LV_DPX(16), 0);
    lv_obj_set_style_pad_top(checkbox, LV_DPX(12), 0);
    lv_obj_set_style_pad_bottom(checkbox, LV_DPX(8), 0);
    lv_obj_set_style_radius(checkbox, LV_DPX(8), 0);
    pref_attrs_t *attrs = lv_mem_alloc(sizeof(pref_attrs_t));
    attrs->checkbox.ref = value;
    attrs->checkbox.reverse = reverse;
    lv_obj_clear_flag(checkbox, LV_OBJ_FLAG_CHECKABLE);
    pref_checkbox_prepare_for_dpad(checkbox);
    lv_obj_add_flag(checkbox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(checkbox, attrs);
    /* Pointer / Magic Remote click only — D-pad uses Enter in settings controller. */
    lv_obj_add_event_cb(checkbox, pref_checkable_pointer_cb, LV_EVENT_CLICKED, attrs);
    lv_obj_add_event_cb(checkbox, pref_attrs_free, LV_EVENT_DELETE, attrs);
    if (*value ^ reverse) {
        lv_obj_add_state(checkbox, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(checkbox, LV_STATE_CHECKED);
    }
    return checkbox;
}

void pref_checkbox_toggle(lv_obj_t *checkbox) {
    if (checkbox == NULL || !lv_obj_has_class(checkbox, &lv_checkbox_class)) {
        return;
    }
    pref_attrs_t *attrs = lv_obj_get_user_data(checkbox);
    if (attrs == NULL) {
        return;
    }
    if (lv_obj_has_state(checkbox, LV_STATE_CHECKED)) {
        lv_obj_clear_state(checkbox, LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(checkbox, LV_STATE_CHECKED);
    }
    *attrs->checkbox.ref = lv_obj_has_state(checkbox, LV_STATE_CHECKED) ^ attrs->checkbox.reverse;
    lv_event_send(checkbox, LV_EVENT_VALUE_CHANGED, NULL);
}

void pref_checkbox_prepare_for_dpad(lv_obj_t *checkbox) {
    lv_obj_clear_flag(checkbox, LV_OBJ_FLAG_CHECKABLE);
}

lv_obj_t *pref_dropdown_int(lv_obj_t *parent, const pref_dropdown_int_entry_t *entries, size_t num_entries,
                            int *value, bool(*write_predicate)(int)) {
    lv_obj_t *dropdown = lv_dropdown_create(parent);
    lv_dropdown_clear_options(dropdown);
    int match_index = -1, fallback_index = -1;
    for (int i = 0; i < num_entries; ++i) {
        pref_dropdown_int_entry_t entry = entries[i];
        lv_dropdown_add_option(dropdown, entry.name, LV_DROPDOWN_POS_LAST);
        if (fallback_index < 0 && entry.fallback) {
            fallback_index = i;
        }
        if (*value == entry.value) {
            match_index = i;
        }
    }
    if (match_index >= 0) {
        lv_dropdown_set_selected(dropdown, match_index);
    } else if (fallback_index >= 0) {
        lv_dropdown_set_selected(dropdown, fallback_index);
    } else {
        lv_dropdown_set_selected(dropdown, 0);
    }

    pref_attrs_t *attrs = lv_mem_alloc(sizeof(pref_attrs_t));
    attrs->dropdown_int.ref = value;
    attrs->dropdown_int.entries = entries;
    attrs->dropdown_int.write_predicate = write_predicate;
    lv_obj_add_event_cb(dropdown, pref_dropdown_int_change_cb, LV_EVENT_VALUE_CHANGED, attrs);
    lv_obj_add_event_cb(dropdown, pref_attrs_free, LV_EVENT_DELETE, attrs);
    return dropdown;
}

lv_obj_t *pref_dropdown_int_pair(lv_obj_t *parent, const pref_dropdown_int_pair_entry_t *entries, size_t num_entries,
                                 int *value_a, int *value_b, pref_int_pair_write_predicate write_predicate) {
    lv_obj_t *dropdown = lv_dropdown_create(parent);
    lv_dropdown_clear_options(dropdown);
    int match_index = -1, fallback_index = -1;
    for (int i = 0; i < num_entries; ++i) {
        pref_dropdown_int_pair_entry_t entry = entries[i];
        lv_dropdown_add_option(dropdown, entry.name, LV_DROPDOWN_POS_LAST);
        if (fallback_index < 0 && entry.fallback) {
            fallback_index = i;
        }
        if (*value_a == entry.value_a && *value_b == entry.value_b) {
            match_index = i;
        }
    }
    if (match_index >= 0) {
        lv_dropdown_set_selected(dropdown, match_index);
    } else if (fallback_index >= 0) {
        lv_dropdown_set_selected(dropdown, fallback_index);
    } else {
        lv_dropdown_set_selected(dropdown, 0);
    }

    pref_attrs_t *attrs = lv_mem_alloc(sizeof(pref_attrs_t));
    attrs->dropdown_int_pair.ref_a = value_a;
    attrs->dropdown_int_pair.ref_b = value_b;
    attrs->dropdown_int_pair.entries = entries;
    attrs->dropdown_int_pair.write_predicate = write_predicate;
    lv_obj_add_event_cb(dropdown, pref_dropdown_int_pair_change_cb, LV_EVENT_VALUE_CHANGED, attrs);
    lv_obj_add_event_cb(dropdown, pref_attrs_free, LV_EVENT_DELETE, attrs);
    return dropdown;
}

lv_obj_t *pref_dropdown_string(lv_obj_t *parent, const pref_dropdown_string_entry_t *entries, size_t num_entries,
                               char **value) {
    lv_obj_t *dropdown = lv_dropdown_create(parent);
    lv_dropdown_clear_options(dropdown);
    int match_index = -1, fallback_index = -1;
    for (int i = 0; i < num_entries; ++i) {
        pref_dropdown_string_entry_t entry = entries[i];
        lv_dropdown_add_option(dropdown, entry.name, LV_DROPDOWN_POS_LAST);
        if (fallback_index < 0 && entry.fallback) {
            fallback_index = i;
        }
        if (strcmp(*value, entry.value) == 0) {
            match_index = i;
        }
    }
    if (match_index >= 0) {
        lv_dropdown_set_selected(dropdown, match_index);
    } else if (fallback_index >= 0) {
        lv_dropdown_set_selected(dropdown, fallback_index);
    } else {
        lv_dropdown_set_selected(dropdown, 0);
    }

    pref_attrs_t *attrs = lv_mem_alloc(sizeof(pref_attrs_t));
    attrs->dropdown_string.ref = value;
    attrs->dropdown_string.entries = entries;
    lv_obj_add_event_cb(dropdown, pref_dropdown_string_change_cb, LV_EVENT_VALUE_CHANGED, attrs);
    lv_obj_add_event_cb(dropdown, pref_attrs_free, LV_EVENT_DELETE, attrs);
    return dropdown;
}

lv_obj_t *pref_slider(lv_obj_t *parent, int *value, int min, int max, int step) {
    lv_obj_t *slider = lv_slider_create(parent);
    lv_slider_set_range(slider, min / step, max / step);
    lv_slider_set_value(slider, *value / step, LV_ANIM_OFF);

    pref_attrs_t *attrs = lv_mem_alloc(sizeof(pref_attrs_t));
    attrs->slider.ref = value;
    attrs->slider.step = step;
    lv_obj_add_event_cb(slider, pref_slider_value_write_back, LV_EVENT_PRESSING, attrs);
    lv_obj_add_event_cb(slider, pref_slider_value_write_back, LV_EVENT_VALUE_CHANGED, attrs);
    lv_obj_add_event_cb(slider, pref_slider_value_write_back, LV_EVENT_KEY, attrs);
    lv_obj_add_event_cb(slider, pref_attrs_free, LV_EVENT_DELETE, attrs);
    return slider;
}

lv_obj_t *pref_title_label(lv_obj_t *parent, const char *title) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, title);
    lv_obj_set_size(label, LV_PCT(100), LV_SIZE_CONTENT);
    return label;
}

lv_obj_t *pref_desc_label(lv_obj_t *parent, const char *title, bool focusable) {
    lv_obj_t *label;
    if (focusable) {
        label = lv_obj_class_create_obj(&pref_label_cls, parent);
        lv_obj_class_init_obj(label);
    } else {
        label = lv_label_create(parent);
    }
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_add_flag(label, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_style_pad_hor(label, LV_DPX(16), 0);
    lv_obj_set_style_pad_top(label, 0, 0);
    lv_obj_set_style_pad_bottom(label, LV_DPX(4), 0);
    lv_obj_set_style_text_color(label, ml_color_hex(ML_COLOR_TEXT_MUTED), 0);
    lv_obj_set_style_text_line_space(label, 0, 0);
    lv_obj_set_style_text_font(label, lv_theme_get_font_small(parent), 0);
    lv_obj_set_style_outline_opa(label, LV_OPA_50, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_color(label, ml_color_hex(ML_COLOR_FOCUS), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_width(label, LV_DPX(3), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_pad(label, LV_DPX(3), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_radius(label, LV_DPX(4), 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    if (title) {
        lv_label_set_text(label, title);
    }
    return label;
}

lv_obj_t *pref_header(lv_obj_t *parent, const char *title) {
    lv_obj_t *header = lv_label_create(parent);
    lv_label_set_text(header, title);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_style_pad_top(header, LV_DPX(12), 0);
    lv_obj_set_style_pad_bottom(header, LV_DPX(6), 0);
    lv_obj_set_style_pad_left(header, LV_DPX(16), 0);
    lv_obj_set_style_text_color(header, ml_color_hex(ML_COLOR_TEXT_MUTED), 0);
    lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_opa(header, LV_OPA_30, 0);
    lv_obj_set_style_border_color(header, ml_color_hex(ML_COLOR_BORDER), 0);
    lv_obj_set_style_border_width(header, LV_DPX(1), 0);
    return header;
}

static void pref_attrs_free(lv_event_t *event) {
    lv_mem_free(lv_event_get_user_data(event));
}

static void pref_checkable_value_write_back(lv_event_t *event) {
    pref_attrs_t *attrs = lv_event_get_user_data(event);
    bool checked = lv_obj_has_state(lv_event_get_current_target(event), LV_STATE_CHECKED);
    *attrs->checkbox.ref = checked ^ attrs->checkbox.reverse;
    lv_obj_t *target = lv_event_get_current_target(event);
    lv_event_send(target, LV_EVENT_VALUE_CHANGED, NULL);
}

static bool pref_checkable_is_activate_event(lv_event_t *event) {
    return lv_event_get_code(event) == LV_EVENT_CLICKED;
}

static void pref_checkable_pointer_cb(lv_event_t *event) {
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    lv_indev_t *indev = lv_indev_get_act();
    if (indev != NULL && lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
        return;
    }
    pref_checkable_activate(event);
}

static void pref_checkable_activate(lv_event_t *event) {
    if (!pref_checkable_is_activate_event(event)) {
        return;
    }
    lv_obj_t *target = lv_event_get_current_target(event);
    if (lv_obj_has_state(target, LV_STATE_CHECKED)) {
        lv_obj_clear_state(target, LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(target, LV_STATE_CHECKED);
    }
    pref_checkable_value_write_back(event);
}

static void pref_dropdown_int_change_cb(lv_event_t *event) {
    pref_attrs_t *attrs = lv_event_get_user_data(event);
    int index = lv_dropdown_get_selected(lv_event_get_current_target(event));
    int new_value = attrs->dropdown_int.entries[index].value;
    if (attrs->dropdown_int.write_predicate && !attrs->dropdown_int.write_predicate(new_value)) {
        return;
    }
    *attrs->dropdown_int.ref = new_value;
}

static void pref_dropdown_int_pair_change_cb(lv_event_t *event) {
    pref_attrs_t *attrs = lv_event_get_user_data(event);
    lv_obj_t *dropdown = lv_event_get_current_target(event);
    int index = lv_dropdown_get_selected(dropdown);
    int value_a = attrs->dropdown_int_pair.entries[index].value_a;
    int value_b = attrs->dropdown_int_pair.entries[index].value_b;
    pref_int_pair_write_predicate predicate = attrs->dropdown_int_pair.write_predicate;
    if (predicate && !predicate(dropdown, value_a, value_b)) {
        return;
    }
    *attrs->dropdown_int_pair.ref_a = value_a;
    *attrs->dropdown_int_pair.ref_b = value_b;
}

static void pref_dropdown_string_change_cb(lv_event_t *event) {
    pref_attrs_t *attrs = lv_event_get_user_data(event);
    int index = lv_dropdown_get_selected(lv_event_get_current_target(event));
    pref_dropdown_string_entry_t entry = attrs->dropdown_string.entries[index];
    char *old = *attrs->dropdown_string.ref;
    char *new_value = entry.value ? strdup(entry.value) : NULL;
    *attrs->dropdown_string.ref = new_value;
    free(old);
}


static void pref_slider_value_write_back(lv_event_t *event) {
    pref_attrs_t *attrs = lv_event_get_user_data(event);
    lv_obj_t *target = lv_event_get_current_target(event);
    const lv_event_code_t code = lv_event_get_code(event);
    int value = lv_slider_get_value(target);
    if (code == LV_EVENT_KEY) {
        uint32_t key = lv_event_get_key(event);
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            _lv_bar_anim_t *var = &((lv_slider_t *) target)->bar.cur_value_anim;
            var->anim_state = -1;
            lv_anim_del(var, NULL);
        }
    }
    *attrs->slider.ref = value * attrs->slider.step;
    if (code != LV_EVENT_VALUE_CHANGED) {
        lv_event_send(target, LV_EVENT_VALUE_CHANGED, NULL);
    }
}
