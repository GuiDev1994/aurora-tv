#pragma once

#include "lvgl.h"
#include "coverloader.h"
#include "backend/apploader/apploader.h"
#include "uuidstr.h"

typedef struct app_t app_t;

typedef struct {
    lv_style_t cover;
    lv_style_t btn;
    lv_style_transition_dsc_t tr_pressed;
    lv_style_transition_dsc_t tr_released;
    lv_img_dsc_t fav_indicator_src;
    lv_img_dsc_t defcover_src;
} appitem_styles_t;


typedef struct {
    lv_fragment_t base;
    app_t *global;
    uuidstr_t uuid;

    int def_app;
    bool def_app_launched;

    bool show_hidden_apps;

    apploader_t *apploader;
    coverloader_t *coverloader;
    apploader_cb_t apploader_cb;

    apploader_list_t *apploader_apps;
    const char *apploader_error;

    lv_obj_t *applist, *appload, *apperror;
    /** Gamepad hints under the game grid (A play, Y options, B top bar). */
    lv_obj_t *hints;
    lv_obj_t *errortitle, *errorhint, *errordetail;
    lv_obj_t *actions;

    lv_obj_t *quit_progress;
    /** The game to start once the running one has closed. 0: none. */
    int switch_app_id;

    /** Text under the spinner. The strings are translated once per view. */
    lv_obj_t *apploadlabel;
    const char *str_connecting, *str_loading;
    /** Spinner and elapsed time on the "Waking computer" screen. */
    lv_obj_t *wake_row, *wake_elapsed;

    // Set from the moment "Wake" is pressed: the timer updates the elapsed time and polls the host
    // until it answers or WAKE_RETRY_TIMEOUT_MS passes. Cleared by wake_retry_stop().
    lv_timer_t *wake_retry_timer;
    uint32_t wake_retry_started, wake_poll_last;
    bool wake_poll_active;
    /** "Reconnect automatically after Wake" as it was when Wake was pressed. */
    bool wake_auto;
    /** "Retry" was pressed and the host has not answered yet. */
    bool connecting;
    /** Why the last wake failed, shown on the Offline screen. NULL if there is nothing to say. */
    const char *wake_note;

    appitem_styles_t appitem_style;
    int col_count;
    lv_coord_t col_width, col_height;
    int focus_backup;
} apps_fragment_t;

typedef struct {
    int app_id;
    apps_fragment_t *controller;
    const appitem_styles_t *styles;
    lv_obj_t *play_indicator;
    lv_obj_t *title;
} appitem_viewholder_t;

typedef struct {
    app_t *global;
    uuidstr_t host;
    int def_app;
} apps_fragment_arg_t;

extern const lv_fragment_class_t apps_controller_class;

/** The dark card of the game's menus: caption, title and an optional line under it. Returns its content, for
 *  apps_menu_row(). */
lv_obj_t *apps_menu_card(const char *caption, const char *title, const char *detail);

/** One row of that card. `icon` may be NULL, and `action` becomes the row's user data. */
lv_obj_t *apps_menu_row(lv_obj_t *content, const char *icon, const char *label, lv_color_t accent, bool primary,
                        void *action);

/** Move focus into the game grid. */
void apps_focus_rail(apps_fragment_t *controller);
