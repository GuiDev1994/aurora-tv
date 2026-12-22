#include "pref_fps.h"

#include "app.h"
#include "app_settings.h"
#include "lvgl/util/lv_app_utils.h"

#include "util/i18n.h"

#include <stdlib.h>

static bool is_valid_fps(int fps) {
    return fps > 0;
}

static void dropdown_fps_select_cb(lv_event_t *e);

static void dropdown_delete_cb(lv_event_t *e);

static void cus_fps_dialog_cb(lv_event_t *e);

static void cus_fps_input_key_cb(lv_event_t *e);

typedef struct pref_dropdown_fps_ctx {
    lv_obj_t *dropdown;
    pref_dropdown_int_entry_t *entries;
    int num_entries;
    int *value_ref;
    int *refresh_rate_x100_ref;
    char custom_fps_text[32];
    uint16_t selected_index;
    bool cus_value_set;
} pref_dropdown_fps_ctx_t;

static bool pref_fps_is_custom_rate(int fps, int refresh_rate_x100)
{
    if (refresh_rate_x100 <= 0) {
        return false;
    }
#if defined(TARGET_WEBOS)
    if (fps > 0 && refresh_rate_x100 == settings_ntsc_refresh_rate_x100_for_fps(fps)) {
        return false;
    }
#endif
    return true;
}

lv_obj_t *pref_dropdown_fps(lv_obj_t *parent, const int *options, int max, int *value, int *refresh_rate_x100) {
    if (max <= 0) {
        max = 60; // Default max FPS if not specified
    }
    bool has_max_fps = true, has_custom_fps = true;
    int num_options, num_entries;
    for (num_options = 0; options[num_options]; num_options++) {
        if (options[num_options] == *value) {
            // If the current value is in the options, then it's not a custom FPS
            has_custom_fps = false;
        }
        if (options[num_options] == max) {
            has_max_fps = false;
        }
        if (options[num_options] > max) {
            break;
        }
    }
    num_entries = num_options;
    if (has_max_fps) {
        // The max option is included if it's not already in the list
        num_entries++;
    }
    // Include an extra entry for the custom FPS option
    num_entries++;

    pref_dropdown_int_entry_t *entries = lv_mem_alloc(sizeof(pref_dropdown_int_entry_t) * num_entries);
    lv_memset_00(entries, sizeof(pref_dropdown_int_entry_t) * num_entries);
    char buf[32];
    for (int i = 0; i < num_options; i++) {
        snprintf(buf, sizeof(buf), locstr("%d FPS"), options[i]);
        entries[i].name = strndup(buf, sizeof(buf));
        entries[i].value = options[i];
    }
    if (has_max_fps) {
        snprintf(buf, sizeof(buf), locstr("%d FPS"), max);
        entries[num_options].name = strndup(buf, sizeof(buf));
        entries[num_options].value = max;
    }
    // Custom FPS option
    entries[num_entries - 1].name = strdup(locstr("Custom FPS"));
    entries[num_entries - 1].value = 0;
    entries[num_entries - 1].fallback = true;

    lv_obj_t *fps_dropdown = pref_dropdown_int(parent, entries, num_entries, value, is_valid_fps);

    pref_dropdown_fps_ctx_t *ctx = lv_mem_alloc(sizeof(pref_dropdown_fps_ctx_t));
    lv_memset_00(ctx, sizeof(pref_dropdown_fps_ctx_t));
    ctx->entries = entries;
    ctx->num_entries = num_entries;
    ctx->value_ref = value;
    ctx->refresh_rate_x100_ref = refresh_rate_x100;
    ctx->dropdown = fps_dropdown;
    ctx->selected_index = lv_dropdown_get_selected(fps_dropdown);

    if (has_custom_fps || (refresh_rate_x100 != NULL &&
                           pref_fps_is_custom_rate(*value, *refresh_rate_x100))) {
        if (refresh_rate_x100 != NULL && *refresh_rate_x100 > 0) {
            snprintf(ctx->custom_fps_text, sizeof(ctx->custom_fps_text), locstr("%.2f FPS (Custom)"),
                     *refresh_rate_x100 / 100.0);
        } else {
            snprintf(ctx->custom_fps_text, sizeof(ctx->custom_fps_text), locstr("%d FPS (Custom)"), *value);
        }
        lv_dropdown_set_text(fps_dropdown, ctx->custom_fps_text);
    }

    lv_obj_add_event_cb(fps_dropdown, dropdown_fps_select_cb, LV_EVENT_VALUE_CHANGED, ctx);
    lv_obj_add_event_cb(fps_dropdown, dropdown_delete_cb, LV_EVENT_DELETE, ctx);
    return fps_dropdown;
}


void dropdown_fps_select_cb(lv_event_t *e) {
    pref_dropdown_fps_ctx_t *ctx = (pref_dropdown_fps_ctx_t *) lv_event_get_user_data(e);
    uint16_t index = lv_dropdown_get_selected(lv_event_get_current_target(e));
    if (ctx->cus_value_set) {
        if (ctx->refresh_rate_x100_ref != NULL && *ctx->refresh_rate_x100_ref > 0) {
            snprintf(ctx->custom_fps_text, sizeof(ctx->custom_fps_text), locstr("%.2f FPS (Custom)"),
                     *ctx->refresh_rate_x100_ref / 100.0);
        } else {
            snprintf(ctx->custom_fps_text, sizeof(ctx->custom_fps_text), locstr("%d FPS (Custom)"), *ctx->value_ref);
        }
        lv_dropdown_set_text(ctx->dropdown, ctx->custom_fps_text);
        ctx->cus_value_set = false;
        return;
    }
    lv_dropdown_set_text(ctx->dropdown, NULL);
    if (index != ctx->num_entries - 1) {
#if defined(TARGET_WEBOS)
        settings_apply_ntsc_preset_refresh(app_configuration, *ctx->value_ref);
#else
        if (ctx->refresh_rate_x100_ref != NULL) {
            *ctx->refresh_rate_x100_ref = 0;
        }
#endif
        return;
    }
    // Prevent the event from propagating further
    lv_event_stop_processing(e);

    const static char *btn_texts[] = {translatable("Cancel"), translatable("OK"), ""};
    lv_obj_t *msgbox = lv_msgbox_create_i18n(NULL, locstr("Custom FPS"), NULL, btn_texts, false);
    lv_obj_set_user_data(msgbox, ctx);
    lv_obj_t *content = lv_msgbox_get_content(msgbox);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(content, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    int min_fps = 30;
    int max_fps = ctx->entries[ctx->num_entries - 2].value;

    lv_obj_t *hint = lv_label_create(content);
    lv_label_set_text_fmt(hint, locstr("Enter a custom framerate (%d-%d FPS):"), min_fps, max_fps);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, LV_PCT(100));

    lv_obj_t *ta = lv_textarea_create(content);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_accepted_chars(ta, "0123456789.");
    lv_textarea_set_max_length(ta, 10);
    char value[24];
    if (ctx->refresh_rate_x100_ref != NULL && *ctx->refresh_rate_x100_ref > 0) {
        snprintf(value, sizeof(value), "%.2f", *ctx->refresh_rate_x100_ref / 100.0);
    } else {
        snprintf(value, sizeof(value), "%d", *ctx->value_ref);
    }
    lv_textarea_set_text(ta, value);
    lv_obj_set_user_data(ta, ctx);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_add_event_cb(ta, cus_fps_input_key_cb, LV_EVENT_KEY, msgbox);

    lv_obj_add_event_cb(msgbox, cus_fps_dialog_cb, LV_EVENT_VALUE_CHANGED, ta);

    lv_obj_center(msgbox);
}

void dropdown_delete_cb(lv_event_t *e) {
    pref_dropdown_fps_ctx_t *ctx = (pref_dropdown_fps_ctx_t *) lv_event_get_user_data(e);
    for (int i = 0; i < ctx->num_entries; i++) {
        free((void *) ctx->entries[i].name);
    }
    lv_mem_free(ctx->entries);
    lv_mem_free(ctx);
}

static void cus_fps_dialog_cb(lv_event_t *e) {
    lv_obj_t *mbox = lv_event_get_current_target(e);
    pref_dropdown_fps_ctx_t *ctx = (pref_dropdown_fps_ctx_t *) lv_obj_get_user_data(mbox);
    if (lv_msgbox_get_active_btn(mbox) != 1) {
        lv_dropdown_set_selected(ctx->dropdown, ctx->selected_index);
        lv_msgbox_close_async(mbox);
        return;
    }

    lv_obj_t *ta = lv_event_get_user_data(e);
    const char *text = lv_textarea_get_text(ta);
    char *end = NULL;
    double fps = strtod(text, &end);
    int min_fps = 30;
    int max_fps = ctx->entries[ctx->num_entries - 2].value;
    if (fps < min_fps) {
        fps = min_fps;
    }
    if (fps > max_fps) {
        fps = max_fps;
    }
    int x100 = (int) (fps * 100.0 + 0.5);
    /* Round to nearest (NOT floor) so the integer matches what vibeshine derives from
     * clientRefreshRateX100 via round((x100)/100). With floor, 119.88 -> stream.fps=119
     * but vibeshine computes 120 from 11988 and rejects clientRefreshRateX100 with:
     *   "clientRefreshRateX100 (11988 = 120fps) disagrees with maxFPS (119); ignoring".
     * Round-to-nearest keeps both sides agreeing so the precise rate is honored. */
    int rounded_fps = (int) (fps + 0.5);
    if (rounded_fps < min_fps) {
        rounded_fps = min_fps;
    }
    *ctx->value_ref = rounded_fps;
    if (ctx->refresh_rate_x100_ref != NULL) {
        *ctx->refresh_rate_x100_ref = x100;
    }
    settings_sync_refresh_rate(app_configuration);
    ctx->cus_value_set = true;
    lv_event_send(ctx->dropdown, LV_EVENT_VALUE_CHANGED, NULL);
    lv_msgbox_close_async(mbox);
}

static void cus_fps_input_key_cb(lv_event_t *e) {
    if (lv_event_get_key(e) != LV_KEY_DOWN) {
        return;
    }
    // The text area keeps every arrow key, so without this the D-pad can never reach OK.
    lv_obj_t *msgbox = lv_event_get_user_data(e);
    lv_group_focus_obj(lv_msgbox_get_btns(msgbox));
}

