#include "app.h"

#include "pref_obj.h"

#include "util/i18n.h"

static lv_obj_t *create_obj(lv_fragment_t *self, lv_obj_t *view);

static void pane_ctor(lv_fragment_t *self, void *args);

const lv_fragment_class_t settings_pane_host_cls = {
        .constructor_cb = pane_ctor,
        .create_obj_cb = create_obj,
        .instance_size = sizeof(lv_fragment_t),
};

static void pane_ctor(lv_fragment_t *self, void *args) {
    (void) self;
    (void) args;
}

static lv_obj_t *create_obj(lv_fragment_t *self, lv_obj_t *container) {
    (void) self;
    lv_obj_t *view = pref_pane_container(container);
    lv_obj_set_layout(view, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(view, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(view, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    pref_checkbox(view, locstr("Optimize for streaming (SOPS)"), &app_configuration->sops, false);
    pref_checkbox(view, locstr("Mute PC while streaming"), &app_configuration->localaudio, true);
    pref_checkbox(view, locstr("Reconnect automatically after Wake"), &app_configuration->wol_keep_retrying, false);
    pref_desc_label(view, locstr("After \"Wake\", keep trying until the computer answers, for up to two minutes."),
                    false);
    pref_checkbox(view, locstr("Quit the game when the stream ends"), &app_configuration->quitappafter, false);
    pref_checkbox(view, locstr("Resume a running game automatically"), &app_configuration->autoresume, false);
    pref_checkbox(view, locstr("Stats overlay on start"), &app_configuration->show_stats_on_start, false);
    /* Static: the dropdowns keep pointing at their entries. Filled again on every open. */
    static pref_dropdown_int_entry_t style_entries[STATS_STYLE_COUNT];
    style_entries[0] = (pref_dropdown_int_entry_t) {locstr("Detailed"), STATS_STYLE_DETAILED, true};
    style_entries[1] = (pref_dropdown_int_entry_t) {locstr("Compact"), STATS_STYLE_COMPACT, false};
    style_entries[2] = (pref_dropdown_int_entry_t) {locstr("Micro"), STATS_STYLE_MICRO, false};
    static pref_dropdown_int_entry_t position_entries[STATS_POS_COUNT];
    position_entries[0] = (pref_dropdown_int_entry_t) {locstr("Top left"), STATS_POS_TOP_LEFT, true};
    position_entries[1] = (pref_dropdown_int_entry_t) {locstr("Top"), STATS_POS_TOP_CENTER, false};
    position_entries[2] = (pref_dropdown_int_entry_t) {locstr("Top right"), STATS_POS_TOP_RIGHT, false};
    position_entries[3] = (pref_dropdown_int_entry_t) {locstr("Bottom left"), STATS_POS_BOTTOM_LEFT, false};
    position_entries[4] = (pref_dropdown_int_entry_t) {locstr("Bottom"), STATS_POS_BOTTOM_CENTER, false};
    position_entries[5] = (pref_dropdown_int_entry_t) {locstr("Bottom right"), STATS_POS_BOTTOM_RIGHT, false};

    lv_obj_t *style_row = pref_focus_row(view, locstr("Statistics style"));
    lv_obj_t *style_dropdown = pref_dropdown_int(style_row, style_entries, STATS_STYLE_COUNT,
                                                 &app_configuration->stats_style, NULL);
    pref_style_inline_control(style_dropdown);
    pref_row_bind_control(style_row, style_dropdown);
    pref_desc_label(view, locstr("Micro shows only FPS, decode time and temperature in a small tag."), false);

    lv_obj_t *position_row = pref_focus_row(view, locstr("Statistics position"));
    lv_obj_t *position_dropdown = pref_dropdown_int(position_row, position_entries, STATS_POS_COUNT,
                                                    &app_configuration->stats_position, NULL);
    pref_style_inline_control(position_dropdown);
    pref_row_bind_control(position_row, position_dropdown);
    return view;
}
