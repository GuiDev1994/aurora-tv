#include "pacing_graph.h"

#include <stdlib.h>
#include <string.h>

#include "stream/video/frame_intervals.h"

typedef struct pacing_graph_t {
    lv_obj_t *range_label;
    uint32_t typical;
    int count;
    uint32_t intervals[FRAME_INTERVALS_MAX];
} pacing_graph_t;

static void graph_draw(lv_event_t *e);

static void graph_deleted(lv_event_t *e);

static int compare_intervals(const void *a, const void *b);

lv_obj_t *pacing_graph_create(lv_obj_t *parent, lv_obj_t *range_label) {
    pacing_graph_t *data = calloc(1, sizeof(*data));
    if (data == NULL) {
        return NULL;
    }
    data->range_label = range_label;
    lv_obj_t *graph = lv_obj_create(parent);
    lv_obj_remove_style_all(graph);
    lv_obj_clear_flag(graph, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(graph, LV_PCT(100), LV_DPX(40));
    lv_obj_add_event_cb(graph, graph_draw, LV_EVENT_DRAW_MAIN, data);
    lv_obj_add_event_cb(graph, graph_deleted, LV_EVENT_DELETE, data);
    lv_obj_set_user_data(graph, data);
    return graph;
}

void pacing_graph_refresh(lv_obj_t *graph) {
    pacing_graph_t *data = lv_obj_get_user_data(graph);
    data->count = frame_intervals_read(data->intervals);
    if (data->count == 0) {
        lv_label_set_text_static(data->range_label, "-");
    } else {
        uint32_t sorted[FRAME_INTERVALS_MAX];
        memcpy(sorted, data->intervals, sizeof(uint32_t) * (size_t) data->count);
        qsort(sorted, (size_t) data->count, sizeof(uint32_t), compare_intervals);
        data->typical = sorted[data->count / 2];
        lv_label_set_text_fmt(data->range_label, "%.1f - %.1f ms", sorted[0] / 1000.0,
                              sorted[data->count - 1] / 1000.0);
    }
    lv_obj_invalidate(graph);
}

/* Filled rectangles only: LVGL's SDL line drawing crashed the app on the TV. */
static void graph_draw(lv_event_t *e) {
    const pacing_graph_t *data = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target(e), &box);
    /* The panel's side padding. */
    box.x1 = (lv_coord_t) (box.x1 + LV_DPX(8));
    box.x2 = (lv_coord_t) (box.x2 - LV_DPX(8));
    const int32_t width = lv_area_get_width(&box), height = lv_area_get_height(&box);
    if (width <= 0 || height <= 0) {
        return;
    }

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_black();
    dsc.bg_opa = LV_OPA_30;
    lv_draw_rect(ctx, &dsc, &box);
    if (data->count == 0 || data->typical == 0) {
        return;
    }

    /* A bar of the usual length reaches the middle. A frame that took twice that, or longer, fills
     * the height. The newest frame is on the right. */
    dsc.bg_opa = LV_OPA_COVER;
    for (int i = 0; i < data->count; i++) {
        const uint32_t took = data->intervals[i];
        const uint32_t off = took > data->typical ? took - data->typical : data->typical - took;
        const uint32_t longest = data->typical * 2;
        int32_t bar = (int32_t) ((uint64_t) height * (took < longest ? took : longest) / longest);
        const int32_t slot = FRAME_INTERVALS_MAX - data->count + i;
        lv_area_t area;
        area.x1 = (lv_coord_t) (box.x1 + slot * width / FRAME_INTERVALS_MAX);
        area.x2 = (lv_coord_t) (box.x1 + (slot + 1) * width / FRAME_INTERVALS_MAX - 1);
        area.y1 = (lv_coord_t) (box.y2 + 1 - LV_MAX(bar, 1));
        area.y2 = box.y2;
        if (area.x2 < area.x1) {
            area.x2 = area.x1;
        }
        dsc.bg_color = off * 4 <= data->typical ? lv_palette_main(LV_PALETTE_GREEN)
                       : off * 2 <= data->typical ? lv_palette_main(LV_PALETTE_YELLOW)
                                                  : lv_palette_main(LV_PALETTE_RED);
        lv_draw_rect(ctx, &dsc, &area);
    }

    lv_area_t middle = {box.x1, (lv_coord_t) (box.y1 + height / 2), box.x2, (lv_coord_t) (box.y1 + height / 2)};
    dsc.bg_color = lv_color_white();
    dsc.bg_opa = LV_OPA_50;
    lv_draw_rect(ctx, &dsc, &middle);
}

static void graph_deleted(lv_event_t *e) {
    free(lv_event_get_user_data(e));
}

static int compare_intervals(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *) a, y = *(const uint32_t *) b;
    return x < y ? -1 : x > y;
}
