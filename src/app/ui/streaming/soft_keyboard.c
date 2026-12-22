/*
 * Full-size on-screen keyboard for the stream, after ProsperoLight's: function row, main
 * block, navigation cluster, arrows and numeric keypad, in a US or ABNT2 layout
 * (soft_keyboard_layouts.h). One widget draws every key, so the keys keep their real
 * proportions (a 7.5-key space bar, the gap around the arrows), which lv_btnmatrix cannot.
 *
 * Modifiers latch for the next key, as on ProsperoLight: Shift, Ctrl, Alt, AltGr and Win.
 * A latched modifier pressed again goes to the PC on its own (Win opens Start). Keys are held
 * on the PC for as long as the button is, so a held key repeats there.
 */

#include "soft_keyboard.h"
#include "soft_keyboard_layouts.h"

#include "app.h"
#include "app_settings.h"
#include "config.h"
#include "stream/input/keyboard_input.h"
#include "stream/input/session_input.h"
#include "stream/input/vk.h"
#include "stream/session.h"
#include "ui/common/button_hint.h"
#include "util/font.h"
#include "util/i18n.h"

#include <Limelight.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KBD_PANEL_BG    0x14171C
#define KBD_KEY_BG      0x2C2F36
#define KBD_KEY_CLOSE   0x4B5563
#define KBD_KEY_MARKED  0x1D4ED8
#define KBD_KEY_SELECT  0xE5E7EB
#define KBD_TEXT        0xF3F4F6
#define KBD_TEXT_DIM    0x9CA3AF
#define KBD_TEXT_SELECT 0x111318
#define KBD_KEY_PRESS   0x2563EB /* key going down: blue, white text */
#define KBD_KEY_RING    0x93C5FD
#define KBD_FLASH_MS    260      /* the blue fades out this long after the key comes up */
#define KBD_NONE        UINT32_MAX

#define LATCH_SHIFT 0x01u
#define LATCH_CTRL  0x02u
#define LATCH_ALT   0x04u
#define LATCH_WIN   0x08u
#define LATCH_ALTGR 0x10u

/* Row geometry in ProsperoLight's units: a short function row, then five rows. */
#define GEOM_FN_H 44
#define GEOM_ROW_Y 54
#define GEOM_ROW_STEP 58
#define GEOM_ROW_H 52
#define GEOM_TOTAL_H (GEOM_ROW_Y + 4 * GEOM_ROW_STEP + GEOM_ROW_H)

/* A key held on the PC: the modifiers that went down with it come up after it, in reverse. */
typedef struct {
    bool active;
    uint16_t vk;
    uint8_t flags;
    uint8_t mod_count;
    uint16_t mods[5];
} kbd_hold_t;

typedef struct {
    lv_obj_t *container;
    lv_obj_t *board;
    lv_obj_t *title;
    lv_obj_t *status;
    lv_group_t *group;
    stream_input_t *input;
    void (*on_close)(void *);
    void *on_close_userdata;

    int layout;
    uint32_t selected;
    uint8_t latches;
    bool caps;
    kbd_hold_t board_hold;   /* A or a pointer on a key */
    kbd_hold_t button_hold;  /* X, LB or Start */
    bool close_pending;      /* kbd_close_async is queued */

    /* Feedback: the key that is down (board or gamepad button) is drawn pressed with a bubble
     * of its label above it, then fades out after it comes up. */
    uint32_t pressed_key;     /* KBD_NONE when nothing is down */
    uint32_t flash_key;
    uint32_t flash_start;     /* lv_tick when the key came up */
    lv_timer_t *timer;        /* fade animation and pointer hover */
    bool pointer_hover;       /* the remote's pointer picks the selected key */
    lv_point_t last_pointer;

    /* Translated once, not per frame. */
    const char *text_close;
    const char *text_space;
    const char *text_title_fmt;
} soft_kbd_t;

static soft_kbd_t *g_active_kbd = NULL;

static const soft_kbd_layout_t *kbd_layout(const soft_kbd_t *kbd) {
    int id = kbd->layout >= 0 && kbd->layout < KEYBOARD_LAYOUT_COUNT ? kbd->layout : 0;
    return &soft_kbd_layouts[id];
}

/* ---- Layout logic (ProsperoLight's moonlight_keyboard_move / _label / _latch) ---------- */

static uint32_t kbd_key_rows(const soft_kbd_key_t *key) {
    return key->height ? key->height : 1u;
}

/* A tall key (keypad Enter, ABNT2 Enter) sits in every row it spans. */
static bool kbd_key_in_row(const soft_kbd_key_t *key, uint32_t row) {
    return row >= key->row && row < key->row + kbd_key_rows(key);
}

/* Left/right step to the next key of the row by position and wrap. Up/down go to the key of
 * the next row under the middle of the current one, or the nearest one across a gap, and wrap
 * too. Tall keys answer in every row they span. */
static uint32_t kbd_move(const soft_kbd_layout_t *layout, uint32_t selected, int horizontal, int vertical) {
    if (selected >= layout->key_count) {
        selected = SOFT_KBD_HOME_KEY;
    }
    const soft_kbd_key_t *from = &layout->keys[selected];

    if (horizontal) {
        uint32_t row = from->row;
        uint32_t next = KBD_NONE, wrap = KBD_NONE;
        for (uint32_t index = 0; index < layout->key_count; ++index) {
            const soft_kbd_key_t *key = &layout->keys[index];
            if (index == selected || !kbd_key_in_row(key, row)) {
                continue;
            }
            if (horizontal > 0) {
                if (key->x > from->x && (next == KBD_NONE || key->x < layout->keys[next].x)) {
                    next = index;
                }
                if (wrap == KBD_NONE || key->x < layout->keys[wrap].x) {
                    wrap = index;
                }
            } else {
                if (key->x < from->x && (next == KBD_NONE || key->x > layout->keys[next].x)) {
                    next = index;
                }
                if (wrap == KBD_NONE || key->x > layout->keys[wrap].x) {
                    wrap = index;
                }
            }
        }
        return next != KBD_NONE ? next : wrap != KBD_NONE ? wrap : selected;
    }
    if (!vertical) {
        return selected;
    }
    int center = from->x * 2 + from->width; /* in eighths */
    uint32_t row = vertical > 0 ? (from->row + kbd_key_rows(from)) % SOFT_KBD_ROWS
                                : (from->row + SOFT_KBD_ROWS - 1u) % SOFT_KBD_ROWS;
    uint32_t best = selected;
    int best_distance = 1 << 30;
    for (uint32_t index = 0; index < layout->key_count; ++index) {
        const soft_kbd_key_t *key = &layout->keys[index];
        if (index == selected || !kbd_key_in_row(key, row)) {
            continue;
        }
        int left = key->x * 2, right = (key->x + key->width) * 2;
        int distance = center < left ? left - center : center >= right ? center - right + 1 : 0;
        if (distance < best_distance) {
            best_distance = distance;
            best = index;
        }
    }
    return best;
}

static const char *kbd_label(const soft_kbd_t *kbd, const soft_kbd_key_t *key) {
    if (key->action == KBD_ACT_CLOSE) {
        return kbd->text_close;
    }
    if (key->virtual_key == VK_SPACE) {
        return kbd->text_space;
    }
    bool shifted = (kbd->latches & LATCH_SHIFT) != 0;
    bool upper = key->action == KBD_ACT_LETTER ? shifted != kbd->caps : shifted;
    return upper ? key->shifted : key->normal;
}

static uint8_t kbd_latch_of(uint8_t action) {
    switch (action) {
        case KBD_ACT_SHIFT:
            return LATCH_SHIFT;
        case KBD_ACT_CTRL:
            return LATCH_CTRL;
        case KBD_ACT_ALT:
            return LATCH_ALT;
        case KBD_ACT_WIN:
            return LATCH_WIN;
        case KBD_ACT_ALTGR:
            return LATCH_ALTGR;
        default:
            return 0;
    }
}

/* ---- Sending -------------------------------------------------------------------------- */

static char kbd_modifier_flag(uint16_t vk) {
    switch (vk) {
        case VK_LSHIFT:
            return MODIFIER_SHIFT;
        case VK_LCONTROL:
            return MODIFIER_CTRL;
        case VK_LMENU:
        case VK_RMENU:
            return MODIFIER_ALT;
        case VK_LWIN:
            return MODIFIER_META;
        default:
            return 0;
    }
}

/* The flags of the layout key that sends vk: ABNT2's own keys go non-normalized. */
static uint8_t kbd_key_flags(const soft_kbd_t *kbd, uint16_t vk) {
    const soft_kbd_layout_t *layout = kbd_layout(kbd);
    for (uint32_t i = 0; i < layout->key_count; i++) {
        if (layout->keys[i].virtual_key == vk && layout->keys[i].action != KBD_ACT_CLOSE) {
            return (layout->keys[i].flags & SOFT_KBD_NON_NORMALIZED) ? SS_KBE_FLAG_NON_NORMALIZED : 0;
        }
    }
    return 0;
}

static void kbd_send(soft_kbd_t *kbd, uint16_t vk, bool down, char held, uint8_t flags) {
    if (kbd->input == NULL) {
        return;
    }
    stream_input_send_key_event2(kbd->input, (short) vk, down, held, (char) flags);
}

static void kbd_refresh(soft_kbd_t *kbd);

/* Presses the latched modifiers (Ctrl, Shift, Alt, AltGr, Win) and then the key; each event
 * carries the modifiers held before it, as a real keyboard reports them. The latches drop. */
static void kbd_hold_press(soft_kbd_t *kbd, kbd_hold_t *hold, uint16_t vk) {
    static const struct {
        uint8_t latch;
        uint16_t vk;
    } order[] = {
            {LATCH_CTRL,  VK_LCONTROL},
            {LATCH_SHIFT, VK_LSHIFT},
            {LATCH_ALT,   VK_LMENU},
            {LATCH_ALTGR, VK_RMENU},
            {LATCH_WIN,   VK_LWIN},
    };
    memset(hold, 0, sizeof(*hold));
    char held = 0;
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        if (kbd->latches & order[i].latch) {
            kbd_send(kbd, order[i].vk, true, held, 0);
            held |= kbd_modifier_flag(order[i].vk);
            hold->mods[hold->mod_count++] = order[i].vk;
        }
    }
    hold->vk = vk;
    hold->flags = kbd_key_flags(kbd, vk);
    kbd_send(kbd, vk, true, held, hold->flags);
    hold->active = true;
    if (kbd->latches) {
        kbd->latches = 0;
        kbd_refresh(kbd);
    }
}

static void kbd_hold_release(soft_kbd_t *kbd, kbd_hold_t *hold) {
    if (!hold->active) {
        return;
    }
    char held = 0;
    for (int i = 0; i < hold->mod_count; i++) {
        held |= kbd_modifier_flag(hold->mods[i]);
    }
    kbd_send(kbd, hold->vk, false, held, hold->flags);
    for (int i = hold->mod_count - 1; i >= 0; i--) {
        held &= (char) ~kbd_modifier_flag(hold->mods[i]);
        kbd_send(kbd, hold->mods[i], false, held, 0);
    }
    hold->active = false;
}

static void kbd_tap(soft_kbd_t *kbd, uint16_t vk) {
    kbd_hold_t hold;
    kbd_hold_press(kbd, &hold, vk);
    kbd_hold_release(kbd, &hold);
}

static void kbd_close_async(void *data) {
    soft_kbd_t *kbd = data;
    /* Clear it first: the close deletes the container, and container_delete_cb must not cancel
     * this very call (lv_async_call_cancel from inside the call frees its info twice). */
    kbd->close_pending = false;
    if (kbd->on_close) {
        kbd->on_close(kbd->on_close_userdata);
    }
}

/* Deferred: the close deletes the widget whose event is still running. */
static void kbd_close(soft_kbd_t *kbd) {
    if (!kbd->close_pending) {
        kbd->close_pending = true;
        lv_async_call(kbd_close_async, kbd);
    }
}

/* ---- Press feedback ------------------------------------------------------------------- */

static void kbd_feedback_down(soft_kbd_t *kbd, uint32_t index) {
    kbd->pressed_key = index;
    kbd->flash_key = KBD_NONE;
    if (kbd->board != NULL) {
        lv_obj_invalidate(kbd->board);
    }
}

/* The key came up: it keeps the blue a moment and fades out (the timer redraws it). */
static void kbd_feedback_up(soft_kbd_t *kbd) {
    if (kbd->pressed_key == KBD_NONE) {
        return;
    }
    kbd->flash_key = kbd->pressed_key;
    kbd->flash_start = lv_tick_get();
    kbd->pressed_key = KBD_NONE;
    if (kbd->board != NULL) {
        lv_obj_invalidate(kbd->board);
    }
}

static uint32_t kbd_find_vk(const soft_kbd_layout_t *layout, uint16_t vk) {
    for (uint32_t i = 0; i < layout->key_count; i++) {
        if (layout->keys[i].virtual_key == vk) {
            return i;
        }
    }
    return KBD_NONE;
}

static bool kbd_hit_test(soft_kbd_t *kbd, const lv_point_t *point, uint32_t *index);

/* Runs the fade, and lets the remote's pointer pick the selected key as it moves over the
 * board, so a remote user sees the key before pressing it, as a gamepad user does. */
static void kbd_timer_cb(lv_timer_t *timer) {
    soft_kbd_t *kbd = timer->user_data;
    if (kbd == NULL || kbd->board == NULL) {
        return;
    }
    bool redraw = false;
    if (kbd->flash_key != KBD_NONE) {
        if (lv_tick_elaps(kbd->flash_start) >= KBD_FLASH_MS) {
            kbd->flash_key = KBD_NONE;
        }
        redraw = true;
    }
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        lv_point_t point;
        lv_indev_get_point(indev, &point);
        if (point.x == kbd->last_pointer.x && point.y == kbd->last_pointer.y) {
            continue;
        }
        bool primed = kbd->last_pointer.x != LV_COORD_MIN;
        kbd->last_pointer = point;
        if (!primed) {
            continue; /* where the pointer was before the keyboard opened is no choice */
        }
        uint32_t index;
        if (kbd_hit_test(kbd, &point, &index)) {
            if (index != kbd->selected || !kbd->pointer_hover) {
                kbd->selected = index;
                kbd->pointer_hover = true;
                redraw = true;
            }
        }
    }
    if (redraw) {
        lv_obj_invalidate(kbd->board);
    }
}

/* The selected key went down (A, OK or a pointer). Returns after any close: kbd may be gone. */
static void kbd_activate(soft_kbd_t *kbd) {
    const soft_kbd_layout_t *layout = kbd_layout(kbd);
    if (kbd->selected >= layout->key_count) {
        kbd->selected = SOFT_KBD_HOME_KEY;
    }
    kbd_feedback_down(kbd, kbd->selected);
    const soft_kbd_key_t *key = &layout->keys[kbd->selected];
    uint8_t latch = kbd_latch_of(key->action);
    if (latch) {
        if ((kbd->latches & latch) && latch != LATCH_SHIFT) {
            /* Pressed again: the modifier on its own (Win opens Start). */
            kbd->latches &= (uint8_t) ~latch;
            kbd_tap(kbd, key->virtual_key);
        } else {
            kbd->latches ^= latch;
        }
        kbd_refresh(kbd);
        return;
    }
    switch (key->action) {
        case KBD_ACT_CLOSE:
            kbd_close(kbd);
            return;
        case KBD_ACT_CAPS:
            kbd_send(kbd, key->virtual_key, true, 0, 0);
            kbd_send(kbd, key->virtual_key, false, 0, 0);
            kbd->caps = !kbd->caps;
            kbd_refresh(kbd);
            return;
        default:
            kbd_hold_release(kbd, &kbd->board_hold);
            kbd_hold_press(kbd, &kbd->board_hold, key->virtual_key);
            return;
    }
}

static void kbd_set_layout(soft_kbd_t *kbd, int layout) {
    kbd_hold_release(kbd, &kbd->board_hold);
    kbd_hold_release(kbd, &kbd->button_hold);
    kbd->layout = (layout % KEYBOARD_LAYOUT_COUNT + KEYBOARD_LAYOUT_COUNT) % KEYBOARD_LAYOUT_COUNT;
    kbd->pressed_key = KBD_NONE;
    kbd->flash_key = KBD_NONE;
    if (kbd->selected >= kbd_layout(kbd)->key_count) {
        kbd->selected = SOFT_KBD_HOME_KEY;
    }
    if (app_configuration->keyboard_layout != kbd->layout) {
        app_configuration->keyboard_layout = kbd->layout;
        settings_save(app_configuration);
    }
    kbd_refresh(kbd);
}

/* ---- Drawing -------------------------------------------------------------------------- */

static void kbd_key_area(const soft_kbd_key_t *key, const lv_area_t *board, lv_area_t *out) {
    lv_coord_t span = lv_area_get_width(board);
    lv_coord_t height = lv_area_get_height(board);
    lv_coord_t gap = LV_MAX(2, span / 280);
    lv_coord_t x1 = board->x1 + (lv_coord_t) (key->x * span / SOFT_KBD_UNITS);
    lv_coord_t x2 = board->x1 + (lv_coord_t) ((key->x + key->width) * span / SOFT_KBD_UNITS) - gap;
    uint32_t last = key->row + kbd_key_rows(key) - 1;
    int y = key->row == 0 ? 0 : GEOM_ROW_Y + (key->row - 1) * GEOM_ROW_STEP;
    int bottom = last == 0 ? GEOM_FN_H : GEOM_ROW_Y + (int) (last - 1) * GEOM_ROW_STEP + GEOM_ROW_H;
    out->x1 = x1;
    out->x2 = x2 - 1;
    out->y1 = board->y1 + (lv_coord_t) (y * height / GEOM_TOTAL_H);
    out->y2 = board->y1 + (lv_coord_t) (bottom * height / GEOM_TOTAL_H) - 1;
}

/* Arrow keys as triangles: the system font may not carry the arrow glyphs. */
static void kbd_draw_arrow(lv_draw_ctx_t *ctx, const lv_area_t *area, uint16_t vk, lv_color_t color) {
    lv_coord_t cx = (area->x1 + area->x2) / 2, cy = (area->y1 + area->y2) / 2;
    lv_coord_t r = LV_MIN(lv_area_get_width(area), lv_area_get_height(area)) / 5;
    lv_point_t p[3];
    switch (vk) {
        case VK_UP:
            p[0] = (lv_point_t) {cx, (lv_coord_t) (cy - r)};
            p[1] = (lv_point_t) {(lv_coord_t) (cx + r), (lv_coord_t) (cy + r)};
            p[2] = (lv_point_t) {(lv_coord_t) (cx - r), (lv_coord_t) (cy + r)};
            break;
        case VK_DOWN:
            p[0] = (lv_point_t) {(lv_coord_t) (cx - r), (lv_coord_t) (cy - r)};
            p[1] = (lv_point_t) {(lv_coord_t) (cx + r), (lv_coord_t) (cy - r)};
            p[2] = (lv_point_t) {cx, (lv_coord_t) (cy + r)};
            break;
        case VK_LEFT:
            p[0] = (lv_point_t) {(lv_coord_t) (cx - r), cy};
            p[1] = (lv_point_t) {(lv_coord_t) (cx + r), (lv_coord_t) (cy - r)};
            p[2] = (lv_point_t) {(lv_coord_t) (cx + r), (lv_coord_t) (cy + r)};
            break;
        default:
            p[0] = (lv_point_t) {(lv_coord_t) (cx - r), (lv_coord_t) (cy - r)};
            p[1] = (lv_point_t) {(lv_coord_t) (cx + r), cy};
            p[2] = (lv_point_t) {(lv_coord_t) (cx - r), (lv_coord_t) (cy + r)};
            break;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = color;
    dsc.bg_opa = LV_OPA_COVER;
    lv_draw_polygon(ctx, &dsc, p, 3);
}

/* One line, centred and clipped to its key: a label wider than its key used to wrap, and the
 * second line ("e" of Pause/Home, "Lk" of NumLk) showed under the key. */
static void kbd_draw_text(lv_draw_ctx_t *ctx, const lv_area_t *area, const char *text, const lv_font_t *font,
                          lv_color_t color, lv_opa_t opa) {
    lv_point_t size;
    lv_txt_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.align = LV_TEXT_ALIGN_CENTER;
    label.font = font;
    label.color = color;
    label.opa = opa;
    label.flag = LV_TEXT_FLAG_EXPAND;
    lv_area_t text_area;
    text_area.x1 = (lv_coord_t) ((area->x1 + area->x2 + 1) / 2 - size.x / 2);
    text_area.x2 = (lv_coord_t) (text_area.x1 + size.x);
    text_area.y1 = (lv_coord_t) ((area->y1 + area->y2 + 1) / 2 - size.y / 2);
    text_area.y2 = (lv_coord_t) (text_area.y1 + size.y);
    lv_area_t clip;
    const lv_area_t *saved_clip = ctx->clip_area;
    if (!_lv_area_intersect(&clip, saved_clip, area)) {
        return;
    }
    ctx->clip_area = &clip;
    lv_draw_label(ctx, &label, &text_area, text, NULL);
    ctx->clip_area = saved_clip;
}

static bool kbd_is_arrow(const soft_kbd_key_t *key) {
    return key->virtual_key >= VK_LEFT && key->virtual_key <= VK_DOWN && key->action == KBD_ACT_KEY;
}

/* How strongly the pressed look shows on a key: full while it is down, fading after. */
static lv_opa_t kbd_press_level(const soft_kbd_t *kbd, uint32_t index) {
    if (index == kbd->pressed_key) {
        return LV_OPA_COVER;
    }
    if (index == kbd->flash_key) {
        uint32_t elapsed = lv_tick_elaps(kbd->flash_start);
        if (elapsed < KBD_FLASH_MS) {
            return (lv_opa_t) (LV_OPA_COVER - elapsed * LV_OPA_COVER / KBD_FLASH_MS);
        }
    }
    return LV_OPA_TRANSP;
}

/* The pressed key's label, large, in a bubble above it (below it on the function row), so a
 * tap on the remote or the gamepad shows which key went to the PC. */
static void kbd_draw_bubble(lv_draw_ctx_t *ctx, soft_kbd_t *kbd, const lv_area_t *board, uint32_t index,
                            lv_opa_t opa, const lv_font_t *font) {
    const soft_kbd_key_t *key = &kbd_layout(kbd)->keys[index];
    lv_area_t area;
    kbd_key_area(key, board, &area);
    lv_coord_t row_h = (lv_coord_t) (GEOM_ROW_H * lv_area_get_height(board) / GEOM_TOTAL_H);
    const char *text = kbd_label(kbd, key);
    lv_point_t size = {0, 0};
    if (!kbd_is_arrow(key)) {
        lv_txt_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    }
    lv_coord_t w = LV_MAX((lv_coord_t) (size.x + LV_DPX(36)), (lv_coord_t) (row_h * 3 / 2));
    lv_coord_t h = (lv_coord_t) (row_h * 5 / 4);
    lv_coord_t gap = LV_DPX(6);
    lv_area_t bubble;
    bubble.x1 = (lv_coord_t) ((area.x1 + area.x2) / 2 - w / 2);
    bubble.x1 = LV_MAX(board->x1, LV_MIN(bubble.x1, (lv_coord_t) (board->x2 - w)));
    bubble.x2 = (lv_coord_t) (bubble.x1 + w);
    bubble.y2 = (lv_coord_t) (area.y1 - gap);
    bubble.y1 = (lv_coord_t) (bubble.y2 - h);
    if (bubble.y1 < board->y1) {
        bubble.y1 = (lv_coord_t) (area.y2 + gap);
        bubble.y2 = (lv_coord_t) (bubble.y1 + h);
    }

    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.radius = LV_DPX(10);
    rect.bg_color = lv_color_hex(KBD_KEY_PRESS);
    rect.bg_opa = opa;
    rect.border_color = lv_color_white();
    rect.border_width = LV_DPX(3);
    rect.border_opa = opa;
    rect.shadow_color = lv_color_black();
    rect.shadow_width = LV_DPX(18);
    rect.shadow_opa = (lv_opa_t) (opa / 2);
    lv_draw_rect(ctx, &rect, &bubble);
    if (kbd_is_arrow(key)) {
        kbd_draw_arrow(ctx, &bubble, key->virtual_key, lv_color_white());
    } else {
        kbd_draw_text(ctx, &bubble, text, font, lv_color_white(), opa);
    }
}

static void kbd_draw(lv_event_t *e) {
    lv_obj_t *board = lv_event_get_target(e);
    soft_kbd_t *kbd = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const soft_kbd_layout_t *layout = kbd_layout(kbd);
    lv_area_t coords;
    lv_obj_get_content_coords(board, &coords);

    const lv_font_t *font_large = lv_theme_get_font_normal(board);
    const lv_font_t *font_small = lv_theme_get_font_small(board);
    const lv_font_t *font_tiny = global ? global->ui.fonts.fonts.tiny : NULL;
    const lv_font_t *font_bubble = lv_theme_get_font_large(board);
    bool show_selection = lv_obj_has_state(board, LV_STATE_FOCUSED) || kbd->pointer_hover;

    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.radius = LV_DPX(6);
    rect.bg_opa = LV_OPA_COVER;

    uint32_t bubble_key = KBD_NONE;
    lv_opa_t bubble_opa = LV_OPA_TRANSP;
    for (uint32_t i = 0; i < layout->key_count; i++) {
        const soft_kbd_key_t *key = &layout->keys[i];
        lv_area_t area;
        kbd_key_area(key, &coords, &area);
        uint8_t latch = kbd_latch_of(key->action);
        bool marked = (latch && (kbd->latches & latch)) || (key->action == KBD_ACT_CAPS && kbd->caps);
        bool selected = show_selection && i == kbd->selected;
        lv_opa_t press = kbd_press_level(kbd, i);
        uint32_t fill = selected ? KBD_KEY_SELECT : marked ? KBD_KEY_MARKED
                                                           : key->action == KBD_ACT_CLOSE ? KBD_KEY_CLOSE : KBD_KEY_BG;
        rect.bg_color = lv_color_hex(fill);
        rect.bg_opa = LV_OPA_COVER;
        lv_draw_rect(ctx, &rect, &area);

        lv_color_t ink = lv_color_hex(selected ? KBD_TEXT_SELECT : KBD_TEXT);
        lv_area_t face = area;
        if (press > LV_OPA_TRANSP) {
            /* Pressed: a light ring and the key face pushed in, in blue. */
            rect.bg_color = lv_color_hex(KBD_KEY_RING);
            rect.bg_opa = press;
            lv_draw_rect(ctx, &rect, &area);
            lv_coord_t inset = LV_DPX(3);
            face.x1 = (lv_coord_t) (face.x1 + inset);
            face.y1 = (lv_coord_t) (face.y1 + inset);
            face.x2 = (lv_coord_t) (face.x2 - inset);
            face.y2 = (lv_coord_t) (face.y2 - inset);
            rect.bg_color = lv_color_hex(KBD_KEY_PRESS);
            lv_draw_rect(ctx, &rect, &face);
            if (press > LV_OPA_50) {
                ink = lv_color_white();
            }
            if (press > bubble_opa) {
                bubble_opa = press;
                bubble_key = i;
            }
        }

        if (kbd_is_arrow(key)) {
            kbd_draw_arrow(ctx, &face, key->virtual_key, ink);
            continue;
        }
        const char *text = kbd_label(kbd, key);
        lv_coord_t room = (lv_coord_t) (lv_area_get_width(&face) - LV_DPX(4));
        const lv_font_t *font = font_large;
        lv_point_t size;
        lv_txt_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        if (size.x > room || strlen(text) > 2) {
            font = font_small;
            lv_txt_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        }
        if (size.x > room && font_tiny) {
            font = font_tiny;
        }
        kbd_draw_text(ctx, &face, text, font, ink, LV_OPA_COVER);
    }
    if (bubble_key != KBD_NONE) {
        kbd_draw_bubble(ctx, kbd, &coords, bubble_key, bubble_opa, font_bubble ? font_bubble : font_large);
    }
}

/* The status line names a held modifier and how to send it on its own (ProsperoLight). */
static void kbd_refresh(soft_kbd_t *kbd) {
    if (kbd->title != NULL) {
        lv_label_set_text_fmt(kbd->title, kbd->text_title_fmt, kbd_layout(kbd)->name);
    }
    if (kbd->status != NULL) {
        const char *held = (kbd->latches & LATCH_WIN) ? "Win"
                           : (kbd->latches & LATCH_CTRL) ? "Ctrl"
                           : (kbd->latches & LATCH_ALT) ? "Alt"
                           : (kbd->latches & LATCH_ALTGR) ? "AltGr"
                           : (kbd->latches & LATCH_SHIFT) ? "Shift" : NULL;
        if (held != NULL) {
            lv_label_set_text_fmt(kbd->status, locstr("%s held: next key, or %s again to send it alone"),
                                  held, held);
        } else {
            lv_label_set_text(kbd->status, "");
        }
    }
    if (kbd->board != NULL) {
        lv_obj_invalidate(kbd->board);
    }
}

/* ---- Events --------------------------------------------------------------------------- */

static bool kbd_hit_test(soft_kbd_t *kbd, const lv_point_t *point, uint32_t *index) {
    const soft_kbd_layout_t *layout = kbd_layout(kbd);
    lv_area_t coords;
    lv_obj_get_content_coords(kbd->board, &coords);
    for (uint32_t i = 0; i < layout->key_count; i++) {
        lv_area_t area;
        kbd_key_area(&layout->keys[i], &coords, &area);
        if (_lv_area_is_point_on(&area, point, 0)) {
            *index = i;
            return true;
        }
    }
    return false;
}

static void kbd_event(lv_event_t *e) {
    soft_kbd_t *kbd = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    switch (code) {
        case LV_EVENT_KEY: {
            uint32_t key = lv_event_get_key(e);
            int h = key == LV_KEY_LEFT ? -1 : key == LV_KEY_RIGHT ? 1 : 0;
            int v = key == LV_KEY_UP ? -1 : key == LV_KEY_DOWN ? 1 : 0;
            if (h || v) {
                kbd->selected = kbd_move(kbd_layout(kbd), kbd->selected, h, v);
                kbd->pointer_hover = false;
                lv_obj_invalidate(kbd->board);
            } else if (key == LV_KEY_ESC) {
                kbd_close(kbd);
            }
            break;
        }
        case LV_EVENT_PRESSED: {
            lv_indev_t *indev = lv_indev_get_act();
            if (indev != NULL && lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
                lv_point_t point;
                lv_indev_get_point(indev, &point);
                uint32_t index;
                if (!kbd_hit_test(kbd, &point, &index)) {
                    break;
                }
                kbd->selected = index;
            }
            kbd_activate(kbd); /* may close the keyboard: nothing after it */
            break;
        }
        case LV_EVENT_RELEASED:
        case LV_EVENT_PRESS_LOST:
            kbd_hold_release(kbd, &kbd->board_hold);
            kbd_feedback_up(kbd);
            break;
        case LV_EVENT_FOCUSED:
        case LV_EVENT_DEFOCUSED:
            lv_obj_invalidate(kbd->board);
            break;
        default:
            break;
    }
}

static void container_delete_cb(lv_event_t *e) {
    soft_kbd_t *kbd = lv_event_get_user_data(e);
    if (kbd == NULL) {
        return;
    }
    if (kbd->close_pending) {
        lv_async_call_cancel(kbd_close_async, kbd);
        kbd->close_pending = false;
    }
    if (g_active_kbd == kbd) {
        g_active_kbd = NULL;
    }
    if (kbd->timer != NULL) {
        lv_timer_del(kbd->timer);
        kbd->timer = NULL;
    }
    kbd_hold_release(kbd, &kbd->board_hold);
    kbd_hold_release(kbd, &kbd->button_hold);
    if (kbd->board != NULL) {
        /* The board is deleted after this, with kbd already freed. */
        lv_obj_remove_event_cb_with_user_data(kbd->board, kbd_event, kbd);
        lv_obj_remove_event_cb_with_user_data(kbd->board, kbd_draw, kbd);
    }
    kbd->board = NULL;
    kbd->title = NULL;
    kbd->status = NULL;
    if (kbd->input != NULL) {
        keyboard_input_force_release_all_modifiers(kbd->input, true);
        stream_input_flush_pressed_keys(kbd->input);
    }
    if (kbd->group) {
        lv_group_del(kbd->group);
    }
    free(kbd);
}

lv_group_t *soft_keyboard_get_group(lv_obj_t *keyboard_container) {
    soft_kbd_t *kbd = lv_obj_get_user_data(keyboard_container);
    return kbd ? kbd->group : NULL;
}

void soft_keyboard_focus_keys(lv_obj_t *keyboard_container) {
    soft_kbd_t *kbd = keyboard_container ? lv_obj_get_user_data(keyboard_container) : NULL;
    if (kbd && kbd->board) {
        lv_group_focus_obj(kbd->board);
    }
}

void soft_keyboard_request_close(void) {
    if (g_active_kbd != NULL) {
        kbd_close(g_active_kbd);
    }
}

bool soft_keyboard_gamepad_shortcut(soft_kbd_gp_action_t action, bool pressed) {
    soft_kbd_t *kbd = g_active_kbd;
    if (!kbd || !kbd->board) {
        return false;
    }
    uint16_t vk = 0;
    switch (action) {
        case SOFT_KBD_GP_BACKSPACE:
            vk = VK_BACK;
            break;
        case SOFT_KBD_GP_SPACE:
            vk = VK_SPACE;
            break;
        case SOFT_KBD_GP_ENTER:
            vk = VK_RETURN;
            break;
        case SOFT_KBD_GP_SHIFT:
            if (pressed) {
                kbd->latches ^= LATCH_SHIFT;
                kbd_feedback_down(kbd, kbd_find_vk(kbd_layout(kbd), VK_LSHIFT));
                kbd_refresh(kbd);
            } else {
                kbd_feedback_up(kbd);
            }
            return true;
        case SOFT_KBD_GP_LAYOUT:
            if (pressed) {
                kbd_set_layout(kbd, kbd->layout + 1);
            }
            return true;
        default:
            return false;
    }
    if (pressed) {
        kbd_hold_release(kbd, &kbd->button_hold);
        kbd_feedback_down(kbd, kbd_find_vk(kbd_layout(kbd), vk));
        kbd_hold_press(kbd, &kbd->button_hold, vk);
    } else if (kbd->button_hold.active && kbd->button_hold.vk == vk) {
        kbd_hold_release(kbd, &kbd->button_hold);
        kbd_feedback_up(kbd);
    }
    return true;
}

static lv_obj_t *kbd_hint_label(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_color(label, lv_color_hex(KBD_TEXT_DIM), 0);
    lv_obj_set_style_text_font(label, lv_theme_get_font_small(parent), 0);
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t *soft_keyboard_create(lv_obj_t *parent, session_t *session,
                               void (*on_close_cb)(void *userdata), void *userdata) {
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);

    soft_kbd_t *kbd = calloc(1, sizeof(soft_kbd_t));
    if (!kbd) {
        return cont;
    }
    kbd->container = cont;
    kbd->input = session ? session_get_input(session) : NULL;
    kbd->on_close = on_close_cb;
    kbd->on_close_userdata = userdata;
    kbd->layout = app_configuration->keyboard_layout;
    kbd->selected = SOFT_KBD_HOME_KEY;
    kbd->pressed_key = KBD_NONE;
    kbd->flash_key = KBD_NONE;
    kbd->last_pointer = (lv_point_t) {LV_COORD_MIN, LV_COORD_MIN};
    kbd->group = lv_group_create();
    kbd->text_close = locstr("Close");
    kbd->text_space = locstr("Space");
    kbd->text_title_fmt = locstr("Keyboard %s");
    lv_obj_set_user_data(cont, kbd);
    lv_obj_add_event_cb(cont, container_delete_cb, LV_EVENT_DELETE, kbd);
    g_active_kbd = kbd;

    /* The whole width of the screen, docked at the bottom; ProsperoLight's 400 px of 1080 tall
     * (plus the header and hint rows). The keys scale with the board. */
    lv_obj_update_layout(parent);
    lv_coord_t screen_w = lv_obj_get_width(parent), screen_h = lv_obj_get_height(parent);
    lv_coord_t panel_w = screen_w;
    lv_coord_t panel_h = (lv_coord_t) (screen_h * 46 / 100);

    lv_obj_t *panel = lv_obj_create(cont);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, panel_w, panel_h);
    lv_obj_align(panel, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(KBD_PANEL_BG), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_90, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, LV_DPX(10), 0);
    lv_obj_set_style_pad_row(panel, LV_DPX(6), 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *header = lv_obj_create(panel);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, LV_DPX(12), 0);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    kbd->title = lv_label_create(header);
    lv_obj_set_style_text_color(kbd->title, lv_color_hex(KBD_TEXT), 0);
    kbd->status = kbd_hint_label(header, "");
    lv_obj_set_flex_grow(kbd->status, 1);
    lv_label_set_long_mode(kbd->status, LV_LABEL_LONG_DOT);

    lv_obj_t *board = lv_obj_create(panel);
    lv_obj_remove_style_all(board);
    lv_obj_set_width(board, LV_PCT(100));
    lv_obj_set_flex_grow(board, 1);
    lv_obj_add_flag(board, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);
    kbd->board = board;
    lv_obj_add_event_cb(board, kbd_draw, LV_EVENT_DRAW_MAIN, kbd);
    lv_obj_add_event_cb(board, kbd_event, LV_EVENT_ALL, kbd);
    lv_group_add_obj(kbd->group, board);
    lv_group_focus_obj(board);
    kbd->timer = lv_timer_create(kbd_timer_cb, 16, kbd);

    lv_obj_t *hints = button_hint_bar_create(panel);
    button_hint_bar_add(hints, UI_BUTTON_A, locstr("Type"));
    button_hint_bar_add(hints, UI_BUTTON_X, locstr("Delete"));
    button_hint_bar_add(hints, UI_BUTTON_Y, "Shift");
    button_hint_bar_add(hints, UI_BUTTON_LB, locstr("Space"));
    button_hint_bar_add(hints, UI_BUTTON_RB, locstr("Layout"));
    button_hint_bar_add(hints, UI_BUTTON_B, locstr("Close"));
    button_hint_bar_add(hints, UI_BUTTON_START, locstr("Enter"));


    kbd_refresh(kbd);
    return cont;
}
