#include "streaming.controller.h"

#include "app.h"
#include "app_settings.h"
#include "lvgl/util/lv_app_utils.h"
#include "util/i18n.h"
#include "util/shortcuts.h"

#include <stdio.h>
#include <string.h>

/* Keys per row of the picker. 66 keys make 6 rows that fit a TV dialog. */
#define EDITOR_KEYS_PER_ROW 11

typedef struct shortcut_editor_t {
    shortcut_editor_done_cb done;
    void *userdata;
    lv_obj_t *matrix;
    lv_obj_t *preview;
    const shortcut_key_t *keys;
    size_t key_count;
    /* Button map for the matrix: key names plus "\n" row breaks and the closing "". */
    const char **map;
    /* Picked keys, in the order they were picked. */
    shortcut_t shortcut;
    bool saved;
} shortcut_editor_t;

static void editor_update_preview(shortcut_editor_t *editor) {
    if (editor->shortcut.key_count == 0) {
        lv_label_set_text(editor->preview, locstr("Pick up to 4 keys"));
        return;
    }
    shortcut_t sorted = editor->shortcut;
    shortcut_sort_keys(&sorted);
    char chord[96];
    shortcut_chord_text(&sorted, chord, sizeof(chord));
    lv_label_set_text(editor->preview, chord);
}

static void editor_key_toggled(lv_event_t *e) {
    shortcut_editor_t *editor = lv_event_get_user_data(e);
    lv_obj_t *matrix = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(matrix);
    if (id == LV_BTNMATRIX_BTN_NONE || id >= editor->key_count) {
        return;
    }
    short vk = editor->keys[id].vk;
    shortcut_t *s = &editor->shortcut;
    /* Reconcile with what the matrix shows rather than flipping blindly, so the list can never
     * drift from the highlighted keys. */
    bool checked = lv_btnmatrix_has_btn_ctrl(matrix, id, LV_BTNMATRIX_CTRL_CHECKED);
    int found = -1;
    for (int i = 0; i < s->key_count; i++) {
        if (s->keys[i] == vk) {
            found = i;
            break;
        }
    }
    if (checked && found < 0) {
        if (s->key_count >= SHORTCUT_MAX_KEYS) {
            /* Full: undo the toggle instead of silently dropping a key. */
            lv_btnmatrix_clear_btn_ctrl(matrix, id, LV_BTNMATRIX_CTRL_CHECKED);
            return;
        }
        s->keys[s->key_count++] = vk;
    } else if (!checked && found >= 0) {
        memmove(&s->keys[found], &s->keys[found + 1], sizeof(short) * (size_t) (s->key_count - found - 1));
        s->key_count--;
    }
    editor_update_preview(editor);
}

/* The matrix keeps every arrow key, so Down on its last row has to hand focus to the dialog
 * buttons itself, or the D-pad could never reach Save. */
static void editor_matrix_key(lv_event_t *e) {
    if (lv_event_get_key(e) != LV_KEY_DOWN) {
        return;
    }
    shortcut_editor_t *editor = lv_event_get_user_data(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(editor->matrix);
    size_t last_row_start = ((editor->key_count - 1) / EDITOR_KEYS_PER_ROW) * EDITOR_KEYS_PER_ROW;
    if (id != LV_BTNMATRIX_BTN_NONE && id < last_row_start) {
        return;
    }
    lv_obj_t *mbox = lv_obj_get_parent(lv_obj_get_parent(editor->matrix));
    lv_obj_t *btns = lv_msgbox_get_btns(mbox);
    lv_group_focus_obj(btns);
    lv_obj_add_state(btns, LV_STATE_FOCUS_KEY);
    lv_event_stop_processing(e);
}

static void editor_dialog_cb(lv_event_t *e) {
    shortcut_editor_t *editor = lv_event_get_user_data(e);
    lv_obj_t *mbox = lv_event_get_current_target(e);
    if (lv_event_get_target(e) != lv_msgbox_get_btns(mbox)) {
        return;
    }
    if (lv_msgbox_get_active_btn(mbox) == 1 && editor->shortcut.key_count > 0
        && app_configuration->custom_shortcuts_count < SHORTCUTS_CUSTOM_MAX) {
        shortcut_t *s = &app_configuration->custom_shortcuts[app_configuration->custom_shortcuts_count];
        *s = editor->shortcut;
        shortcut_sort_keys(s);
        shortcut_chord_text(s, s->name, sizeof(s->name));
        app_configuration->custom_shortcuts_count++;
        settings_save(app_configuration);
        editor->saved = true;
    }
    lv_msgbox_close_async(mbox);
}

static void editor_deleted(lv_event_t *e) {
    shortcut_editor_t *editor = lv_event_get_user_data(e);
    if (editor->done != NULL) {
        editor->done(editor->userdata, editor->saved);
    }
    lv_mem_free(editor->map);
    lv_mem_free(editor);
}

void shortcut_editor_open(shortcut_editor_done_cb done, void *userdata) {
    shortcut_editor_t *editor = lv_mem_alloc(sizeof(shortcut_editor_t));
    memset(editor, 0, sizeof(*editor));
    editor->done = done;
    editor->userdata = userdata;
    editor->keys = shortcut_keys(&editor->key_count);

    size_t rows = (editor->key_count + EDITOR_KEYS_PER_ROW - 1) / EDITOR_KEYS_PER_ROW;
    editor->map = lv_mem_alloc(sizeof(char *) * (editor->key_count + rows));
    size_t m = 0;
    for (size_t i = 0; i < editor->key_count; i++) {
        if (i > 0 && i % EDITOR_KEYS_PER_ROW == 0) {
            editor->map[m++] = "\n";
        }
        editor->map[m++] = editor->keys[i].name;
    }
    editor->map[m] = "";

    static const char *btn_texts[] = {translatable("Cancel"), translatable("Save"), ""};
    lv_obj_t *mbox = lv_msgbox_create_i18n(NULL, locstr("New shortcut"), NULL, btn_texts, false);
    lv_obj_set_style_max_width(mbox, LV_PCT(80), 0);
    lv_obj_set_width(mbox, LV_PCT(80));
    lv_obj_t *content = lv_msgbox_get_content(mbox);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(content, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(content, LV_DPX(10), 0);

    lv_obj_t *preview = lv_label_create(content);
    lv_obj_set_width(preview, LV_PCT(100));
    lv_obj_set_style_text_align(preview, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(preview, lv_theme_get_font_large(content), 0);
    editor->preview = preview;

    lv_obj_t *matrix = lv_btnmatrix_create(content);
    lv_btnmatrix_set_map(matrix, editor->map);
    /* CLICK_TRIG: without it this LVGL sends VALUE_CHANGED on press, before the release that
     * toggles CHECKED, so the picker read the old state and Save found no keys. NO_REPEAT keeps a
     * held button from sending more VALUE_CHANGED events without a toggle. */
    lv_btnmatrix_set_btn_ctrl_all(matrix, LV_BTNMATRIX_CTRL_CHECKABLE | LV_BTNMATRIX_CTRL_CLICK_TRIG
                                          | LV_BTNMATRIX_CTRL_NO_REPEAT);
    lv_obj_set_size(matrix, LV_PCT(100), LV_DPX(42) * (lv_coord_t) rows);
    lv_obj_set_style_text_font(matrix, lv_theme_get_font_small(matrix), LV_PART_ITEMS);
    lv_obj_set_style_pad_all(matrix, LV_DPX(4), 0);
    lv_obj_set_style_pad_gap(matrix, LV_DPX(4), 0);
    lv_obj_set_style_bg_color(matrix, lv_color_hex(0x2563EB), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(matrix, lv_color_white(), LV_PART_ITEMS | LV_STATE_CHECKED);
    editor->matrix = matrix;

    /* The theme gave the dialog its own modal group with the buttons in it; the matrix lives in
     * the content box, which that group does not watch, so add it by hand and focus it. */
    lv_group_t *group = lv_obj_get_group(lv_msgbox_get_btns(mbox));
    if (lv_obj_get_group(matrix) != NULL) {
        lv_group_remove_obj(matrix);
    }
    if (group != NULL) {
        lv_group_add_obj(group, matrix);
        lv_group_focus_obj(matrix);
        lv_obj_add_state(matrix, LV_STATE_FOCUS_KEY);
    }

    lv_obj_add_event_cb(matrix, editor_key_toggled, LV_EVENT_VALUE_CHANGED, editor);
    lv_obj_add_event_cb(matrix, editor_matrix_key, LV_EVENT_KEY | LV_EVENT_PREPROCESS, editor);
    lv_obj_add_event_cb(mbox, editor_dialog_cb, LV_EVENT_VALUE_CHANGED, editor);
    lv_obj_add_event_cb(mbox, editor_deleted, LV_EVENT_DELETE, editor);

    editor_update_preview(editor);
    lv_obj_center(mbox);
}
