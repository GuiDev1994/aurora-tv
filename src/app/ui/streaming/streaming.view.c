#include "streaming.controller.h"
#include "pacing_graph.h"
#include "picture_film.h"
#include "app.h"

#include <string.h>

#include "util/i18n.h"
#include "util/font.h"
#include "util/log_overlay.h"
#include "hints.h"
#include "ui/common/button_hint.h"
#include "lvgl/font/material_icons_regular_symbols.h"

#include "lvgl/ext/lv_child_group.h"
#include "lvgl/theme/lv_theme_moonlight.h"

static lv_obj_t *stat_label(lv_obj_t *parent, const char *title);

static lv_obj_t *overlay_title(lv_obj_t *parent, const char *title, streaming_controller_t *controller);

static lv_obj_t *stats_header_buttons(lv_obj_t *parent, streaming_controller_t *controller);

static lv_obj_t *stats_header_btn(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol);

static lv_obj_t *gfn_metric_box(lv_obj_t *parent, const char *unit, const char *caption);

static lv_obj_t *gfn_section_title(lv_obj_t *parent, const char *title);

static lv_obj_t *gfn_kv_row(lv_obj_t *parent, const char *key);

static lv_obj_t *dock_page(lv_obj_t *dock);

static void dock_hint_bar_wrap(lv_obj_t *bar);

static lv_obj_t *dock_card(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                           const char *label, ui_button_t button);

static lv_obj_t *dock_row_btn(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                              const char *label);

static lv_obj_t *dock_pill(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                           const char *label, lv_color_t color);

lv_obj_t *streaming_scene_create(lv_fragment_t *self, lv_obj_t *parent) {
    streaming_controller_t *controller = (streaming_controller_t *) self;
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(obj, LV_PCT(100), LV_PCT(100));
    controller->detached_root = obj;
    /* First child: over the video, under every other part of the stream's UI. */
    controller->picture_film = picture_film_create(obj);

    lv_obj_t *hint = lv_label_create(obj);
    lv_obj_set_style_pad_all(hint, LV_DPX(20), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_label_set_text_fmt(hint, locstr("Hint: %s"), hints_obtain());
    controller->hint = hint;

    lv_obj_t *overlay = lv_obj_create(obj);
    lv_obj_remove_style_all(overlay);
    controller->overlay = overlay;

    controller->group = lv_group_create();
    lv_obj_add_event_cb(overlay, cb_child_group_add, LV_EVENT_CHILD_CREATED, controller->group);

    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));

    /* The video stays full size behind the menu; this box only anchors the stats panel. */
    lv_obj_t *video = lv_obj_create(overlay);
    lv_obj_remove_style_all(video);
    lv_obj_set_size(video, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(video, LV_OBJ_FLAG_CLICKABLE);
    controller->video = video;

    /* ProsperoLight's test pattern, left of the dock while a calibration row is focused. */
    controller->picture_pattern = picture_pattern_create(overlay);
    lv_obj_set_size(controller->picture_pattern, LV_PCT(42), LV_PCT(72));
    lv_obj_align(controller->picture_pattern, LV_ALIGN_LEFT_MID, LV_DPX(32), 0);

    /* Gamepad dock on the right edge: big cards with the button that also triggers them. */
    lv_obj_t *dock = lv_obj_create(overlay);
    lv_obj_remove_style_all(dock);
    lv_obj_set_size(dock, streaming_dock_width(), LV_PCT(100));
    lv_obj_align(dock, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(dock, lv_color_hex(0x0E1116), 0);
    lv_obj_set_style_bg_opa(dock, LV_OPA_90, 0);
    lv_obj_set_style_border_side(dock, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(dock, LV_DPX(1), 0);
    lv_obj_set_style_border_color(dock, lv_color_hex(0x2A2E37), 0);
    lv_obj_set_style_text_color(dock, lv_color_white(), 0);
    lv_obj_clear_flag(dock, LV_OBJ_FLAG_SCROLLABLE);
    /* Clicks on the dock's background must not reach the overlay, which closes the menu. */
    lv_obj_add_flag(dock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(dock, LV_OBJ_FLAG_EVENT_BUBBLE);
    controller->dock = dock;
    controller->actions = dock;

    /* Main page */
    lv_obj_t *page = dock_page(dock);
    controller->page_main = page;

    lv_obj_t *caption = lv_label_create(page);
    lv_obj_set_style_text_font(caption, lv_theme_get_font_small(page), 0);
    lv_obj_set_style_text_color(caption, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(caption, locstr("Now playing"));

    lv_obj_t *title = lv_label_create(page);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_style_text_font(title, lv_theme_get_font_large(page), 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_label_set_text(title, controller->app_name[0] ? controller->app_name : "-");

    lv_obj_t *cards = lv_obj_create(page);
    lv_obj_remove_style_all(cards);
    lv_obj_set_size(cards, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cards, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(cards, LV_DPX(10), 0);
    lv_obj_set_style_pad_top(cards, LV_DPX(8), 0);
    lv_obj_clear_flag(cards, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cards, LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    controller->kbd_btn = dock_card(cards, controller, MAT_SYMBOL_KEYBOARD, locstr("Keyboard"), UI_BUTTON_Y);
    controller->vmouse_btn = dock_card(cards, controller, MAT_SYMBOL_MOUSE, locstr("Mouse"), UI_BUTTON_X);
    controller->shortcuts_btn = dock_card(cards, controller, MAT_SYMBOL_BOLT, locstr("Shortcuts"), UI_BUTTON_LB);
    controller->stats_btn = dock_card(cards, controller, MAT_SYMBOL_BAR_CHART, locstr("Stats"), UI_BUTTON_RB);

    /* An on/off row like the Stats card above it: blue while the log shows, no chevron. */
    controller->log_btn = dock_row_btn(page, controller, MAT_SYMBOL_INFO, locstr("On-screen log"));
    lv_obj_set_style_bg_color(controller->log_btn, lv_color_hex(0x2563EB), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(controller->log_btn, lv_color_hex(0x2563EB), LV_STATE_CHECKED | LV_STATE_FOCUS_KEY);
    lv_obj_del(lv_obj_get_child(controller->log_btn, -1));

    lv_obj_t *settings_btn = dock_row_btn(page, controller, MAT_SYMBOL_SETTINGS, locstr("Settings"));
    controller->settings_btn = settings_btn;

    lv_obj_t *spacer = lv_obj_create(page);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_width(spacer, LV_PCT(100));
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *session_row = lv_obj_create(page);
    lv_obj_remove_style_all(session_row);
    lv_obj_set_size(session_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(session_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(session_row, LV_DPX(10), 0);
    lv_obj_clear_flag(session_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(session_row, LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    controller->suspend_btn = dock_pill(session_row, controller, MAT_SYMBOL_LOGOUT, locstr("Disconnect"),
                                        lv_color_hex(0x2A2E37));
    controller->quit_btn = dock_pill(session_row, controller, MAT_SYMBOL_POWER_SETTINGS_NEW, locstr("Quit game"),
                                     lv_color_hex(0xB3261E));

    lv_obj_t *hints = button_hint_bar_create(page);
    dock_hint_bar_wrap(hints);
    button_hint_bar_add(hints, UI_BUTTON_A, locstr("Select"));
    button_hint_bar_add(hints, UI_BUTTON_B, locstr("Return to game"));

    /* Shortcuts page: filled by the controller each time it opens. */
    lv_obj_t *sc_page = dock_page(dock);
    controller->page_shortcuts = sc_page;
    lv_obj_add_flag(sc_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *sc_title = lv_label_create(sc_page);
    lv_obj_set_style_text_font(sc_title, lv_theme_get_font_large(sc_page), 0);
    lv_label_set_text(sc_title, locstr("Shortcuts"));

    lv_obj_t *sc_list = lv_obj_create(sc_page);
    lv_obj_remove_style_all(sc_list);
    lv_obj_set_width(sc_list, LV_PCT(100));
    lv_obj_set_flex_grow(sc_list, 1);
    lv_obj_set_flex_flow(sc_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(sc_list, LV_DPX(6), 0);
    lv_obj_set_style_pad_all(sc_list, LV_DPX(4), 0);
    lv_obj_set_scroll_dir(sc_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc_list, LV_SCROLLBAR_MODE_OFF);
    controller->shortcuts_list = sc_list;

    lv_obj_t *sc_hints = button_hint_bar_create(sc_page);
    dock_hint_bar_wrap(sc_hints);
    button_hint_bar_add(sc_hints, UI_BUTTON_A, locstr("Send"));
    button_hint_bar_add(sc_hints, UI_BUTTON_Y, locstr("Delete"));
    button_hint_bar_add(sc_hints, UI_BUTTON_B, locstr("Back"));

    /* Quick settings page: rows filled by the controller each time it opens. */
    lv_obj_t *quick_page = dock_page(dock);
    controller->page_quick = quick_page;
    lv_obj_add_flag(quick_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *quick_title = lv_label_create(quick_page);
    lv_obj_set_style_text_font(quick_title, lv_theme_get_font_large(quick_page), 0);
    lv_label_set_text(quick_title, locstr("Settings"));

    lv_obj_t *quick_list = lv_obj_create(quick_page);
    lv_obj_remove_style_all(quick_list);
    lv_obj_set_width(quick_list, LV_PCT(100));
    lv_obj_set_flex_grow(quick_list, 1);
    lv_obj_set_flex_flow(quick_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(quick_list, LV_DPX(6), 0);
    lv_obj_set_style_pad_all(quick_list, LV_DPX(4), 0);
    lv_obj_set_scroll_dir(quick_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(quick_list, LV_SCROLLBAR_MODE_OFF);
    controller->quick_list = quick_list;

    lv_obj_t *quick_hints = button_hint_bar_create(quick_page);
    dock_hint_bar_wrap(quick_hints);
    button_hint_bar_add(quick_hints, UI_BUTTON_A, locstr("Change"));
    button_hint_bar_add(quick_hints, UI_BUTTON_B, locstr("Back"));
    lv_obj_t *quick_arrows = lv_label_create(quick_hints);
    lv_obj_set_style_text_font(quick_arrows, lv_theme_get_font_small(quick_hints), 0);
    lv_obj_set_style_text_color(quick_arrows, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(quick_arrows, locstr("Left/Right: adjust"));

    streaming_stats_create(controller, overlay);

    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    streaming_overlay_resized(controller);

    /* Settings → Show logs ON: force Live when the stream UI mounts. */
    log_overlay_reassert();

    // We return overlay instead of obj, and will delete the obj manually
    return overlay;
}

void streaming_stats_create(streaming_controller_t *controller, lv_obj_t *parent) {
    lv_obj_t *stats = lv_obj_create(parent);
    lv_obj_remove_style_all(stats);
    lv_obj_set_style_text_color(stats, lv_color_white(), 0);
    lv_obj_set_style_pad_gap(stats, LV_DPX(5), 0);
    lv_obj_set_style_bg_color(stats, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(stats, LV_OPA_40, 0);
    lv_obj_set_style_bg_opa(stats, LV_OPA_30, LV_STATE_USER_1);
    lv_obj_set_user_data(stats, controller);

    if (app_configuration->stats_style == STATS_STYLE_MICRO) {
        /* Micro: a small pill with the quality dot, FPS, bitrate and the TV's temperature. Its buttons show only
         * with the menu (hidden while pinned, streaming_stats_fit). */
        lv_obj_set_size(stats, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(stats, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(stats, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(stats, LV_DPX(8), 0);
        lv_obj_set_style_pad_ver(stats, LV_DPX(3), 0);
        lv_obj_set_style_pad_gap(stats, LV_DPX(5), 0);
        lv_obj_set_style_radius(stats, LV_DPX(10), 0);
        lv_obj_set_style_bg_opa(stats, LV_OPA_50, 0);
        lv_obj_set_style_bg_opa(stats, LV_OPA_40, LV_STATE_USER_1);

        lv_obj_t *quality_dot = lv_label_create(stats);
        lv_label_set_text(quality_dot, "\u25CF");
        lv_obj_set_style_text_color(quality_dot, lv_palette_main(LV_PALETTE_GREEN), 0);
        lv_obj_set_style_text_font(quality_dot, lv_theme_get_font_small(stats), 0);
        controller->stats_quality_indicator = quality_dot;

        controller->stats_compact_label = lv_label_create(stats);
        lv_label_set_text(controller->stats_compact_label, "-");
        lv_obj_set_style_text_font(controller->stats_compact_label, lv_theme_get_font_small(stats), 0);

        stats_header_buttons(stats, controller);

        memset(&controller->stats_items, 0, sizeof(controller->stats_items));
    } else if (app_configuration->stats_style == STATS_STYLE_COMPACT) {
        /* Artemis lite mode: slim horizontal bar at top, full width, single line */
        lv_obj_set_size(stats, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(stats, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(stats, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(stats, LV_DPX(12), 0);
        lv_obj_set_style_pad_ver(stats, LV_DPX(6), 0);
        lv_obj_set_style_pad_bottom(stats, LV_DPX(6), 0);

        /* Quality indicator as colored label (●): green/yellow/red by latency */
        lv_obj_t *quality_dot = lv_label_create(stats);
        lv_label_set_text(quality_dot, "\u25CF");  /* ● U+25CF BLACK CIRCLE */
        lv_obj_set_style_text_color(quality_dot, lv_palette_main(LV_PALETTE_GREEN), 0);
        lv_obj_set_style_text_font(quality_dot, lv_theme_get_font_small(stats), 0);
        controller->stats_quality_indicator = quality_dot;

        controller->stats_compact_label = lv_label_create(stats);
        lv_label_set_text(controller->stats_compact_label, "-");
        lv_obj_set_style_text_font(controller->stats_compact_label, lv_theme_get_font_small(stats), 0);
        lv_obj_set_flex_grow(controller->stats_compact_label, 1);

        stats_header_buttons(stats, controller);

        memset(&controller->stats_items, 0, sizeof(controller->stats_items));
    } else {
        lv_obj_set_width(stats, LV_DPX(280));
        lv_obj_set_height(stats, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(stats, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_bottom(stats, LV_DPX(6), 0);
        lv_obj_set_style_pad_gap(stats, LV_DPX(2), 0);
        lv_obj_set_style_radius(stats, LV_DPX(6), 0);
        controller->stats_items.header = overlay_title(stats, locstr("Performance"), controller);
        lv_obj_set_flex_grow(controller->stats_items.header, 0);
        controller->stats_compact_label = NULL;
        controller->stats_quality_indicator = NULL;

        lv_obj_t *metrics = lv_obj_create(stats);
        lv_obj_remove_style_all(metrics);
        lv_obj_set_width(metrics, LV_PCT(100));
        lv_obj_set_height(metrics, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(metrics, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_hor(metrics, LV_DPX(6), 0);
        lv_obj_set_style_pad_gap(metrics, LV_DPX(4), 0);
        controller->stats_items.game_fps = gfn_metric_box(metrics, locstr("FPS"), locstr("Game"));
        controller->stats_items.total_ms = gfn_metric_box(metrics, "ms", locstr("Latency"));
        controller->stats_items.ping = gfn_metric_box(metrics, "ms", locstr("Ping"));

        gfn_section_title(stats, locstr("Network"));
        controller->stats_items.frame_loss = gfn_kv_row(stats, locstr("Frame loss"));
        controller->stats_items.bandwidth = gfn_kv_row(stats, locstr("Bandwidth"));

        lv_obj_t *divider = lv_obj_create(stats);
        lv_obj_remove_style_all(divider);
        lv_obj_set_size(divider, LV_PCT(100), LV_DPX(1));
        lv_obj_set_style_bg_color(divider, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(divider, LV_OPA_20, 0);
        lv_obj_set_style_pad_ver(divider, LV_DPX(4), 0);

        gfn_section_title(stats, locstr("Stream"));
        controller->stats_items.resolution = gfn_kv_row(stats, locstr("Resolution"));
        controller->stats_items.codec = gfn_kv_row(stats, locstr("Video"));
        controller->stats_items.decoder = gfn_kv_row(stats, locstr("Video backend"));
        controller->stats_items.host_latency = gfn_kv_row(stats, locstr("Host processing latency"));
        controller->stats_items.vdec_latency = gfn_kv_row(stats, locstr("Decoder latency"));
        controller->stats_items.cpu_ram = gfn_kv_row(stats, locstr("CPU / RAM"));
        controller->stats_items.audio = gfn_kv_row(stats, locstr("Audio"));
        controller->stats_items.pacing = pacing_graph_create(stats, gfn_kv_row(stats, locstr("Frame pacing")));
    }

    controller->stats = stats;
    streaming_stats_fit(controller);
}

void streaming_styles_init(streaming_controller_t *controller) {
    lv_theme_t *theme = lv_disp_get_default()->theme;

    lv_style_init(&controller->overlay_button_style);
    lv_style_set_shadow_ofs_y(&controller->overlay_button_style, LV_DPX(3));
    lv_style_set_shadow_width(&controller->overlay_button_style, LV_DPX(4));
    lv_style_set_shadow_color(&controller->overlay_button_style, lv_color_black());
    lv_style_set_shadow_opa(&controller->overlay_button_style, LV_OPA_30);
    lv_style_set_radius(&controller->overlay_button_style, LV_DPX(8));
    lv_style_set_pad_hor(&controller->overlay_button_style, LV_DPX(15));
    lv_style_set_pad_ver(&controller->overlay_button_style, LV_DPX(10));
    lv_style_init(&controller->overlay_button_style_focused);
    lv_style_set_outline_color(&controller->overlay_button_style_focused, lv_palette_lighten(LV_PALETTE_BLUE, 3));

    lv_style_init(&controller->overlay_button_label_style);
    lv_style_set_text_font(&controller->overlay_button_label_style, theme->font_small);
}

void streaming_styles_reset(streaming_controller_t *controller) {
    lv_style_reset(&controller->overlay_button_style);
    lv_style_reset(&controller->overlay_button_style_focused);
    lv_style_reset(&controller->overlay_button_label_style);
}

void streaming_overlay_resized(streaming_controller_t *controller) {
    lv_obj_update_layout(controller->actions);
    lv_obj_update_layout(controller->overlay);
}

static lv_obj_t *gfn_metric_box(lv_obj_t *parent, const char *unit, const char *caption) {
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_flex_grow(box, 1);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(box, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_10, 0);
    lv_obj_set_style_radius(box, LV_DPX(4), 0);
    lv_obj_set_style_pad_ver(box, LV_DPX(4), 0);
    lv_obj_set_style_pad_hor(box, LV_DPX(2), 0);
    lv_obj_set_style_pad_gap(box, LV_DPX(0), 0);

    lv_obj_t *value = lv_label_create(box);
    lv_label_set_text(value, "-");
    lv_obj_set_style_text_font(value, lv_theme_get_font_normal(box), 0);
    lv_obj_set_style_text_color(value, lv_color_white(), 0);

    lv_obj_t *unit_lbl = lv_label_create(box);
    lv_label_set_text_fmt(unit_lbl, "(%s)", unit);
    lv_obj_set_style_text_font(unit_lbl, lv_theme_get_font_small(box), 0);
    lv_obj_set_style_text_opa(unit_lbl, LV_OPA_70, 0);

    lv_obj_t *cap = lv_label_create(box);
    lv_label_set_text(cap, caption);
    lv_obj_set_style_text_font(cap, lv_theme_get_font_small(box), 0);
    lv_obj_set_style_text_opa(cap, LV_OPA_80, 0);
    return value;
}

static lv_obj_t *gfn_section_title(lv_obj_t *parent, const char *title) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, title);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_pad_hor(label, LV_DPX(8), 0);
    lv_obj_set_style_pad_top(label, LV_DPX(2), 0);
    lv_obj_set_style_text_font(label, lv_theme_get_font_small(label), 0);
    return label;
}

static lv_obj_t *gfn_kv_row(lv_obj_t *parent, const char *key) {
    return stat_label(parent, key);
}

static lv_obj_t *stat_label(lv_obj_t *parent, const char *title) {
    lv_obj_t *container = lv_obj_create(parent);
    lv_obj_remove_style_all(container);
    lv_obj_set_size(container, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(container, LV_DPX(8), 0);
    lv_obj_set_flex_flow(container, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_flex_main_place(container, LV_FLEX_ALIGN_SPACE_BETWEEN, 0);
    lv_obj_t *label = lv_label_create(container);
    lv_label_set_text(label, title);
    lv_obj_set_style_text_font(label, lv_theme_get_font_small(container), 0);
    lv_obj_t *value = lv_label_create(container);
    lv_obj_set_style_text_font(value, lv_theme_get_font_small(container), 0);
    return value;
}

static lv_obj_t *overlay_title(lv_obj_t *parent, const char *title, streaming_controller_t *controller) {
    lv_obj_t *stats_title = lv_label_create(parent);
    lv_label_set_text_static(stats_title, title);
    lv_obj_set_width(stats_title, LV_PCT(100));
    lv_obj_set_flex_grow(stats_title, 0);
    lv_obj_set_style_bg_opa(stats_title, LV_OPA_20, 0);
    lv_obj_set_style_bg_color(stats_title, lv_color_black(), 0);
    lv_obj_set_style_pad_hor(stats_title, LV_DPX(8), 0);
    lv_obj_set_style_pad_ver(stats_title, LV_DPX(4), 0);
    lv_obj_t *buttons = stats_header_buttons(stats_title, controller);
    lv_obj_align(buttons, LV_ALIGN_RIGHT_MID, 0, 0);
    return stats_title;
}

/* Layout toggle then pin, left to right — also their order in the focus group. */
static lv_obj_t *stats_header_buttons(lv_obj_t *parent, streaming_controller_t *controller) {
    bool compact = app_configuration->stats_style != STATS_STYLE_DETAILED;
    lv_obj_t *row = lv_obj_create(parent);
    controller->stats_buttons = row;
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    // Full-mode buttons draw 5 DPX past their box, and the focus outline 4: space them out, don't clip either
    lv_obj_set_style_pad_gap(row, compact ? LV_DPX(5) : LV_DPX(16), 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    /* The next style: the micro pill goes back to the full panel. */
    bool last = app_configuration->stats_style == STATS_STYLE_MICRO;
    controller->stats_compact_btn = stats_header_btn(row, controller, last ? MAT_SYMBOL_OPEN_IN_FULL
                                                                           : MAT_SYMBOL_CLOSE_FULLSCREEN);
    controller->stats_pin = stats_header_btn(row, controller, MAT_SYMBOL_PUSH_PIN);
    return row;
}

static lv_obj_t *stats_header_btn(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_group_remove_obj(btn);
    lv_group_add_obj(controller->group, btn);
    lv_obj_add_style(btn, &controller->overlay_button_style_focused, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_radius(btn, LV_DPX(4), 0);
    lv_obj_set_style_text_opa(btn, LV_OPA_50, 0);
    lv_obj_set_style_text_opa(btn, LV_OPA_COVER, LV_STATE_CHECKED);
    if (app_configuration->stats_style != STATS_STYLE_DETAILED) {
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_all(btn, LV_DPX(4), 0);
    } else {
        lv_obj_set_style_bg_color(btn, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_20, 0);
        lv_obj_set_style_pad_all(btn, 0, 0);
        lv_obj_set_style_transform_width(btn, LV_DPX(5), 0);
        lv_obj_set_style_transform_height(btn, LV_DPX(5), 0);

        lv_obj_set_style_transform_width(btn, LV_DPX(5), LV_STATE_PRESSED);
        lv_obj_set_style_transform_height(btn, LV_DPX(5), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_40, LV_STATE_PRESSED);

        lv_obj_set_style_bg_color(btn, lv_color_black(), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_10, LV_STATE_CHECKED);

        // The focus outline takes the enlarged background's place, so it fits the title's padding
        lv_obj_set_style_transform_width(btn, 0, LV_STATE_FOCUS_KEY);
        lv_obj_set_style_transform_height(btn, 0, LV_STATE_FOCUS_KEY);
    }
    lv_obj_set_ext_click_area(btn, LV_DPX(5));

    lv_obj_t *content = lv_img_create(btn);
    lv_obj_set_style_text_font(content, lv_theme_moonlight_get_iconfont_small(content), 0);
    lv_img_set_src(content, symbol);
    return btn;
}

lv_coord_t streaming_dock_width(void) {
    lv_coord_t hor = lv_disp_get_hor_res(lv_disp_get_default());
    lv_coord_t width = hor * 30 / 100;
    return width < LV_DPX(260) ? LV_DPX(260) : width;
}

/* Places the stats where Settings -> "Statistics position" says. While the menu dock is on the
 * right edge, the right and centre spots leave it clear, pinned or not. */
void streaming_stats_fit(streaming_controller_t *controller) {
    lv_obj_t *stats = controller->stats;
    if (stats == NULL) {
        return;
    }
    bool pinned = lv_obj_get_parent(stats) == lv_layer_top();
    bool beside_dock = !pinned || streaming_overlay_shown();
    lv_coord_t dock = beside_dock ? streaming_dock_width() : 0;
    int pos = app_configuration->stats_position;
    if (pos < 0 || pos >= STATS_POS_COUNT) {
        pos = STATS_POS_TOP_LEFT;
    }
    bool bottom = pos >= STATS_POS_BOTTOM_LEFT;
    int column = pos % 3; /* 0 left, 1 centre, 2 right */

    if (app_configuration->stats_style == STATS_STYLE_COMPACT) {
        if (!beside_dock) {
            lv_obj_set_width(stats, LV_PCT(100));
        } else {
            lv_obj_set_width(stats, lv_disp_get_hor_res(lv_disp_get_default()) - dock);
        }
        lv_obj_align(stats, bottom ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_TOP_LEFT, 0, 0);
        return;
    }
    if (app_configuration->stats_style == STATS_STYLE_MICRO && controller->stats_buttons != NULL) {
        if (pinned) {
            lv_obj_add_flag(controller->stats_buttons, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(controller->stats_buttons, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_coord_t margin = app_configuration->stats_style == STATS_STYLE_MICRO ? LV_DPX(8) : LV_DPX(12);
    static const lv_align_t top[3] = {LV_ALIGN_TOP_LEFT, LV_ALIGN_TOP_MID, LV_ALIGN_TOP_RIGHT};
    static const lv_align_t low[3] = {LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_BOTTOM_MID, LV_ALIGN_BOTTOM_RIGHT};
    lv_coord_t x = column == 0 ? margin : column == 1 ? -dock / 2 : -margin - dock;
    lv_obj_align(stats, bottom ? low[column] : top[column], x, bottom ? -margin : margin);
}

static void dock_focus_style(lv_obj_t *btn) {
    lv_obj_set_style_border_width(btn, LV_DPX(3), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x3B82F6), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_width(btn, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_transform_width(btn, LV_DPX(2), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_transform_height(btn, LV_DPX(2), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_EVENT_BUBBLE);
}

static void dock_take_focus(lv_obj_t *btn, streaming_controller_t *controller) {
    if (lv_obj_get_group(btn) != NULL) {
        lv_group_remove_obj(btn);
    }
    lv_group_add_obj(controller->group, btn);
}

static lv_obj_t *dock_page(lv_obj_t *dock) {
    lv_obj_t *page = lv_obj_create(dock);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(page, LV_DPX(18), 0);
    lv_obj_set_style_pad_top(page, LV_DPX(22), 0);
    lv_obj_set_style_pad_bottom(page, LV_DPX(14), 0);
    lv_obj_set_style_pad_gap(page, LV_DPX(8), 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(page, LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    return page;
}

static lv_obj_t *dock_card(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                           const char *label, ui_button_t button) {
    lv_obj_t *card = lv_btn_create(parent);
    dock_take_focus(card, controller);
    dock_focus_style(card);
    /* Two per row: half the row minus half the gap. */
    lv_obj_set_size(card, LV_PCT(48), LV_DPX(72));
    lv_obj_set_style_radius(card, LV_DPX(12), 0);
    lv_obj_set_style_pad_all(card, LV_DPX(10), 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1C2028), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x2563EB), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x2A303B), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x2563EB), LV_STATE_CHECKED | LV_STATE_FOCUS_KEY);

    lv_obj_t *icon = lv_label_create(card);
    lv_obj_set_style_text_font(icon, lv_theme_moonlight_get_iconfont_large(card), 0);
    lv_label_set_text_static(icon, symbol);
    lv_obj_align(icon, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *text = lv_label_create(card);
    lv_obj_set_width(text, LV_PCT(100));
    lv_obj_set_style_text_font(text, lv_theme_get_font_small(card), 0);
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_label_set_text(text, label);
    lv_obj_align(text, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *cap = button_hint_cap(card, button);
    lv_obj_align(cap, LV_ALIGN_TOP_RIGHT, 0, 0);
    return card;
}

static lv_obj_t *dock_row_btn(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                              const char *label) {
    lv_obj_t *btn = lv_btn_create(parent);
    dock_take_focus(btn, controller);
    dock_focus_style(btn);
    lv_obj_set_size(btn, LV_PCT(100), LV_DPX(42));
    lv_obj_set_style_radius(btn, LV_DPX(12), 0);
    lv_obj_set_style_pad_hor(btn, LV_DPX(12), 0);
    lv_obj_set_style_pad_gap(btn, LV_DPX(10), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1C2028), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2A303B), LV_STATE_FOCUS_KEY);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon = lv_label_create(btn);
    lv_obj_set_style_text_font(icon, lv_theme_moonlight_get_iconfont_normal(btn), 0);
    lv_label_set_text_static(icon, symbol);

    lv_obj_t *text = lv_label_create(btn);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_text_font(text, lv_theme_get_font_normal(btn), 0);
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_label_set_text(text, label);

    lv_obj_t *chev = lv_label_create(btn);
    lv_obj_set_style_text_font(chev, lv_theme_moonlight_get_iconfont_normal(btn), 0);
    lv_obj_set_style_text_color(chev, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text_static(chev, MAT_SYMBOL_CHEVRON_RIGHT);
    return btn;
}

static lv_obj_t *dock_pill(lv_obj_t *parent, streaming_controller_t *controller, const char *symbol,
                           const char *label, lv_color_t color) {
    lv_obj_t *btn = lv_btn_create(parent);
    dock_take_focus(btn, controller);
    dock_focus_style(btn);
    lv_obj_set_height(btn, LV_DPX(48));
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(btn, LV_DPX(10), 0);
    lv_obj_set_style_pad_gap(btn, LV_DPX(6), 0);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, lv_color_white(), 0);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon = lv_label_create(btn);
    lv_obj_set_style_text_font(icon, lv_theme_moonlight_get_iconfont_small(btn), 0);
    lv_label_set_text_static(icon, symbol);

    lv_obj_t *text = lv_label_create(btn);
    lv_obj_set_style_text_font(text, lv_theme_get_font_small(btn), 0);
    lv_label_set_text(text, label);
    return btn;
}

lv_obj_t *streaming_shortcut_item(lv_obj_t *list, const char *name, const char *chord, bool custom) {
    lv_obj_t *btn = lv_btn_create(list);
    if (lv_obj_get_group(btn) != NULL) {
        lv_group_remove_obj(btn);
    }
    dock_focus_style(btn);
    lv_obj_set_size(btn, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(btn, LV_DPX(10), 0);
    lv_obj_set_style_pad_hor(btn, LV_DPX(12), 0);
    lv_obj_set_style_pad_ver(btn, LV_DPX(8), 0);
    lv_obj_set_style_pad_gap(btn, LV_DPX(2), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1C2028), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2A303B), LV_STATE_FOCUS_KEY);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *title = lv_label_create(btn);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_style_text_font(title, lv_theme_get_font_normal(btn), 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_label_set_text(title, name);

    if (chord != NULL) {
        lv_obj_t *keys = lv_label_create(btn);
        lv_obj_set_width(keys, LV_PCT(100));
        lv_obj_set_style_text_font(keys, lv_theme_get_font_small(btn), 0);
        lv_obj_set_style_text_color(keys, lv_color_hex(custom ? 0xF2C318 : 0x9CA3AF), 0);
        lv_label_set_long_mode(keys, LV_LABEL_LONG_DOT);
        lv_label_set_text(keys, chord);
    }
    return btn;
}

static void dock_hint_bar_wrap(lv_obj_t *bar) {
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(bar, LV_DPX(6), 0);
    lv_obj_set_style_pad_top(bar, LV_DPX(6), 0);
}
