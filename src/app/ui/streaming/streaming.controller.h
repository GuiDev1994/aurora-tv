#pragma once

#include <lvgl.h>

#include "client.h"
#include "stream/session.h"

typedef struct app_t app_t;

typedef struct {
    lv_fragment_t base;
    app_t *global;
    lv_obj_t *detached_root;
    lv_obj_t *hint;
    lv_obj_t *overlay;
    lv_group_t *group;
    lv_obj_t *progress;
    lv_obj_t *video;
    lv_obj_t *actions;
    lv_obj_t *kbd_btn, *vmouse_btn;
    lv_obj_t *suspend_btn, *quit_btn;
    /* Stream menu dock (right edge, over the full-size video) */
    lv_obj_t *dock;
    lv_obj_t *page_main, *page_shortcuts;
    lv_obj_t *shortcuts_btn, *stats_btn, *log_btn, *settings_btn;
    lv_obj_t *shortcuts_list;
    lv_group_t *shortcuts_group;
    /* Quick settings page (the dock's Settings row): its own group, like the shortcuts page. */
    lv_obj_t *page_quick, *quick_list;
    /* Picture calibration: the film over the video and the test pattern beside the menu. */
    lv_obj_t *picture_film, *picture_pattern;
    lv_group_t *quick_group;
    bool quick_dirty;
    lv_fragment_t *settings_fragment;
    char app_name[64];
    lv_obj_t *stats;
    struct {
        lv_obj_t *header;
        lv_obj_t *game_fps;
        lv_obj_t *total_ms;
        lv_obj_t *ping;
        lv_obj_t *frame_loss;
        lv_obj_t *bandwidth;
        lv_obj_t *resolution;
        lv_obj_t *codec;
        lv_obj_t *decoder;
        lv_obj_t *host_latency;
        lv_obj_t *vdec_latency;
        lv_obj_t *cpu_ram;
        lv_obj_t *audio;
        lv_obj_t *pacing;
    } stats_items;
    lv_obj_t *stats_compact_label;  /* Single-line stats: compact bar or micro pill */
    lv_obj_t *stats_quality_indicator;  /* Colored dot: green/yellow/red by latency */
    lv_obj_t *stats_pin;
    lv_obj_t *stats_compact_btn;  /* Cycles full panel -> compact bar -> micro pill */
    lv_obj_t *stats_buttons;  /* Row holding the two buttons; the micro pill hides it while pinned */
    lv_obj_t *notice, *notice_label;
    lv_obj_t *soft_kbd;
    lv_style_t overlay_button_style;
    lv_style_t overlay_button_style_focused;
    lv_style_t overlay_button_label_style;
    lv_point_t button_points[6];
} streaming_controller_t;

/* Usually references to SERVER_DATA and APP_LIST should not be kept, but in this struct, they will only be used once */
typedef struct {
    app_t *global;
    uuidstr_t uuid;
    APP_LIST app;
} streaming_scene_arg_t;

extern const lv_fragment_class_t streaming_controller_class;

lv_obj_t *streaming_scene_create(lv_fragment_t *self, lv_obj_t *parent);

/** Builds the stats panel in the layout app_configuration->stats_style selects. */
void streaming_stats_create(streaming_controller_t *controller, lv_obj_t *parent);

void streaming_styles_init(streaming_controller_t *controller);

void streaming_styles_reset(streaming_controller_t *controller);

void streaming_overlay_resized(streaming_controller_t *controller);

bool streaming_overlay_shown();

bool streaming_soft_keyboard_shown();

bool streaming_stats_shown();

bool streaming_refresh_stats();

void streaming_toggle_stats_pin(void);

void streaming_notice_show(const char *message);
/** Width of the stream menu dock on the right edge, in pixels. */
lv_coord_t streaming_dock_width(void);

/** Sizes the stats panel for where it sits: the compact bar stops at the dock while the menu is
 *  open, and runs the full width when pinned over the game. */
void streaming_stats_fit(streaming_controller_t *controller);

/** Shortcut editor (D-pad key picker) closed; saved is true when a new shortcut was stored. */
typedef void (*shortcut_editor_done_cb)(void *userdata, bool saved);

/** Opens the editor that builds a custom shortcut from up to SHORTCUT_MAX_KEYS keys and stores it
 *  in app_configuration->custom_shortcuts (aurora.ini [shortcuts]). */
void shortcut_editor_open(shortcut_editor_done_cb done, void *userdata);

/** One row of the shortcuts page; chord is the key text under the name (NULL for none). */
lv_obj_t *streaming_shortcut_item(lv_obj_t *list, const char *name, const char *chord, bool custom);
