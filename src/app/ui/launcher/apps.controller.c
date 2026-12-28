//
// Created by Mariotaku on 2021/08/31.
//

#include "app.h"
#include "appitem.view.h"
#include "apps.controller.h"
#include "launcher.controller.h"
#include "ui/streaming/streaming.controller.h"

#include "coverloader.h"
#include "game_settings.dialog.h"
#include "profile/game_settings.h"
#include "backend/apploader/apploader.h"
#include <errors.h>
#include <assert.h>

#include "lvgl/lv_ext_utils.h"
#include "lvgl/util/lv_app_utils.h"
#include "lv_gridview.h"

#include "util/user_event.h"
#include "util/i18n.h"
#include "pair.dialog.h"
#include "ui/common/progress_dialog.h"
#include "ui/common/button_hint.h"
#include "lvgl/theme/lv_theme_moonlight.h"
#include "lvgl/font/material_icons_regular_symbols.h"

#include "lvgl/theme/lv_theme_moonlight_colors.h"

#include <stdlib.h>
#include <string.h>

typedef void (*action_cb_t)(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index);

static lv_obj_t *apps_view(lv_fragment_t *self, lv_obj_t *container);

static void on_view_created(lv_fragment_t *self, lv_obj_t *view);

static void obj_will_delete(lv_fragment_t *self, lv_obj_t *obj);

static void on_destroy_view(lv_fragment_t *self, lv_obj_t *view);

static bool on_event(lv_fragment_t *self, int code, void *userdata);

static void host_info_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata);

static void send_wol_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata);

static void on_host_updated(const uuidstr_t *uuid, void *userdata);

static void on_host_removed(const uuidstr_t *uuid, void *userdata);

static void item_click_cb(lv_event_t *event);

static void item_longpress_cb(lv_event_t *event);

static void launcher_launch_game(apps_fragment_t *controller, const apploader_item_t *app);

static void launcher_start_game(apps_fragment_t *controller, const apploader_item_t *app);

static void switch_dialog_cb(lv_event_t *event);

static void launcher_toggle_fav(apps_fragment_t *controller, const apploader_item_t *app);

static void launcher_toggle_hidden(apps_fragment_t *controller, const apploader_item_t *app);

static void launcher_quit_game(apps_fragment_t *controller);

static void launcher_game_settings(apps_fragment_t *controller, const apploader_item_t *app);

static void applist_focus_enter(lv_event_t *event);

static void applist_focus_leave(lv_event_t *event);

static void gridview_focus_with_key_state(lv_obj_t *grid, int idx);

static void update_view_state(apps_fragment_t *controller);

static void appitem_bind(apps_fragment_t *controller, lv_obj_t *item, apploader_item_t *app);

static int adapter_item_count(lv_obj_t *, void *data);

static lv_obj_t *adapter_create_view(lv_obj_t *parent);

static void adapter_bind_view(lv_obj_t *, lv_obj_t *, void *data, int position);

static void quitgame_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata);

static void apps_controller_ctor(lv_fragment_t *self, void *args);

static void apps_controller_dtor(lv_fragment_t *self);

static void appload_started(void *userdata);

static void appload_loaded(apploader_list_t *apps, void *userdata);

static void appload_errored(int code, const char *error, void *userdata);

static void quit_dialog_cb(lv_event_t *event);

static void actions_click_cb(lv_event_t *event);

static void action_cb_wol(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index);

static void action_cb_host_reload(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index);

static void action_cb_pair(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index);

static void action_cb_wake_cancel(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index);

static void wake_retry_start(apps_fragment_t *controller);

static void wake_retry_stop(apps_fragment_t *controller);

static void wake_retry_tick(lv_timer_t *timer);

static void wake_poll_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata);

static void show_waking(apps_fragment_t *controller);

static void update_grid_config(apps_fragment_t *controller);

static int apps_grid_columns(int rows);

static void apps_rebuild_grid(apps_fragment_t *controller);

static void open_context_menu(apps_fragment_t *fragment, appitem_viewholder_t *holder);

static void context_menu_cancel_cb(lv_event_t *event);

static void context_menu_click_cb(lv_event_t *event);

static void app_detail_dialog(apps_fragment_t *fragment, const apploader_item_t *app);

static void app_detail_click_cb(lv_event_t *event);

static void set_actions(apps_fragment_t *controller, const char **labels, const action_cb_t *callbacks);

/**
 *
 * @param old_list
 * @param new_list
 * @param num_changes number of changes. It will be assigned to -1 if the whole dataset has been changed.
 * @return Allocated array of changes. It should be freed by caller.
 */
static lv_gridview_data_change_t *apps_list_detect_change(const apploader_list_t *old_list,
                                                          const apploader_list_t *new_list, int *num_changes);

static void applist_key_up_to_topbar(lv_event_t *event);

static void show_progress(apps_fragment_t *fragment, const char *text);

static void show_ok(apps_fragment_t *fragment);

static void show_error(apps_fragment_t *fragment, const char *title, const char *hint, const char *detail);

static int apps_raw_visible_count(apps_fragment_t *controller, apploader_list_t *list);

static apps_fragment_t *current_instance = NULL;

const static lv_gridview_adapter_t apps_adapter = {
        .item_count = adapter_item_count,
        .create_view = adapter_create_view,
        .bind_view = adapter_bind_view,
};
const static pcmanager_listener_t pc_listeners = {
        .updated = on_host_updated,
        .removed = on_host_removed,
};

const lv_fragment_class_t apps_controller_class = {
        .constructor_cb = apps_controller_ctor,
        .destructor_cb = apps_controller_dtor,
        .create_obj_cb = apps_view,
        .obj_will_delete_cb = obj_will_delete,
        .obj_created_cb = on_view_created,
        .obj_deleted_cb = on_destroy_view,
        .event_cb = on_event,
        .instance_size = sizeof(apps_fragment_t),
};

// Wake-on-LAN only starts the machine; the streaming service takes a while longer to listen.
// Poll for up to two minutes so a cold boot completes without the user pressing Retry.
#define WAKE_RETRY_TICK_MS 500
/* Pause between the end of one poll and the next. An offline host takes up to 5 s to time out. */
#define WAKE_RETRY_INTERVAL_MS 2000
#define WAKE_RETRY_TIMEOUT_MS 120000

static const char *action_labels_offline[] = {translatable("Wake"), translatable("Retry"), ""};
static const action_cb_t action_callbacks_offline[] = {action_cb_wol, action_cb_host_reload};
static const char *action_labels_error[] = {translatable("Retry"), ""};
static const action_cb_t action_callbacks_error[] = {action_cb_host_reload};
static const char *actions_unpaired[] = {translatable("Pair"), ""};
static const action_cb_t action_callbacks_unpaired[] = {action_cb_pair};
static const char *actions_apps_none[] = {""};
static const char *action_labels_waking[] = {translatable("Cancel"), ""};
static const action_cb_t action_callbacks_waking[] = {action_cb_wake_cancel};
static const char *action_labels_waking_manual[] = {translatable("Retry"), translatable("Cancel"), ""};
static const action_cb_t action_callbacks_waking_manual[] = {action_cb_host_reload, action_cb_wake_cancel};

static void apps_controller_ctor(lv_fragment_t *self, void *args) {
    apps_fragment_t *controller = (apps_fragment_t *) self;
    controller->apploader_cb.start = appload_started;
    controller->apploader_cb.data = appload_loaded;
    controller->apploader_cb.error = appload_errored;
    apps_fragment_arg_t *arg = args;
    controller->global = arg->global;
    controller->uuid = arg->host;
    controller->def_app = arg->def_app;
    controller->apploader = apploader_create(arg->global, &controller->uuid, &controller->apploader_cb, controller);

    appitem_style_init(&controller->appitem_style);
}

static void apps_controller_dtor(lv_fragment_t *self) {
    apps_fragment_t *fragment = (apps_fragment_t *) self;
    // The timer outlives the object tree, so it has to go before the fragment memory does.
    wake_retry_stop(fragment);
    appitem_style_deinit(&fragment->appitem_style);
    apploader_destroy(fragment->apploader);
    if (fragment->apploader_apps != NULL) {
        apploader_list_free(fragment->apploader_apps);
    }
}

static lv_obj_t *apps_view(lv_fragment_t *self, lv_obj_t *container) {
    apps_fragment_t *controller = (apps_fragment_t *) self;
    lv_obj_t *view = lv_obj_create(container);
    lv_obj_remove_style_all(view);
    lv_obj_add_flag(view, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(view, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scroll_dir(view, LV_DIR_NONE);
    lv_obj_set_style_bg_color(view, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(view, LV_OPA_COVER, 0);

    lv_obj_t *applist = controller->applist = lv_gridview_create(view);
    lv_obj_add_flag(applist, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_scroll_dir(applist, LV_DIR_VER);
    lv_obj_clear_flag(applist, LV_OBJ_FLAG_SCROLL_WITH_ARROW);
    lv_obj_set_scrollbar_mode(applist, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_hor(applist, lv_dpx(24), 0);
    lv_obj_set_style_pad_ver(applist, lv_dpx(16), 0);
    /* Room for the button hint bar under the last row. */
    lv_obj_set_style_pad_bottom(applist, lv_dpx(44), 0);
    lv_obj_set_style_pad_gap(applist, lv_dpx(12), 0);
    lv_obj_set_style_radius(applist, 0, 0);
    lv_obj_set_style_border_side(applist, LV_BORDER_SIDE_NONE, 0);
    lv_obj_set_style_bg_opa(applist, LV_OPA_TRANSP, 0);
    lv_obj_set_style_anim_time(applist, 220, 0);
    lv_obj_set_size(applist, LV_PCT(100), LV_PCT(100));
    lv_obj_align(applist, LV_ALIGN_TOP_MID, 0, 0);
    lv_gridview_set_key_focus_clamp(applist, true);
    lv_obj_update_layout(applist);

    lv_gridview_set_adapter(applist, &apps_adapter);

    lv_obj_t *hints = controller->hints = button_hint_bar_create(view);
    button_hint_bar_add(hints, UI_BUTTON_A, locstr("Play"));
    button_hint_bar_add(hints, UI_BUTTON_Y, locstr("Options"));
    button_hint_bar_add(hints, UI_BUTTON_B, locstr("Menu"));
    lv_obj_align(hints, LV_ALIGN_BOTTOM_RIGHT, -lv_dpx(24), -lv_dpx(12));
    lv_obj_add_flag(hints, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *appload = controller->appload = lv_spinner_create(view, 1000, 60);
    launcher_fragment_t *parent_controller = (launcher_fragment_t *) lv_fragment_get_parent(&controller->base);
    lv_group_add_obj(parent_controller->detail_group, appload);
    lv_obj_add_flag(appload, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(appload, lv_dpx(60), lv_dpx(60));
    lv_obj_center(appload);
    controller->str_connecting = locstr("Connecting...");
    controller->str_loading = locstr("Loading games...");
    lv_obj_t *apploadlabel = controller->apploadlabel = lv_label_create(view);
    lv_label_set_text_static(apploadlabel, controller->str_connecting);
    lv_obj_align(apploadlabel, LV_ALIGN_CENTER, 0, lv_dpx(60));

    lv_obj_t *apperror = controller->apperror = lv_obj_create(view);
    lv_obj_add_flag(apperror, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(apperror, LV_PCT(80), LV_PCT(60));
    lv_obj_center(apperror);
    lv_obj_set_flex_flow(apperror, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(apperror, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *errortitle = controller->errortitle = lv_label_create(apperror);
    lv_obj_set_width(errortitle, LV_PCT(100));
    lv_obj_set_style_text_font(errortitle, lv_theme_get_font_large(apperror), 0);
    lv_obj_t *errorlabel = controller->errorhint = lv_label_create(apperror);
    lv_obj_set_width(errorlabel, LV_PCT(100));
    lv_obj_t *wake_row = controller->wake_row = lv_obj_create(apperror);
    lv_obj_remove_style_all(wake_row);
    lv_obj_add_flag(wake_row, LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(wake_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wake_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wake_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(wake_row, LV_DPX(12), 0);
    lv_obj_set_style_pad_column(wake_row, LV_DPX(14), 0);
    lv_obj_t *wake_spinner = lv_spinner_create(wake_row, 1000, 60);
    /* Only decoration: keep it out of the group the theme may have added it to. */
    lv_group_remove_obj(wake_spinner);
    lv_obj_set_size(wake_spinner, LV_DPX(40), LV_DPX(40));
    lv_obj_set_style_arc_width(wake_spinner, LV_DPX(5), LV_PART_MAIN);
    lv_obj_set_style_arc_width(wake_spinner, LV_DPX(5), LV_PART_INDICATOR);
    controller->wake_elapsed = lv_label_create(wake_row);
    lv_label_set_text(controller->wake_elapsed, "0:00");
    lv_obj_t *errordetail = controller->errordetail = lv_label_create(apperror);
    lv_obj_set_style_border_width(errordetail, LV_DPX(2), 0);
    lv_obj_set_style_border_opa(errordetail, LV_OPA_50, 0);
    lv_obj_set_style_border_color(errordetail, lv_palette_main(LV_PALETTE_BLUE_GREY), 0);
    lv_obj_set_style_pad_all(errordetail, LV_DPX(10), 0);
    lv_obj_set_style_radius(errordetail, LV_DPX(20), 0);
    lv_obj_set_width(errordetail, LV_PCT(100));
    lv_obj_set_flex_grow(errordetail, 1);

    lv_obj_t *actions = controller->actions = lv_btnmatrix_create(apperror);
    lv_obj_set_style_outline_width(actions, 0, 0);
    lv_obj_set_style_outline_width(actions, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_pad_all(actions, LV_DPX(5), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_side(actions, LV_BORDER_SIDE_NONE, 0);
    const lv_font_t *font = lv_obj_get_style_text_font(actions, LV_PART_ITEMS);
    lv_obj_set_height(actions, lv_font_get_line_height(font) + LV_DPI_DEF / 10 + LV_DPX(5) * 2);
    lv_obj_set_style_max_width(actions, LV_PCT(100), 0);
    lv_obj_add_flag(actions, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_btnmatrix_set_btn_ctrl_all(actions, LV_BTNMATRIX_CTRL_CLICK_TRIG | LV_BTNMATRIX_CTRL_NO_REPEAT);

    set_actions(controller, actions_apps_none, NULL);

    return view;
}

static void on_view_created(lv_fragment_t *self, lv_obj_t *view) {
    LV_UNUSED(view);
    apps_fragment_t *controller = (apps_fragment_t *) self;
    controller->coverloader = coverloader_new(controller->global);
    pcmanager_register_listener(pcmanager, &pc_listeners, controller);
    lv_obj_t *applist = controller->applist;
    lv_obj_add_event_cb(applist, item_click_cb, LV_EVENT_SHORT_CLICKED, controller);
    lv_obj_add_event_cb(applist, item_longpress_cb, LV_EVENT_LONG_PRESSED, controller);
    lv_obj_add_event_cb(applist, applist_focus_enter, LV_EVENT_FOCUSED, controller);
    lv_obj_add_event_cb(applist, applist_focus_leave, LV_EVENT_DEFOCUSED, controller);
    lv_obj_add_event_cb(applist, applist_focus_leave, LV_EVENT_LEAVE, controller);
    lv_obj_add_event_cb(applist, applist_key_up_to_topbar, LV_EVENT_KEY | LV_EVENT_PREPROCESS, controller);
    lv_obj_add_event_cb(controller->actions, actions_click_cb, LV_EVENT_VALUE_CHANGED, controller);

    update_grid_config(controller);
    lv_obj_set_user_data(controller->applist, controller);

    const SERVER_STATE *state = pcmanager_state(pcmanager, &controller->uuid);
    if (state != NULL && state->code != SERVER_STATE_QUERYING) {
        pcmanager_request_update(pcmanager, &controller->uuid, host_info_cb, NULL);
        if (state->code == SERVER_STATE_AVAILABLE) {
            apploader_load(controller->apploader);
        }
    }
    current_instance = controller;
    if (controller->apploader_apps != NULL) {
        /* View recreated by apps_rebuild_grid(): the fragment kept its list, so show it
         * while the reload runs. update_view_state() leaves LOADING-with-a-list alone,
         * which would otherwise keep an empty grid under the spinner and error panel. */
        lv_gridview_set_data(controller->applist, controller->apploader_apps);
        show_ok(controller);
    }
    update_view_state(controller);
}

static void obj_will_delete(lv_fragment_t *self, lv_obj_t *obj) {
    LV_UNUSED(obj);
    apps_fragment_t *fragment = (apps_fragment_t *) self;
    apploader_cancel(fragment->apploader);
    fragment->def_app = 0;
}

static void update_grid_config(apps_fragment_t *controller) {
    lv_obj_t *applist = controller->applist;
    if (!applist) {
        return;
    }
    lv_obj_t *view = lv_obj_get_parent(applist);
    lv_obj_update_layout(view);
    lv_obj_update_layout(applist);
    lv_coord_t view_w = lv_obj_get_width(view);
    lv_coord_t view_h = lv_obj_get_height(view);
    if (view_w <= 0) {
        view_w = lv_disp_get_hor_res(NULL);
    }
    if (view_h <= 0) {
        view_h = lv_disp_get_ver_res(NULL);
    }
    const int row_count = app_configuration->launcher_grid_rows;
    const int col_count = apps_grid_columns(row_count);
    lv_coord_t pad_l = lv_obj_get_style_pad_left(applist, 0);
    lv_coord_t pad_r = lv_obj_get_style_pad_right(applist, 0);
    lv_coord_t pad_t = lv_obj_get_style_pad_top(applist, 0);
    lv_coord_t pad_b = lv_obj_get_style_pad_bottom(applist, 0);
    lv_coord_t gap_col = lv_obj_get_style_pad_column(applist, 0);
    lv_coord_t gap_row = lv_obj_get_style_pad_row(applist, 0);

    /* Fit row_count rows exactly into the visible height, so one page of the grid
     * always shows whole rows whatever layout is selected. */
    lv_coord_t row_height = (view_h - pad_t - pad_b - gap_row * (row_count - 1)) / row_count;
    if (row_height < LV_DPX(40)) {
        row_height = LV_MAX(LV_DPX(40), view_h / row_count);
    }

    /* Cover art assets are 600x800 (3:4, width:height). Derive the item *width*
     * from the row height instead of stretching the height to fill a square
     * column, so tiles match the source aspect without changing row height.
     * Columns are laid out as equal fr tracks by lv_gridview (see update_col_dsc
     * in lv_gridview.c) with LV_GRID_ALIGN_CENTER, so a narrower item is simply
     * centered within its track -- this is what gives the covers extra
     * horizontal breathing room, no explicit gap tweak needed. */
    lv_coord_t col_width = row_height * 600 / 800;
    lv_coord_t max_col_width = (view_w - pad_l - pad_r - gap_col * (col_count - 1)) / col_count;
    if (col_width > max_col_width) {
        col_width = max_col_width;
    }
    if (col_width < LV_DPX(40)) {
        col_width = LV_DPX(40);
    }
    /* When the width cap wins (3 × 1 at 1080p gives 592 px instead of 672), shrink the
     * tile back to 3:4 instead of letterboxing the cover inside a tall tile.
     * LV_GRID_ALIGN_CENTER centers it in the row. */
    lv_coord_t item_height = LV_MIN(row_height, col_width * 800 / 600);
    controller->col_count = col_count;
    controller->col_width = col_width;
    controller->col_height = item_height;
    lv_obj_set_size(applist, LV_PCT(100), LV_PCT(100));
    lv_gridview_set_config(applist, col_count, row_height, LV_GRID_ALIGN_CENTER, LV_GRID_ALIGN_CENTER);

    controller->appitem_style.defcover_src.header.w = col_width;
    controller->appitem_style.defcover_src.header.h = item_height;
}

/* Columns for each row count (Settings > Game grid; keep the labels in basic.pane.c in
 * sync). 8 × 3 is the original layout. 5 and 3 are the column counts whose 3:4 covers
 * come closest to filling a 16:9 screen at 2 and 1 rows. */
static int apps_grid_columns(int rows) {
    switch (rows) {
        case 1:
            return 3;
        case 2:
            return 5;
        default:
            return 8;
    }
}

/* lv_gridview cannot change its column count in place (clear_rows() skips the last
 * bound row and never recycles the focused item, so those keep their old grid cells),
 * and appitem_view() sizes each tile only once. Recreate the whole view instead; the
 * fragment keeps its app list and show_ok() restores the focused game. */
static void apps_rebuild_grid(apps_fragment_t *controller) {
    launcher_fragment_t *launcher = (launcher_fragment_t *) lv_fragment_get_parent(&controller->base);
    int focused = lv_gridview_get_focused_index(controller->applist);
    if (focused >= 0) {
        controller->focus_backup = focused;
    }
    /* This runs after Settings closed and gave focus back to the top bar. Deleting the
     * old view can focus the spinner in detail_group, and the launcher's FOCUSED handler
     * would then pull input down to the grid. */
    launcher->detail_changing = true;
    lv_fragment_recreate_obj(&controller->base);
    launcher->detail_changing = false;
}

static void on_destroy_view(lv_fragment_t *self, lv_obj_t *view) {
    LV_UNUSED(view);
    current_instance = NULL;
    apps_fragment_t *controller = (apps_fragment_t *) self;
    controller->show_hidden_apps = false;
    pcmanager_unregister_listener(pcmanager, &pc_listeners);
    coverloader_unref(controller->coverloader);
}

static bool on_event(lv_fragment_t *self, int code, void *userdata) {
    LV_UNUSED(userdata);
    apps_fragment_t *controller = (apps_fragment_t *) self;
    switch (code) {
        case USER_SIZE_CHANGED: {
            update_grid_config(controller);
            lv_gridview_rebind(controller->applist);
            break;
        }
        case USER_LAUNCHER_GRID_CHANGED: {
            if (controller->col_count != apps_grid_columns(app_configuration->launcher_grid_rows)) {
                apps_rebuild_grid(controller);
            }
            break;
        }
        case USER_SHOW_HIDDEN_APPS: {
            ui_userevent_t *event = userdata;
            if (uuidstr_t_equals_t(&controller->uuid, event->data1)) {
                controller->show_hidden_apps = true;
                apploader_load(controller->apploader);
            }
            free(event->data1);
            return true;
        }
        default:
            break;
    }
    return false;
}

static void on_host_updated(const uuidstr_t *uuid, void *userdata) {
    apps_fragment_t *controller = (apps_fragment_t *) userdata;
    if (controller != current_instance) { return; }
    if (!uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    const SERVER_STATE *state = pcmanager_state(pcmanager, uuid);
    if (state == NULL) { return; }
    if (state->code & SERVER_STATE_ONLINE) {
        wake_retry_stop(controller);
        controller->wake_note = NULL;
        controller->connecting = false;
    }
    if (state->code == SERVER_STATE_AVAILABLE) {
        apploader_load(controller->apploader);
    }
    update_view_state(controller);
}

static void on_host_removed(const uuidstr_t *uuid, void *userdata) {
    apps_fragment_t *controller = (apps_fragment_t *) userdata;
    if (!uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    lv_fragment_del((lv_fragment_t *) controller);
}

static void host_info_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata) {
    LV_UNUSED(userdata);
    apps_fragment_t *controller = current_instance;
    if (controller == NULL) { return; }
    if (!uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    const bool was_connecting = controller->connecting;
    controller->connecting = false;
    if (!controller->base.managed->obj_created) { return; }
    lv_btnmatrix_clear_btn_ctrl_all(controller->actions, LV_BTNMATRIX_CTRL_DISABLED);
    if (was_connecting) {
        update_view_state(controller);
    }
}

static void send_wol_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata) {
    LV_UNUSED(error);
    LV_UNUSED(userdata);
    apps_fragment_t *controller = current_instance;
    if (controller == NULL) { return; }
    if (!uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    // The waking screen is already up. Only a packet that could not be sent ends it early.
    if (result == GS_OK || controller->wake_retry_timer == NULL) { return; }
    wake_retry_stop(controller);
    controller->wake_note = locstr("The wake packet could not be sent. Connect once with the computer on, so "
                                   "Aurora learns its network address, and try again.");
    update_view_state(controller);
}

static void update_view_state(apps_fragment_t *controller) {
    if (controller != current_instance) { return; }
    if (!controller->base.managed->obj_created || controller->base.managed->destroying_obj) { return; }
    launcher_fragment_t *parent_controller = (launcher_fragment_t *) lv_fragment_get_parent(&controller->base);
    parent_controller->detail_changing = true;
    const SERVER_STATE *state = pcmanager_state(pcmanager, &controller->uuid);
    if (state == NULL) {
        parent_controller->detail_changing = false;
        return;
    }
    if (controller->wake_retry_timer != NULL && !(state->code & SERVER_STATE_ONLINE)) {
        // Errors count as still starting: the service can answer badly while Windows boots.
        show_waking(controller);
        parent_controller->detail_changing = false;
        return;
    }
    if (controller->connecting && !(state->code & SERVER_STATE_ONLINE)) {
        show_progress(controller, controller->str_connecting);
        parent_controller->detail_changing = false;
        return;
    }
    switch (state->code) {
        case SERVER_STATE_NONE:
        case SERVER_STATE_QUERYING: {
            // waiting to load server info
            show_progress(controller, controller->str_connecting);
            break;
        }
        case SERVER_STATE_AVAILABLE: {
            switch (apploader_state(controller->apploader)) {
                case APPLOADER_STATE_LOADING: {
                    // is loading apps
                    if (controller->apploader_apps) {
                        break;
                    }
                    show_progress(controller, controller->str_loading);
                    break;
                }
                case APPLOADER_STATE_ERROR: {
                    // apploader has error
                    show_error(controller, locstr("Failed to load apps"),
                               locstr("Press \"Retry\" to load again.\n\nRestart your computer if error persists."),
                               controller->apploader_error);

                    set_actions(controller, action_labels_error, action_callbacks_error);
                    lv_group_focus_obj(controller->actions);
                    lv_obj_add_state(controller->actions, LV_STATE_FOCUS_KEY);
                    break;
                }
                case APPLOADER_STATE_IDLE: {
                    // has apps
                    show_ok(controller);
                    break;
                }
            }
            break;
        }
        case SERVER_STATE_NOT_PAIRED: {
            show_error(controller, locstr("Not paired"),
                       locstr("Press \"Pair\" to pair this host with your account."),
                       NULL);

            set_actions(controller, actions_unpaired, action_callbacks_unpaired);
            lv_group_focus_obj(controller->actions);
            lv_obj_add_state(controller->actions, LV_STATE_FOCUS_KEY);
            break;
        }
        case SERVER_STATE_ERROR: {
            // server has error
            show_error(controller, locstr("Host error"),
                       locstr("Press \"Retry\" to load again.\n\nRestart your computer if error persists."),
                       state->error.errmsg);

            set_actions(controller, action_labels_error, action_callbacks_error);
            lv_group_focus_obj(controller->actions);
            lv_obj_add_state(controller->actions, LV_STATE_FOCUS_KEY);
            break;
        }
        case SERVER_STATE_OFFLINE: {
            // server has error
            show_error(controller, locstr("Offline"),
                       locstr("Press \"Wake\" to send Wake-on-LAN packet to turn the computer on if it supports this feature, "
                              "press \"Retry\" to connect again.\n\n"
                              "Try restart your computer if these doesn't work."),
                       controller->wake_note);

            set_actions(controller, action_labels_offline, action_callbacks_offline);
            lv_btnmatrix_clear_btn_ctrl(controller->actions, 0, LV_BTNMATRIX_CTRL_DISABLED);
            lv_group_focus_obj(controller->actions);
            lv_obj_add_state(controller->actions, LV_STATE_FOCUS_KEY);
            break;
        }
        default: {
            break;
        }
    }
    parent_controller->detail_changing = false;
}

static void show_waking(apps_fragment_t *fragment) {
    // Runs again after every poll: once the screen is up, leave it and the focus alone.
    if (!lv_obj_has_flag(fragment->wake_row, LV_OBJ_FLAG_HIDDEN)
        && !lv_obj_has_flag(fragment->apperror, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    show_error(fragment, locstr("Waking computer"),
               fragment->wake_auto
               ? locstr("Waiting for the computer to finish starting up. This can take a minute.")
               : locstr("The computer is starting up. This can take a minute. Press \"Retry\" to connect."), NULL);
    lv_obj_clear_flag(fragment->wake_row, LV_OBJ_FLAG_HIDDEN);
    if (fragment->wake_auto) {
        set_actions(fragment, action_labels_waking, action_callbacks_waking);
    } else {
        set_actions(fragment, action_labels_waking_manual, action_callbacks_waking_manual);
    }
    lv_btnmatrix_clear_btn_ctrl_all(fragment->actions, LV_BTNMATRIX_CTRL_DISABLED);
    lv_group_focus_obj(fragment->actions);
    lv_obj_add_state(fragment->actions, LV_STATE_FOCUS_KEY);
}

static void show_progress(apps_fragment_t *fragment, const char *text) {
    lv_label_set_text_static(fragment->apploadlabel, text);
    lv_obj_clear_flag(fragment->apploadlabel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->applist, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->hints, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->apperror, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(fragment->appload, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->actions, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_state(fragment->actions, LV_STATE_DISABLED);

    lv_group_focus_obj(fragment->appload);
    lv_obj_add_state(fragment->appload, LV_STATE_FOCUS_KEY);
}

static void show_ok(apps_fragment_t *fragment) {
    lv_obj_add_flag(fragment->apploadlabel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(fragment->applist, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(fragment->hints, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->apperror, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->appload, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->actions, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_state(fragment->actions, LV_STATE_DISABLED);

    if (lv_group_get_focused(lv_obj_get_group(fragment->applist)) != fragment->applist) {
        lv_group_focus_obj(fragment->applist);
    }
    /* show_ok() runs on every successful poll via update_view_state(), not
     * just on a genuine transition into this state. Only apply an explicit
     * item-level focus if the grid doesn't already have one -- unconditionally
     * re-focusing using focus_backup (which is only updated on blur, never
     * while the user is actively navigating inside the grid) was snapping
     * focus back to a stale position every ~10s regardless of where the user
     * had actually navigated to. This was the actual cause of the reported
     * "loses focus every ~10s" bug: a regression introduced in commit
     * 683e2404 ("Add fractional refresh support and input improvements"),
     * which added this unconditional refocus call -- upstream's show_ok()
     * has no such call at all. */
    if (lv_gridview_get_focused_index(fragment->applist) < 0) {
        int idx = fragment->focus_backup >= 0 ? fragment->focus_backup : 0;
        gridview_focus_with_key_state(fragment->applist, idx);
    }
}

static void show_error(apps_fragment_t *fragment, const char *title, const char *hint, const char *detail) {
    lv_obj_add_flag(fragment->appload, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->apploadlabel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->wake_row, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->hints, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(fragment->apperror, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(fragment->applist, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(fragment->actions, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_state(fragment->actions, LV_STATE_DISABLED);

    lv_label_set_text(fragment->errordetail, detail ? detail : "");
    lv_obj_set_style_opa(fragment->errordetail, detail ? LV_OPA_100 : LV_OPA_0, 0);
    lv_label_set_text_static(fragment->errortitle, title);
    lv_label_set_text_static(fragment->errorhint, hint);
}

static void appload_started(void *userdata) {
    apps_fragment_t *fragment = userdata;
    update_view_state(fragment);
}

static void appload_loaded(apploader_list_t *apps, void *userdata) {
    apps_fragment_t *fragment = userdata;
    if (!fragment->base.managed->obj_created || fragment->base.managed->destroying_obj) {
        return;
    }
    int num_changes = -1;
    lv_gridview_data_change_t *changes = apps_list_detect_change(fragment->apploader_apps, apps, &num_changes);

    /* Every poll that isn't a byte-for-byte identical list (e.g. the backend
     * returning apps in a new order) forces a full grid rebuild via
     * lv_gridview_set_data_advanced() below. lv_gridview itself already
     * refuses to recycle the currently-focused item's view during that
     * rebuild (see grid_recycle_item() in lv_gridview.c), so if the grid
     * currently owns input focus, that focus already survives on its own --
     * no action needed here.
     *
     * What still breaks is fragment->focus_backup, which is only updated when
     * focus *leaves* the grid (applist_focus_leave). If the grid doesn't
     * currently own focus (e.g. the user is on the top bar), that backup is a
     * raw index into the *old* list, which apps_list_detect_change() may have
     * just reordered -- so re-resolve it by app id before it's used to
     * restore focus later (show_ok / applist_focus_enter / apps_focus_rail).
     * We deliberately do NOT call lv_gridview_focus() here: doing so while
     * the grid already owns focus would fight the preservation above using
     * this same possibly-stale backup value, which is what caused focus to
     * visibly jump during normal browsing after the first pass at this fix. */
    if (num_changes != 0) {
        int live_focus = lv_gridview_get_focused_index(fragment->applist);
        if (live_focus < 0) {
            int prev_index = fragment->focus_backup;
            int focused_app_id = -1;
            if (fragment->apploader_apps != NULL && prev_index >= 0
                    && (size_t) prev_index < fragment->apploader_apps->count) {
                focused_app_id = fragment->apploader_apps->items[prev_index].base.id;
            }
            int new_index = 0;
            if (focused_app_id >= 0) {
                const apploader_item_t *found = apploader_list_item_by_id(apps, focused_app_id);
                if (found != NULL) {
                    new_index = (int) (found - apps->items);
                }
            }
            fragment->focus_backup = new_index;
        }
    }

    apploader_list_free(fragment->apploader_apps);
    fragment->apploader_apps = apps;

    lv_gridview_set_data_advanced(fragment->applist, apps, changes, num_changes);
    if (changes != NULL) {
        free(changes);
    }
    update_view_state(fragment);

    if (fragment->def_app > 0 && !fragment->def_app_launched) {
        fragment->def_app_launched = true;
        const apploader_item_t *app = NULL;
        for (int i = 0; i < apps->count; ++i) {
            if (apps->items[i].base.id == fragment->def_app) {
                app = &apps->items[i];
                break;
            }
        }
        if (app != NULL) {
            launcher_start_game(fragment, app);
        }
    }
}

static void appload_errored(int code, const char *error, void *userdata) {
    LV_UNUSED(code);
    apps_fragment_t *fragment = userdata;
    fragment->apploader_error = error;
    update_view_state(fragment);
}

static void appitem_bind(apps_fragment_t *controller, lv_obj_t *item, apploader_item_t *app) {
    appitem_viewholder_t *holder = lv_obj_get_user_data(item);

    /* lv_gridview's fill_rows() rebinds every visible tile on every single
     * lv_gridview_set_data_advanced() call, including when the view wasn't
     * recycled and is already showing this exact app (e.g. every ~10s poll
     * that finds nothing changed). coverloader_display() unconditionally
     * cancels any in-flight load and kicks off a new one, which redraws the
     * cover art even when it's already correct -- that's what caused the
     * cover art to visibly flicker on every poll. Skip it when this view is
     * already displaying the right app's cover. */
    if (holder->app_id != app->base.id) {
        coverloader_display(controller->coverloader, &controller->uuid, app->base.id, item,
                            controller->col_width, controller->col_height);
    }
    lv_label_set_text(holder->title, app->base.name);

    int current_id = pcmanager_server_current_app(pcmanager, &controller->uuid);
    if (current_id == app->base.id) {
        lv_obj_clear_flag(holder->play_indicator, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(holder->play_indicator, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_style_opa(item, app->hidden ? LV_OPA_50 : LV_OPA_COVER, 0);
    holder->app_id = app->base.id;
}

static void item_click_cb(lv_event_t *event) {
    apps_fragment_t *controller = lv_event_get_user_data(event);
    lv_obj_t *target = lv_event_get_target(event);
    lv_obj_t *target_parent = lv_obj_get_parent(target);
    if (target_parent != controller->applist) {
        return;
    }
    appitem_viewholder_t *holder = (appitem_viewholder_t *) lv_obj_get_user_data(target);
    int current_app = pcmanager_server_current_app(pcmanager, &controller->uuid);
    if (holder->app_id == current_app) {
        open_context_menu(controller, holder);
        return;
    }
    const apploader_item_t *item = apploader_list_item_by_id(controller->apploader_apps, holder->app_id);
    assert(item != NULL);
    launcher_start_game(holder->controller, item);
}

static void item_longpress_cb(lv_event_t *event) {
    apps_fragment_t *controller = lv_event_get_user_data(event);
    lv_obj_t *target = lv_event_get_target(event);
    lv_obj_t *target_parent = lv_obj_get_parent(target);
    if (target_parent != controller->applist) {
        return;
    }
    lv_event_send(target, LV_EVENT_RELEASED, lv_event_get_indev(event));
    open_context_menu(controller, (appitem_viewholder_t *) lv_obj_get_user_data(target));
}

/** Starts a game, or first asks to quit the other one the host is running: it takes one at a time. */
static void launcher_start_game(apps_fragment_t *controller, const apploader_item_t *app) {
    int current_app = pcmanager_server_current_app(pcmanager, &controller->uuid);
    if (current_app == 0 || current_app == app->base.id) {
        launcher_launch_game(controller, app);
        return;
    }
    const apploader_item_t *running = apploader_list_item_by_id(controller->apploader_apps, current_app);
    static const char *btn_texts[] = {translatable("Cancel"), translatable("Switch"), ""};
    lv_obj_t *dialog = lv_msgbox_create_i18n(NULL, locstr("Switch games?"), "text", btn_texts, false);
    lv_label_set_text_fmt(lv_msgbox_get_text(dialog),
                          locstr("%s is running on the PC. It will be closed to start %s, and unsaved progress "
                                 "will be lost."),
                          running != NULL ? running->base.name : locstr("Another game"), app->base.name);
    /* The list may be reloaded while the dialog is open, so keep the ID and not the item. */
    lv_obj_add_event_cb(dialog, switch_dialog_cb, LV_EVENT_VALUE_CHANGED, (void *) (intptr_t) app->base.id);
    lv_obj_center(dialog);
}

static void switch_dialog_cb(lv_event_t *event) {
    lv_obj_t *dialog = lv_event_get_current_target(event);
    const bool confirmed = lv_msgbox_get_active_btn(dialog) == 1;
    const int app_id = (int) (intptr_t) lv_event_get_user_data(event);
    lv_msgbox_close_async(dialog);
    apps_fragment_t *controller = current_instance;
    if (!confirmed || controller == NULL) {
        return;
    }
    controller->switch_app_id = app_id;
    launcher_quit_game(controller);
}

static void launcher_launch_game(apps_fragment_t *controller, const apploader_item_t *app) {
    LV_ASSERT(app->base.id != 0);
    streaming_scene_arg_t args = {
            .global = controller->global,
            .uuid = controller->uuid,
            .app = app->base,
    };
    app_ui_t *ui = &controller->global->ui;
    lv_fragment_t *fragment = lv_fragment_create(&streaming_controller_class, &args);
    lv_obj_t *const *container = lv_fragment_get_container(lv_fragment_manager_get_top(ui->fm));
    lv_fragment_manager_push(ui->fm, fragment, container);
}

static void launcher_toggle_fav(apps_fragment_t *controller, const apploader_item_t *app) {
    pcmanager_favorite_app(pcmanager, &controller->uuid, app->base.id, !app->fav);
    apploader_load(controller->apploader);
}

static void launcher_toggle_hidden(apps_fragment_t *controller, const apploader_item_t *app) {
    pcmanager_set_app_hidden(pcmanager, &controller->uuid, app->base.id, !app->hidden);
    controller->show_hidden_apps = true;
    apploader_load(controller->apploader);
}

static void launcher_quit_game(apps_fragment_t *controller) {
    controller->quit_progress = progress_dialog_create(locstr("Quitting game..."));
    if (!pcmanager_quitapp(pcmanager, &controller->uuid, quitgame_cb, NULL)) {
        /* It closed by itself meanwhile. */
        quitgame_cb(GS_OK, NULL, &controller->uuid, NULL);
    }
}

static int adapter_item_count(lv_obj_t *grid, void *data) {
    if (data == NULL) { return 0; }
    apps_fragment_t *controller = lv_obj_get_user_data(grid);
    return apps_raw_visible_count(controller, data);
}

static lv_obj_t *adapter_create_view(lv_obj_t *parent) {
    apps_fragment_t *controller = lv_obj_get_user_data(parent);
    return appitem_view(controller, parent);
}

static void adapter_bind_view(lv_obj_t *grid, lv_obj_t *item_view, void *data, int position) {
    apps_fragment_t *controller = lv_obj_get_user_data(grid);
    apploader_list_t *list = data;
    if (list == NULL || position < 0 || position >= apps_raw_visible_count(controller, list)) {
        return;
    }
    appitem_bind(controller, item_view, &list->items[position]);
}


/* lv_gridview_focus() reports its FOCUSED event using lv_indev_get_act(),
 * which is NULL whenever focus is routed into the grid programmatically
 * (group-focus mechanics, fragment lifecycle, etc.) rather than from a live
 * keypress. LVGL's default LV_EVENT_FOCUSED handler only applies
 * LV_STATE_FOCUS_KEY for a genuine keypad/encoder indev, so in the
 * programmatic case the tile ends up focused internally
 * (grid->focused_index is correct) but shows no selection outline at all.
 * Force the state directly after focusing, same as upstream's
 * set_detail_opened() already does for non-gridview objects. */
static void gridview_focus_with_key_state(lv_obj_t *grid, int idx) {
    lv_gridview_focus(grid, idx);
    lv_obj_t *focused_item = lv_gridview_get_item_view(grid, idx);
    if (focused_item) {
        lv_obj_add_state(focused_item, LV_STATE_FOCUS_KEY);
    }
}

static void applist_focus_enter(lv_event_t *event) {
    if (event->target != event->current_target) { return; }
    apps_fragment_t *controller = lv_event_get_user_data(event);
    int idx = controller->focus_backup >= 0 ? controller->focus_backup : 0;
    gridview_focus_with_key_state(controller->applist, idx);
}

static void applist_focus_leave(lv_event_t *event) {
    if (event->target != event->current_target) { return; }
    apps_fragment_t *controller = lv_event_get_user_data(event);
    controller->focus_backup = lv_gridview_get_focused_index(controller->applist);
    lv_gridview_focus(controller->applist, -1);
}

static void quitgame_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata) {
    LV_UNUSED(userdata);
    apps_fragment_t *controller = current_instance;
    if (controller == NULL) { return; }
    if (!uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    if (controller->quit_progress) {
        lv_msgbox_close(controller->quit_progress);
        controller->quit_progress = NULL;
    }
    lv_gridview_rebind(controller->applist);
    const int switch_app_id = controller->switch_app_id;
    controller->switch_app_id = 0;
    if (result == GS_OK) {
        const apploader_item_t *next = switch_app_id != 0 && controller->apploader_apps != NULL
                                       ? apploader_list_item_by_id(controller->apploader_apps, switch_app_id) : NULL;
        if (next != NULL) {
            launcher_launch_game(controller, next);
        }
        return;
    }
    static const char *btn_texts[] = {translatable("OK"), ""};
    lv_obj_t *dialog = lv_msgbox_create_i18n(NULL, locstr("Unable to quit game"),
                                             locstr("Please make sure you are quitting with the same client."),
                                             btn_texts, false);
    lv_obj_add_event_cb(dialog, quit_dialog_cb, LV_EVENT_VALUE_CHANGED, controller);
    lv_obj_center(dialog);
}

static void quit_dialog_cb(lv_event_t *event) {
    lv_obj_t *dialog = lv_event_get_current_target(event);
    lv_msgbox_close_async(dialog);
}

static void actions_click_cb(lv_event_t *event) {
    apps_fragment_t *controller = lv_event_get_user_data(event);
    uint16_t index = lv_btnmatrix_get_selected_btn(controller->actions);
    const action_cb_t *actions = lv_obj_get_user_data(controller->actions);
    actions[index](controller, controller->actions, index);
}

static void action_cb_wol(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index) {
    LV_UNUSED(buttons);
    LV_UNUSED(index);
    // Show the waking screen at once, not when the packet has been sent.
    wake_retry_start(controller);
    pcmanager_send_wol(pcmanager, &controller->uuid, send_wol_cb, NULL);
}

static void action_cb_host_reload(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index) {
    LV_UNUSED(buttons);
    LV_UNUSED(index);
    // Also reached from the waking screen when it does not reconnect by itself.
    wake_retry_stop(controller);
    controller->wake_note = NULL;
    controller->connecting = true;
    update_view_state(controller);
    pcmanager_request_update(pcmanager, &controller->uuid, host_info_cb, NULL);
}

static void action_cb_pair(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index) {
    LV_UNUSED(buttons);
    LV_UNUSED(index);
    pair_dialog_open(&controller->uuid);
}

static void action_cb_wake_cancel(apps_fragment_t *controller, lv_obj_t *buttons, uint16_t index) {
    LV_UNUSED(buttons);
    LV_UNUSED(index);
    wake_retry_stop(controller);
    update_view_state(controller);
}

static void wake_retry_start(apps_fragment_t *controller) {
    if (controller->wake_retry_timer != NULL) {
        return;
    }
    controller->wake_poll_active = false;
    controller->wake_auto = app_configuration->wol_keep_retrying;
    controller->wake_note = NULL;
    controller->wake_retry_started = controller->wake_poll_last = SDL_GetTicks();
    controller->wake_retry_timer = lv_timer_create(wake_retry_tick, WAKE_RETRY_TICK_MS, controller);
    lv_label_set_text(controller->wake_elapsed, "0:00");
    update_view_state(controller);
}

static void wake_retry_stop(apps_fragment_t *controller) {
    if (controller->wake_retry_timer == NULL) {
        return;
    }
    lv_timer_del(controller->wake_retry_timer);
    controller->wake_retry_timer = NULL;
}

static void wake_retry_tick(lv_timer_t *timer) {
    apps_fragment_t *controller = timer->user_data;
    // The fragment may have been swapped out without its destructor running yet.
    if (controller != current_instance || !controller->base.managed->obj_created) {
        wake_retry_stop(controller);
        return;
    }
    const SERVER_STATE *state = pcmanager_state(pcmanager, &controller->uuid);
    if (state != NULL && (state->code & SERVER_STATE_ONLINE)) {
        // on_host_updated() takes it from here and loads the app list.
        wake_retry_stop(controller);
        update_view_state(controller);
        return;
    }
    const uint32_t now = SDL_GetTicks();
    const uint32_t elapsed = now - controller->wake_retry_started;
    if (elapsed >= WAKE_RETRY_TIMEOUT_MS) {
        wake_retry_stop(controller);
        // Without automatic reconnection nobody asked the host, so there is nothing to report.
        controller->wake_note = !controller->wake_auto ? NULL :
                                locstr("The computer did not answer within two minutes. Check that Wake-on-LAN is "
                                       "enabled on it.");
        update_view_state(controller);
        return;
    }
    const unsigned secs = elapsed / 1000;
    char text[16];
    SDL_snprintf(text, sizeof(text), "%u:%02u", secs / 60, secs % 60);
    if (strcmp(text, lv_label_get_text(controller->wake_elapsed)) != 0) {
        lv_label_set_text(controller->wake_elapsed, text);
    }
    // One poll at a time: an unanswered one can outlast the interval.
    if (controller->wake_auto && !controller->wake_poll_active && now - controller->wake_poll_last >= WAKE_RETRY_INTERVAL_MS) {
        controller->wake_poll_active = true;
        pcmanager_request_update(pcmanager, &controller->uuid, wake_poll_cb, NULL);
    }
}

static void wake_poll_cb(int result, const char *error, const uuidstr_t *uuid, void *userdata) {
    LV_UNUSED(result);
    LV_UNUSED(error);
    LV_UNUSED(userdata);
    apps_fragment_t *controller = current_instance;
    if (controller == NULL || !uuidstr_t_equals_t(&controller->uuid, uuid)) { return; }
    controller->wake_poll_active = false;
    controller->wake_poll_last = SDL_GetTicks();
}

/* One row of the game options card: icon, label, and an accent colour for the main action. */
lv_obj_t *apps_menu_row(lv_obj_t *content, const char *icon, const char *label, lv_color_t accent, bool primary,
                        void *action) {
    lv_obj_t *row = lv_btn_create(content);
    lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_user_data(row, action);
    lv_obj_set_size(row, LV_PCT(100), LV_DPX(42));
    lv_obj_set_style_radius(row, LV_DPX(12), 0);
    lv_obj_set_style_pad_hor(row, LV_DPX(16), 0);
    lv_obj_set_style_pad_gap(row, LV_DPX(14), 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, primary ? accent : lv_color_hex(0x1C2028), 0);
    lv_obj_set_style_bg_color(row, primary ? lv_color_lighten(accent, LV_OPA_20) : lv_color_hex(0x2A303B),
                              LV_STATE_FOCUS_KEY);
    lv_obj_set_style_border_width(row, LV_DPX(3), 0);
    lv_obj_set_style_border_color(row, lv_color_hex(0x3B82F6), 0);
    lv_obj_set_style_border_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
    if (primary) {
        lv_obj_set_style_border_color(row, lv_color_white(), LV_STATE_FOCUS_KEY);
    }
    lv_obj_set_style_outline_width(row, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (icon != NULL) {
        lv_obj_t *icon_label = lv_label_create(row);
        lv_obj_set_style_text_font(icon_label, lv_theme_moonlight_get_iconfont_normal(row), 0);
        lv_obj_set_style_text_color(icon_label, primary ? lv_color_white() : accent, 0);
        lv_label_set_text_static(icon_label, icon);
    }

    lv_obj_t *text = lv_label_create(row);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_text_color(text, lv_color_white(), 0);
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    lv_label_set_text(text, label);
    return row;
}

lv_obj_t *apps_menu_card(const char *caption_text, const char *title_text, const char *detail_text) {
    lv_obj_t *msgbox = lv_msgbox_create(NULL, NULL, NULL, NULL, false);
    /* A roomier card than the theme's default dialog, so the rows breathe. */
    lv_obj_set_style_max_width(msgbox, LV_PCT(90), 0);
    lv_obj_set_width(msgbox, LV_DPX(420));
    lv_obj_set_style_radius(msgbox, LV_DPX(20), 0);
    lv_obj_set_style_pad_all(msgbox, LV_DPX(18), 0);
    lv_obj_set_style_bg_color(msgbox, lv_color_hex(0x12151B), 0);
    lv_obj_set_style_border_color(msgbox, lv_color_hex(0x2A2E37), 0);

    lv_obj_t *content = lv_msgbox_get_content(msgbox);
    lv_obj_add_flag(content, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_width(content, LV_PCT(100));
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(content, LV_DPX(7), 0);
    lv_obj_set_style_pad_all(content, 0, 0);

    /* Header: small caption over the game's name. Not clickable, so it stays out of the
     * click handler's direct-child check and out of focus. */
    lv_obj_t *header = lv_obj_create(content);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_bottom(header, LV_DPX(6), 0);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *caption = lv_label_create(header);
    lv_obj_set_style_text_font(caption, lv_theme_get_font_small(header), 0);
    lv_obj_set_style_text_color(caption, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(caption, caption_text);
    lv_obj_t *title = lv_label_create(header);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_style_text_font(title, lv_theme_get_font_large(header), 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_label_set_text(title, title_text);
    if (detail_text != NULL && detail_text[0] != '\0') {
        lv_obj_t *detail = lv_label_create(header);
        lv_obj_set_width(detail, LV_PCT(100));
        lv_obj_set_style_text_font(detail, lv_theme_get_font_small(header), 0);
        lv_obj_set_style_text_color(detail, lv_color_hex(0x60A5FA), 0);
        lv_label_set_long_mode(detail, LV_LABEL_LONG_DOT);
        lv_label_set_text(detail, detail_text);
    }
    return content;
}

static void open_context_menu(apps_fragment_t *fragment, appitem_viewholder_t *holder) {
    const apploader_item_t *app = apploader_list_item_by_id(fragment->apploader_apps, holder->app_id);
    assert(app != NULL);
    const game_settings_t game = game_settings_get((const char *) &fragment->uuid, app->base.id);
    char summary[96];
    game_settings_summary(&game, summary, sizeof(summary));
    lv_obj_t *content = apps_menu_card(locstr("Game options"), app->base.name, summary);
    lv_obj_t *msgbox = lv_obj_get_parent(content);
    lv_obj_set_user_data(msgbox, (void *) holder);
    lv_obj_add_event_cb(content, context_menu_cancel_cb, LV_EVENT_CANCEL, fragment);
    lv_obj_add_event_cb(content, context_menu_click_cb, LV_EVENT_SHORT_CLICKED, fragment);

    int currentId = pcmanager_server_current_app(pcmanager, &fragment->uuid);
    apps_menu_row(content, MAT_SYMBOL_PLAY_ARROW,
                  currentId == app->base.id ? locstr("Resume streaming") : locstr("Start streaming"),
                  lv_color_hex(0x2563EB), true, launcher_start_game);
    if (currentId) {
        apps_menu_row(content, MAT_SYMBOL_STOP, locstr("Stop streaming"), lv_color_hex(0xE8403A), false,
                      launcher_quit_game);
    }
    apps_menu_row(content, MAT_SYMBOL_TUNE, locstr("Stream settings"), lv_color_hex(0x22C55E), false,
                  launcher_game_settings);
    apps_menu_row(content, app->fav ? MAT_SYMBOL_STAR : MAT_SYMBOL_STAR_BORDER,
                  app->fav ? locstr("Unstar") : locstr("Star"), lv_color_hex(0xF2C318), false,
                  launcher_toggle_fav);
    apps_menu_row(content, app->hidden ? MAT_SYMBOL_VISIBILITY : MAT_SYMBOL_VISIBILITY_OFF,
                  app->hidden ? locstr("Unhide") : locstr("Hide"), lv_color_hex(0x9CA3AF), false,
                  launcher_toggle_hidden);
    apps_menu_row(content, MAT_SYMBOL_INFO, locstr("Info"), lv_color_hex(0x3A8BF0), false, app_detail_dialog);
    apps_menu_row(content, MAT_SYMBOL_CLOSE, locstr("Cancel"), lv_color_hex(0x9CA3AF), false, NULL);

    lv_obj_t *hints = button_hint_bar_create(content);
    lv_obj_set_style_pad_top(hints, LV_DPX(4), 0);
    button_hint_bar_add(hints, UI_BUTTON_A, locstr("Select"));
    button_hint_bar_add(hints, UI_BUTTON_B, locstr("Close"));
    lv_obj_set_align(hints, LV_ALIGN_CENTER);
    lv_obj_center(msgbox);
}

static void context_menu_cancel_cb(lv_event_t *e) {
    lv_obj_t *target = lv_event_get_target(e);
    if (target->parent != lv_event_get_current_target(e)) { return; }
    lv_msgbox_close(lv_event_get_current_target(e)->parent);
}

static void context_menu_click_cb(lv_event_t *e) {
    lv_obj_t *target = lv_event_get_target(e);
    lv_obj_t *current_target = lv_event_get_current_target(e);
    if (target->parent != current_target) { return; }
    lv_obj_t *mbox = lv_event_get_current_target(e)->parent;
    apps_fragment_t *self = lv_event_get_user_data(e);
    appitem_viewholder_t *holder = lv_obj_get_user_data(mbox);
    const apploader_item_t *app = apploader_list_item_by_id(self->apploader_apps, holder->app_id);
    assert(app != NULL);
    if (lv_obj_get_user_data(target) == launcher_quit_game) {
        launcher_quit_game(self);
    } else if (lv_obj_get_user_data(target) == launcher_start_game) {
        launcher_start_game(self, app);
    } else if (lv_obj_get_user_data(target) == launcher_toggle_fav) {
        launcher_toggle_fav(self, app);
    } else if (lv_obj_get_user_data(target) == launcher_toggle_hidden) {
        launcher_toggle_hidden(self, app);
    } else if (lv_obj_get_user_data(target) == launcher_game_settings) {
        launcher_game_settings(self, app);
    } else if (lv_obj_get_user_data(target) == app_detail_dialog) {
        app_detail_dialog(self, app);
    }
    lv_msgbox_close_async(mbox);
}

static void launcher_game_settings(apps_fragment_t *controller, const apploader_item_t *app) {
    game_settings_dialog_open(controller->global, &controller->uuid, app->base.id, app->base.name);
}

static void app_detail_dialog(apps_fragment_t *fragment, const apploader_item_t *app) {
    LV_UNUSED(fragment);
    static const char *btn_txts[] = {translatable("OK"), ""};
    lv_obj_t *msgbox = lv_msgbox_create_i18n(NULL, app->base.name, "text", btn_txts, false);
    lv_obj_t *msgobj = lv_msgbox_get_text(msgbox);
    lv_label_set_text_fmt(msgobj,
                          locstr("ID: %d\n"
                                 "Support HDR: %s"),
                          app->base.id, app->base.hdr ? locstr("Yes") : locstr("No"));
    lv_obj_center(msgbox);
    lv_obj_add_event_cb(msgbox, app_detail_click_cb, LV_EVENT_CLICKED, NULL);
}

static void app_detail_click_cb(lv_event_t *event) {
    lv_msgbox_close(lv_event_get_current_target(event));
}

static void set_actions(apps_fragment_t *controller, const char **labels, const action_cb_t *callbacks) {
    lv_btnmatrix_set_map(controller->actions, labels);
    int num_actions = 0;
    for (int i = 0; labels[i][0] != '\0'; i++) {
        num_actions++;
    }
    lv_obj_set_style_min_width(controller->actions, LV_PCT(20 * num_actions), 0);
    lv_obj_set_user_data(controller->actions, (void *) callbacks);
}


static lv_gridview_data_change_t *apps_list_detect_change(const apploader_list_t *old_list,
                                                          const apploader_list_t *new_list, int *num_changes) {
    if (old_list == NULL && new_list == NULL) {
        *num_changes = 0;
        /* Must be non-NULL: lv_gridview_set_data_advanced() treats a NULL
         * changes pointer as "invalidate everything" regardless of
         * num_changes (see its `changes == NULL || num_changes < 0` check),
         * so a genuinely-empty change set still needs a real (if unused)
         * pointer to avoid a full, unnecessary grid rebuild. Freed by the
         * caller. */
        return calloc(1, sizeof(lv_gridview_data_change_t));
    } else if ((old_list != NULL) != (new_list != NULL)) {
        *num_changes = -1;
        return NULL;
    } else if (old_list->count != new_list->count) {
        *num_changes = -1;
        return NULL;
    }
    for (int i = 0; i < old_list->count; i++) {
        if (old_list->items[i].base.id != new_list->items[i].base.id) {
            *num_changes = -1;
            return NULL;
        }
    }
    *num_changes = 0;
    /* Non-NULL sentinel -- see comment above. num_changes=0 means the widget
     * never iterates this array, but it must not be NULL or the widget will
     * still fully recycle and rebuild every visible tile on every poll (the
     * cause of the cover art flickering on every ~10s refresh), even when
     * nothing actually changed. */
    return calloc(1, sizeof(lv_gridview_data_change_t));
}

static int apps_raw_visible_count(apps_fragment_t *controller, apploader_list_t *list) {
    int count = LV_MIN(list->count, 255 * controller->col_count);
    if (!controller->show_hidden_apps) {
        for (int i = 0; i < count; i++) {
            if (list->items[i].hidden) {
                count = i;
                break;
            }
        }
    }
    return count;
}

void apps_focus_rail(apps_fragment_t *controller) {
    if (!controller || !controller->applist) {
        return;
    }
    if (lv_obj_has_flag(controller->applist, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    lv_group_focus_obj(controller->applist);
    int idx = controller->focus_backup >= 0 ? controller->focus_backup : 0;
    gridview_focus_with_key_state(controller->applist, idx);
}

static void applist_key_up_to_topbar(lv_event_t *event) {
    if (lv_event_get_code(event) != LV_EVENT_KEY) {
        return;
    }
    apps_fragment_t *controller = lv_event_get_user_data(event);
    if (lv_event_get_key(event) == UI_KEY_Y) {
        /* Y: the focused game's options, same menu as a long press. */
        int focused = lv_gridview_get_focused_index(controller->applist);
        lv_obj_t *item = focused >= 0 ? lv_gridview_get_item_view(controller->applist, focused) : NULL;
        if (item != NULL && lv_obj_get_user_data(item) != NULL) {
            open_context_menu(controller, (appitem_viewholder_t *) lv_obj_get_user_data(item));
        }
        lv_event_stop_processing(event);
        return;
    }
    if (lv_event_get_key(event) != LV_KEY_UP) {
        return;
    }
    int idx = lv_gridview_get_focused_index(controller->applist);
    if (idx < 0 || idx >= controller->col_count) {
        return;
    }
    launcher_fragment_t *launcher = (launcher_fragment_t *) lv_fragment_get_parent(&controller->base);
    launcher_restore_nav_focus(launcher);
    lv_event_stop_processing(event);
}