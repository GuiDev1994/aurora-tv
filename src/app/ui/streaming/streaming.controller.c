#include "app.h"
#include "app_session.h"
#include "streaming.controller.h"
#include "pacing_graph.h"
#include "picture_film.h"
#include "soft_keyboard.h"

#include <SDL.h>
#include "stream/video/session_video.h"
#include "ui/root.h"
#include "ui/common/progress_dialog.h"
#include "ui/common/button_hint.h"
#include "ui/settings/settings.controller.h"
#include "stream/input/keyboard_input.h"
#include "util/shortcuts.h"
#include "lvgl/theme/lv_theme_moonlight.h"
#include "lvgl/font/material_icons_regular_symbols.h"
#include "app_settings.h"
#include "lvgl/lv_ext_utils.h"
#include "lvgl/util/lv_app_utils.h"

#include "util/bus.h"
#include "stream/session.h"
#include "util/user_event.h"
#include "util/i18n.h"
#include "util/log_overlay.h"
#include "logging.h"

#if TARGET_WEBOS
#include "platform/webos/picture_calibration.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void exit_streaming(lv_event_t *event);

static void suspend_streaming(lv_event_t *event);

static void open_keyboard(lv_event_t *event);

static void toggle_vmouse(lv_event_t *event);

static void stream_fragment_del_timer_cb(lv_timer_t *timer);

static void hide_overlay(lv_event_t *event);

static void overlay_clicked(lv_event_t *event);
static void hide_overlay_impl(streaming_controller_t *controller);

static void on_cancel_key(lv_event_t *event);

static void soft_keyboard_close_cb(void *userdata);

static bool show_overlay(streaming_controller_t *controller);

static void on_view_created(lv_fragment_t *self, lv_obj_t *view);

static void on_delete_obj(lv_fragment_t *self, lv_obj_t *view);

static void on_obj_deleted(lv_fragment_t *self, lv_obj_t *view);

static bool on_event(lv_fragment_t *self, int code, void *userdata);

static void constructor(lv_fragment_t *self, void *args);

static void controller_dtor(lv_fragment_t *self);

static void overlay_key_cb(lv_event_t *e);

static void update_buttons_layout(streaming_controller_t *controller);

static void pin_toggle(lv_event_t *e);

static void pin_clicked(lv_event_t *e);

static void compact_clicked(lv_event_t *e);

static void stats_toggle_compact(void *userdata);

/* Direction of the next stats style change: the quick settings row steps both ways. */
static int stats_style_step = 1;

static void stats_bind(streaming_controller_t *controller);

static bool stats_btn_focused(streaming_controller_t *controller);

static void overlay_release_mouse(streaming_controller_t *controller);

static void open_shortcuts(lv_event_t *event);

static void stats_card_clicked(lv_event_t *event);

static void open_settings_impl(streaming_controller_t *controller);

static void settings_closed_cb(void *userdata);

static void shortcuts_page_show(streaming_controller_t *controller);

static void shortcuts_page_close(streaming_controller_t *controller);

static bool shortcuts_page_shown(streaming_controller_t *controller);

static void quick_page_show(streaming_controller_t *controller);

static void quick_refresh(streaming_controller_t *controller);

static void quick_page_close(streaming_controller_t *controller);

static void quick_page_hide(streaming_controller_t *controller);

static bool quick_page_shown(streaming_controller_t *controller);

static void open_quick_settings(lv_event_t *event);

static void shortcuts_rebuild(streaming_controller_t *controller, int focus_index);

static void dock_navigate(streaming_controller_t *controller, uint32_t key);

static void log_row_clicked(lv_event_t *event);

static void log_changed(void *userdata);

static void streaming_set_stats_pinned(streaming_controller_t *controller, bool pinned);

/** Pretty codec label for stats (matches session_video video_format_name strings). */
static const char *streaming_codec_display(const char *fmt) {
    if (fmt == NULL || fmt[0] == '\0') {
        return "-";
    }
    if (strcmp(fmt, "H264") == 0) {
        return "H.264";
    }
    if (strcmp(fmt, "H265") == 0) {
        return "H.265";
    }
    if (strcmp(fmt, "H265 10bit") == 0) {
        return "H.265 10bit";
    }
    if (strcmp(fmt, "AV1 8bit") == 0) {
        return "AV1";
    }
    if (strcmp(fmt, "AV1 10bit") == 0) {
        return "AV1 10bit";
    }
    return fmt;
}

/** Compact codec label matching Moonlight Qt (e.g. "AV1 10-bit", "H.265"). */
static const char *streaming_codec_compact_text(const char *fmt) {
    if (fmt == NULL || fmt[0] == '\0') {
        return "-";
    }
    if (strcmp(fmt, "H264") == 0) {
        return "H.264";
    }
    if (strcmp(fmt, "H265") == 0) {
        return "H.265";
    }
    if (strcmp(fmt, "H265 10bit") == 0) {
        return "H.265 10-bit";
    }
    if (strcmp(fmt, "AV1 8bit") == 0) {
        return "AV1";
    }
    if (strcmp(fmt, "AV1 10bit") == 0) {
        return "AV1 10-bit";
    }
    return fmt;
}

const lv_fragment_class_t streaming_controller_class = {
        .constructor_cb = constructor,
        .destructor_cb = controller_dtor,
        .create_obj_cb = streaming_scene_create,
        .obj_created_cb = on_view_created,
        .obj_will_delete_cb = on_delete_obj,
        .obj_deleted_cb = on_obj_deleted,
        .event_cb = on_event,
        .instance_size = sizeof(streaming_controller_t),
};

static bool overlay_showing = false, overlay_pinned = false;
static streaming_controller_t *current_controller = NULL;

bool streaming_overlay_shown() {
    return overlay_showing;
}

bool streaming_soft_keyboard_shown() {
    return current_controller != NULL && current_controller->soft_kbd != NULL;
}

bool streaming_stats_shown() {
    return overlay_showing || overlay_pinned;
}

static int sys_cpu_pct = -1;
static int sys_ram_pct = -1;
/** Degrees Celsius; -1 where the TV does not tell. */
static int sys_soc_temp = -1;
static unsigned sys_ram_used_mb;
static unsigned sys_ram_total_mb;
static unsigned long long sys_cpu_idle;
static unsigned long long sys_cpu_total;

/* ~1 Hz via streaming_refresh_stats. Three small /proc reads, no extra threads. */
static void sample_sys_load(void) {
    FILE *f = fopen("/proc/stat", "r");
    if (f != NULL) {
        unsigned long long u = 0, n = 0, s = 0, idle = 0, iw = 0, irq = 0, sirq = 0, st = 0;
        if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &u, &n, &s, &idle, &iw, &irq, &sirq, &st) >= 4) {
            unsigned long long idle_all = idle + iw;
            unsigned long long total = u + n + s + idle + iw + irq + sirq + st;
            if (sys_cpu_total > 0 && total > sys_cpu_total) {
                unsigned long long dt = total - sys_cpu_total;
                unsigned long long di = idle_all - sys_cpu_idle;
                int pct = (int) (((dt - di) * 100) / dt);
                if (pct < 0) {
                    pct = 0;
                } else if (pct > 100) {
                    pct = 100;
                }
                sys_cpu_pct = pct;
            }
            sys_cpu_idle = idle_all;
            sys_cpu_total = total;
        }
        fclose(f);
    }

    f = fopen("/proc/meminfo", "r");
    if (f != NULL) {
        char key[32];
        unsigned long val = 0;
        unsigned long mem_total = 0, mem_avail = 0;
        int got = 0;
        while (got < 2 && fscanf(f, "%31s %lu kB", key, &val) == 2) {
            if (strcmp(key, "MemTotal:") == 0) {
                mem_total = val;
                got++;
            } else if (strcmp(key, "MemAvailable:") == 0) {
                mem_avail = val;
                got++;
            }
        }
        fclose(f);
        if (mem_total > 0) {
            unsigned long used = mem_total > mem_avail ? mem_total - mem_avail : 0;
            sys_ram_total_mb = (unsigned) ((mem_total + 512) / 1024);
            sys_ram_used_mb = (unsigned) ((used + 512) / 1024);
            sys_ram_pct = (int) (used * 100 / mem_total);
        }
    }

    /* What LG's own fancontroller service reads. Open to apps, no root needed. */
    sys_soc_temp = -1;
    f = fopen("/proc/thermalinfo/soc_temperature", "r");
    if (f != NULL) {
        int temp = 0;
        if (fscanf(f, "%d", &temp) == 1 && temp > 0 && temp < 150) {
            sys_soc_temp = temp;
        }
        fclose(f);
    }
}

/**
 * "Host 4.1 · Net 2 · Dec 5.3 ms": the PC's capture and encode, the network round trip, and the TV's
 * decoder. A part nobody measured is left out.
 */
static int streaming_format_latency(char *out, size_t size, bool have_host, float host_ms, unsigned net_ms,
                                    bool have_decode, float decode_ms) {
    char host[24] = "", decode[24] = "";
    if (have_host) {
        snprintf(host, sizeof(host), "Host %.1f \xC2\xB7 ", host_ms);
    }
    if (have_decode) {
        snprintf(decode, sizeof(decode), " \xC2\xB7 Dec %.1f", decode_ms);
    }
    return snprintf(out, size, "%sNet %u%s ms", host, net_ms, decode);
}

bool streaming_refresh_stats() {
    streaming_controller_t *controller = current_controller;
    if (!controller) { return false; }
    if (!streaming_stats_shown()) {
        return false;
    }
    app_t *app = controller->global;
    const struct VIDEO_STATS *dst = &vdec_summary_stats;
    const struct VIDEO_INFO *info = &vdec_stream_info;
    sample_sys_load();

    if (controller->stats_compact_label != NULL) {
        char stats_line[384];

        const char *codec = streaming_codec_compact_text(vdec_stream_info.format);
        const char *hdr_suffix = app_configuration->hdr ? " HDR" : "";
        int w = info->width > 0 ? info->width : 0;
        int h = info->height > 0 ? info->height : 0;
        float lossPct = (dst->totalFrames > 0)
            ? (float) dst->networkDroppedFrames / (float) dst->totalFrames * 100.0f
            : 0.0f;
        /* receivedBytes*8 / (delta_ms/1000) is bits/s; Mbps = bps / 1e6. */
        float bitrateMbps = (float) dst->currentBitrateKbps / 1000000.0f;

        float hostMs = 0.0f;
        float submitMs = 0.0f;
        float decOnlyMs = 0.0f;
        bool have_decode = false;
        bool have_encode = false;
        if (dst->submittedFrames) {
            submitMs = (float) dst->totalSubmitTime / (float) dst->submittedFrames;
            if (vdec_stream_info.has_host_latency) {
                hostMs = (float) dst->totalCaptureLatency / (float) dst->submittedFrames / 10.0f;
                have_encode = true;
            }
            if (vdec_stream_info.has_decoder_latency) {
                decOnlyMs = dst->avgDecoderLatency;
                have_decode = true;
            }
        }
        float totalMs = (float) dst->rtt + hostMs + submitMs + decOnlyMs;

        const char *audio_ch = audio_stream_info.channels;
        if (audio_ch == NULL || audio_ch[0] == '\0') {
            audio_ch = "-";
        } else if (strcmp(audio_ch, "5.1ch") == 0) {
            audio_ch = "5.1";
        } else if (strcmp(audio_ch, "7.1ch") == 0) {
            audio_ch = "7.1";
        }

        if (app_configuration->stats_style == STATS_STYLE_MICRO) {
            int n = snprintf(stats_line, sizeof(stats_line), "%.2f FPS", dst->decodedFps);
            if (have_decode && n > 0 && (size_t) n < sizeof(stats_line)) {
                n += snprintf(stats_line + n, sizeof(stats_line) - (size_t) n, "  %.1f ms", decOnlyMs);
            }
            if (sys_soc_temp >= 0 && n > 0 && (size_t) n < sizeof(stats_line)) {
                snprintf(stats_line + n, sizeof(stats_line) - (size_t) n, "  %d\xC2\xB0""C", sys_soc_temp);
            }
            lv_label_set_text(controller->stats_compact_label, stats_line);
            lv_color_t qc = totalMs <= 25.0f ? lv_palette_main(LV_PALETTE_GREEN)
                          : totalMs <= 30.0f ? lv_palette_main(LV_PALETTE_YELLOW)
                          : lv_palette_main(LV_PALETTE_RED);
            lv_obj_set_style_text_color(controller->stats_quality_indicator, qc, 0);
            return true;
        }
        (void) audio_ch;

        int len = snprintf(stats_line, sizeof(stats_line),
                           "%dx%d %s%s  %.2f FPS  FD %.2f%%  BW %.1f Mbps | ",
                           w, h, codec, hdr_suffix,
                           dst->decodedFps, lossPct, bitrateMbps);
        if (len > 0 && (size_t) len < sizeof(stats_line)) {
            len += streaming_format_latency(stats_line + len, sizeof(stats_line) - (size_t) len, have_encode, hostMs,
                                            dst->rtt, have_decode, decOnlyMs);
        }
        if (len > 0 && (size_t) len < sizeof(stats_line)) {
            if (audio_stream_info.feedFailures > 0 || audio_stream_info.maxGapMs >= 40) {
                snprintf(stats_line + len, sizeof(stats_line) - (size_t) len,
                         " | %s AF %u AG %u", audio_ch,
                         (unsigned) audio_stream_info.feedFailures,
                         (unsigned) audio_stream_info.maxGapMs);
            } else {
                snprintf(stats_line + len, sizeof(stats_line) - (size_t) len, " | %s", audio_ch);
            }
        }
        if (sys_soc_temp >= 0 || sys_ram_pct >= 0) {
            size_t used = strlen(stats_line);
            if (used < sizeof(stats_line) - 16) {
                if (sys_soc_temp >= 0) {
                    snprintf(stats_line + used, sizeof(stats_line) - used, " | %d\xC2\xB0""C", sys_soc_temp);
                } else if (sys_cpu_pct >= 0) {
                    snprintf(stats_line + used, sizeof(stats_line) - used, " C%d%% R%d%%",
                             sys_cpu_pct, sys_ram_pct);
                } else {
                    snprintf(stats_line + used, sizeof(stats_line) - used, " R%d%%", sys_ram_pct);
                }
            }
        }
        lv_label_set_text(controller->stats_compact_label, stats_line);
        /* Quality dot: green ≤25ms, yellow ≤30ms, red >30ms */
        if (controller->stats_quality_indicator) {
            lv_color_t qc = totalMs <= 25.0f ? lv_palette_main(LV_PALETTE_GREEN)
                          : totalMs <= 30.0f ? lv_palette_main(LV_PALETTE_YELLOW)
                          : lv_palette_main(LV_PALETTE_RED);
            lv_obj_set_style_text_color(controller->stats_quality_indicator, qc, 0);
        }
        return true;
    }

    const char *hdr_str = app_configuration->hdr ? "HDR" : "SDR";
    const char *codec = streaming_codec_display(vdec_stream_info.format);
    const char *vdec_id = SS4S_ModuleInfoGetId(app->ss4s.selection.video_module);
    const char *adec_id = SS4S_ModuleInfoGetId(app->ss4s.selection.audio_module);

    float hostMs = 0.0f;
    float submitMs = 0.0f;
    float decOnlyMs = 0.0f;
    if (dst->submittedFrames) {
        submitMs = (float) dst->totalSubmitTime / (float) dst->submittedFrames;
        if (vdec_stream_info.has_host_latency) {
            hostMs = (float) dst->totalCaptureLatency / (float) dst->submittedFrames / 10.0f;
        }
        if (vdec_stream_info.has_decoder_latency) {
            decOnlyMs = dst->avgDecoderLatency;
        }
    }
    float totalMs = (float) dst->rtt + hostMs + submitMs + decOnlyMs;
    lv_label_set_text_fmt(controller->stats_items.game_fps, "%.1f", dst->decodedFps);
    lv_label_set_text_fmt(controller->stats_items.total_ms, "%.1f", totalMs);
    lv_label_set_text_fmt(controller->stats_items.ping, "%u", (unsigned) dst->rtt);

    float loss_pct = (dst->totalFrames > 0)
        ? (float) dst->networkDroppedFrames / (float) dst->totalFrames * 100.0f
        : 0.0f;
    lv_label_set_text_fmt(controller->stats_items.frame_loss, "%.2f%% (%u %s)",
                          loss_pct, (unsigned) dst->networkDroppedFrames, locstr("total"));
    lv_label_set_text_fmt(controller->stats_items.bandwidth, "%.1f Mbps",
                          (float) dst->currentBitrateKbps / 1000000.0f);

    float stream_hz = dst->decodedFps > 0.05f ? dst->decodedFps : (float) app_configuration->stream.fps;
    if (info->width > 0 && info->height > 0) {
        lv_label_set_text_fmt(controller->stats_items.resolution, "%d x %d @ %.1f",
                              info->width, info->height, stream_hz);
    } else {
        lv_label_set_text(controller->stats_items.resolution, "-");
    }
    lv_label_set_text_fmt(controller->stats_items.codec, "%s %s", codec, hdr_str);
    lv_label_set_text(controller->stats_items.decoder, vdec_id ? vdec_id : "-");

    if (controller->stats_items.cpu_ram != NULL) {
        if (sys_cpu_pct >= 0 && sys_ram_total_mb > 0) {
            lv_label_set_text_fmt(controller->stats_items.cpu_ram, "%d%% · %u/%uM",
                                  sys_cpu_pct, sys_ram_used_mb, sys_ram_total_mb);
        } else if (sys_ram_total_mb > 0) {
            lv_label_set_text_fmt(controller->stats_items.cpu_ram, "- · %u/%uM",
                                  sys_ram_used_mb, sys_ram_total_mb);
        } else {
            lv_label_set_text(controller->stats_items.cpu_ram, "-");
        }
    }
    lv_label_set_text_fmt(controller->stats_items.audio, "%s, %s (%s)", audio_stream_info.format,
                          audio_stream_info.channels, adec_id ? adec_id : "-");

    if (controller->stats_items.pacing != NULL) {
        pacing_graph_refresh(controller->stats_items.pacing);
    }

    if (dst->submittedFrames) {
        if (vdec_stream_info.has_host_latency) {
            float avgCapLatency = (float) dst->totalCaptureLatency / (float) dst->submittedFrames / 10.0f;
            lv_label_set_text_fmt(controller->stats_items.host_latency, "%.2f ms", avgCapLatency);
        } else {
            lv_label_set_text(controller->stats_items.host_latency, locstr("not available"));
        }
        if (vdec_stream_info.has_decoder_latency) {
            lv_label_set_text_fmt(controller->stats_items.vdec_latency, "%.2f ms", dst->avgDecoderLatency);
        } else {
            lv_label_set_text(controller->stats_items.vdec_latency, locstr("not available"));
        }
    } else {
        lv_label_set_text(controller->stats_items.host_latency, "-");
        lv_label_set_text(controller->stats_items.vdec_latency, "-");
    }

    return true;
}

void streaming_notice_show(const char *message) {
    streaming_controller_t *controller = current_controller;
    if (!controller) { return; }
    lv_label_set_text(controller->notice_label, message);
    if (message && message[0]) {
        lv_obj_clear_flag(controller->notice, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(controller->notice, LV_OBJ_FLAG_HIDDEN);
    }
}

static void constructor(lv_fragment_t *self, void *args) {
    streaming_controller_t *controller = (streaming_controller_t *) self;
    current_controller = controller;

    overlay_showing = false;

    streaming_styles_init(controller);

    const streaming_scene_arg_t *arg = (streaming_scene_arg_t *) args;
    controller->global = arg->global;
    controller->settings_fragment = NULL;
    snprintf(controller->app_name, sizeof(controller->app_name), "%s", arg->app.name ? arg->app.name : "");
    if (app_session_begin(arg->global, &arg->uuid, &arg->app) != 0) {
        commons_log_error("Streaming", "Failed to start session");
        lv_async_call((lv_async_cb_t) lv_fragment_del, controller);
    }
}

static void controller_dtor(lv_fragment_t *self) {
    streaming_controller_t *fragment = (streaming_controller_t *) self;
    streaming_styles_reset(fragment);
    if (current_controller == fragment) {
        current_controller = NULL;
    }
    fragment->soft_kbd = NULL; /* Will be deleted with parent */
}

static bool on_event(lv_fragment_t *self, int code, void *userdata) {
    LV_UNUSED(userdata);
    streaming_controller_t *controller = (streaming_controller_t *) self;
    switch (code) {
        case USER_STREAM_CONNECTING: {
            controller->progress = progress_dialog_create(locstr("Connecting..."));
            if (lv_obj_check_type(controller->progress->parent, &lv_msgbox_backdrop_class)) {
                lv_obj_set_style_bg_opa(controller->progress->parent, LV_OPA_TRANSP, 0);
            }
            lv_obj_set_width(controller->progress, LV_DPX(300));
            lv_obj_set_height(controller->progress, LV_DPX(100));
            lv_obj_add_flag(controller->overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(controller->hint, LV_OBJ_FLAG_HIDDEN);
            return true;
        }
        case USER_STREAM_OPEN: {
            if (controller->progress) {
                lv_msgbox_close(controller->progress);
                controller->progress = NULL;
            }
            lv_obj_add_flag(controller->overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(controller->hint, LV_OBJ_FLAG_HIDDEN);

            if (app_configuration->show_stats_on_start) {
                streaming_set_stats_pinned(controller, true);
            }
            break;
        }
        case USER_STREAM_CLOSE: {
            controller->progress = progress_dialog_create(locstr("Disconnecting..."));
            lv_obj_add_flag(controller->overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(controller->stats, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(controller->hint, LV_OBJ_FLAG_HIDDEN);
            break;
        }
        case USER_STREAM_FINISHED: {
            if (controller->progress) {
                lv_msgbox_close(controller->progress);
                controller->progress = NULL;
            }
            if (streaming_errno != 0) {
                lv_timer_create(stream_fragment_del_timer_cb, 50, controller);
            } else {
                lv_async_call((lv_async_cb_t) lv_fragment_del, controller);
            }
            break;
        }
        case USER_OPEN_OVERLAY: {
            show_overlay(controller);
            return true;
        }
        case USER_CLOSE_SOFT_KEYBOARD: {
            /* Bus callbacks run inside SDL_FilterEvents with SDL's event queue locked: deleting the
             * keyboard there (mouse grab, evmouse, key releases) froze the app. Do it from LVGL. */
            if (streaming_soft_keyboard_shown()) {
                soft_keyboard_request_close();
            }
            return true;
        }
        case USER_TOGGLE_STATS_PIN: {
            streaming_toggle_stats_pin();
            return true;
        }
        case USER_TOGGLE_VMOUSE: {
            if (controller->global->session) {
                session_toggle_vmouse(controller->global->session);
            }
            return true;
        }
        case USER_OPEN_SOFT_KEYBOARD: {
            if (controller->soft_kbd) {
                return true;
            }
            hide_overlay_impl(controller);
            session_screen_keyboard_opened(controller->global->session);
            controller->soft_kbd = soft_keyboard_create(
                controller->detached_root,
                controller->global->session,
                soft_keyboard_close_cb,
                controller);
            lv_group_t *kbd_group = soft_keyboard_get_group(controller->soft_kbd);
            if (kbd_group) {
                app_input_set_group(&controller->global->ui.input, kbd_group);
            }
            app_set_mouse_grab(&controller->global->input, false);
            return true;
        }
        case USER_SIZE_CHANGED: {
            update_buttons_layout(controller);
            streaming_overlay_resized(controller);
            return false;
        }
        default: {
            break;
        }
    }
    return false;
}

static void on_view_created(lv_fragment_t *self, lv_obj_t *view) {
    streaming_controller_t *controller = (streaming_controller_t *) self;
    app_input_set_group(&controller->global->ui.input, controller->group);
    lv_obj_add_event_cb(controller->quit_btn, exit_streaming, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->suspend_btn, suspend_streaming, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->kbd_btn, open_keyboard, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->vmouse_btn, toggle_vmouse, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->shortcuts_btn, open_shortcuts, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->stats_btn, stats_card_clicked, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->log_btn, log_row_clicked, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->settings_btn, open_quick_settings, LV_EVENT_CLICKED, self);
    controller->shortcuts_group = lv_group_create();
    lv_group_set_wrap(controller->shortcuts_group, false);
    controller->quick_group = lv_group_create();
    lv_group_set_wrap(controller->quick_group, false);
    lv_obj_add_event_cb(controller->base.obj, overlay_clicked, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->overlay, overlay_key_cb, LV_EVENT_KEY, controller);
    lv_obj_add_event_cb(controller->base.obj, on_cancel_key, LV_EVENT_CANCEL, controller);

    lv_obj_t *notice = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(notice, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(notice, LV_ALIGN_TOP_MID, 0, LV_DPX(20));
    lv_obj_set_style_radius(notice, LV_DPX(5), 0);
    lv_obj_set_style_pad_hor(notice, LV_DPX(5), 0);
    lv_obj_set_style_pad_ver(notice, LV_DPX(3), 0);
    lv_obj_set_style_border_opa(notice, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(notice, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(notice, lv_color_black(), 0);
    lv_obj_t *notice_label = lv_label_create(notice);
    lv_obj_set_size(notice_label, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(notice_label, lv_theme_get_font_small(view), 0);
    lv_obj_add_flag(notice, LV_OBJ_FLAG_HIDDEN);

    controller->notice = notice;
    controller->notice_label = notice_label;

    stats_bind(controller);

    /* The log panel outlives the stream; its close button joins the menu's focus until then. */
    lv_obj_t *log_close = log_overlay_get_close_btn();
    if (log_close != NULL) {
        lv_group_add_obj(controller->group, log_close);
        lv_obj_add_event_cb(log_close, overlay_key_cb, LV_EVENT_KEY, controller);
        lv_obj_add_event_cb(log_close, on_cancel_key, LV_EVENT_CANCEL, controller);
    }
    log_overlay_set_changed_cb(log_changed, controller);
    log_changed(controller);

#if TARGET_WEBOS
    if (controller->global->settings.block_tv_app_keys) {
        /* Live surface property: keeps the gamepad View button from opening the Gaming Portal. */
        SDL_SetHint("SDL_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP", "false");
    }
#endif
    /* Capture system shortcuts during the stream. Keep the launcher's window input
     * behavior on webOS 6 so Bluetooth mouse and keyboard can share the stream. */
#if TARGET_WEBOS
    if (controller->global->os_info.version.major != 6) {
#else
    if (controller->global->settings.syskey_capture) {
#endif
        SDL_SetWindowGrab(controller->global->ui.window, SDL_TRUE);
        /* No keyboard grab on webOS. SDL's Wayland backend turns it into a
         * zwp_keyboard_shortcuts_inhibitor, and once the compositor honors it the TV no longer
         * acts on the remote's own keys (Settings, quick settings) for the whole stream. Home,
         * Back, Exit and the keyboard super key come through the access-policy hints in
         * app_init, and USB keyboards through the evdev grab in session_input. */
#if SDL_VERSION_ATLEAST(2, 0, 16) && !TARGET_WEBOS
        SDL_SetWindowKeyboardGrab(controller->global->ui.window, SDL_TRUE);
#endif
    }
#if TARGET_WEBOS
    /* AURORA_HIDE_OVERLAY=1 or /tmp/aurora_hide_overlay.enable: A/B video plane only.
     * Restart the stream after changing — mid-session toggle is not supported. */
    {
        bool hide_overlay = false;
        const char *hide = getenv("AURORA_HIDE_OVERLAY");
        if (hide != NULL && hide[0] == '1' && hide[1] == '\0') {
            hide_overlay = true;
        } else {
            FILE *fp = fopen("/tmp/aurora_hide_overlay.enable", "r");
            if (fp != NULL) {
                fclose(fp);
                hide_overlay = true;
            }
        }
        if (hide_overlay) {
            if (controller->hint) {
                lv_obj_add_flag(controller->hint, LV_OBJ_FLAG_HIDDEN);
            }
            if (controller->overlay) {
                lv_obj_add_flag(controller->overlay, LV_OBJ_FLAG_HIDDEN);
            }
            if (controller->stats) {
                lv_obj_add_flag(controller->stats, LV_OBJ_FLAG_HIDDEN);
            }
            lv_disp_set_bg_opa(NULL, LV_OPA_TRANSP);
            hide_overlay_impl(controller);
        }
    }
#endif
}

static void on_delete_obj(lv_fragment_t *self, lv_obj_t *view) {
    LV_UNUSED(view);
    streaming_controller_t *controller = (streaming_controller_t *) self;
    lv_async_call_cancel(stats_toggle_compact, controller);
    if (controller->settings_fragment != NULL) {
        /* Clear it first: settings_closed_cb sees NULL and leaves the dying stream UI alone. */
        lv_fragment_t *settings = controller->settings_fragment;
        controller->settings_fragment = NULL;
        lv_fragment_del(settings);
    }
    if (controller->notice) {
        lv_obj_del(controller->notice);
    }
    if (controller->stats->parent != controller->overlay) {
        lv_obj_del(controller->stats);
    }
    log_overlay_set_changed_cb(NULL, NULL);
    log_overlay_set_right_inset(0);
    lv_obj_t *log_close = log_overlay_get_close_btn();
    if (log_close != NULL) {
        lv_obj_remove_event_cb_with_user_data(log_close, overlay_key_cb, controller);
        lv_obj_remove_event_cb_with_user_data(log_close, on_cancel_key, controller);
        lv_group_remove_obj(log_close);
    }
    app_input_set_group(&controller->global->ui.input, NULL);
    lv_group_del(controller->group);
    lv_group_del(controller->shortcuts_group);
    controller->shortcuts_group = NULL;
    lv_group_del(controller->quick_group);
    controller->quick_group = NULL;

#if TARGET_WEBOS
    /* Hand the remote's Settings and "..." buttons back to the TV. */
    SDL_SetHint("SDL_WEBOS_ACCESS_POLICY_KEYACTION_LAUNCH_APP", "true");
    if (controller->global->os_info.version.major == 6) {
        return;
    }
#endif
    SDL_SetWindowGrab(controller->global->ui.window, SDL_FALSE);
#if SDL_VERSION_ATLEAST(2, 0, 16) && !TARGET_WEBOS
    SDL_SetWindowKeyboardGrab(controller->global->ui.window, SDL_FALSE);
#endif
}

static void on_obj_deleted(lv_fragment_t *self, lv_obj_t *view) {
    LV_UNUSED(view);
    streaming_controller_t *controller = (streaming_controller_t *) self;
    lv_obj_del(controller->detached_root);
}

static void exit_streaming(lv_event_t *event) {
    streaming_controller_t *self = lv_event_get_user_data(event);
    session_interrupt(self->global->session, true, STREAMING_INTERRUPT_USER);
}

static void suspend_streaming(lv_event_t *event) {
    streaming_controller_t *self = lv_event_get_user_data(event);
    session_interrupt(self->global->session, false, STREAMING_INTERRUPT_USER);
}

static void soft_keyboard_close_cb(void *userdata) {
    streaming_controller_t *controller = userdata;
    if (!controller || !controller->soft_kbd) {
        return;
    }
    lv_obj_t *kbd_obj = controller->soft_kbd;
    controller->soft_kbd = NULL;
    app_input_set_group(&controller->global->ui.input, controller->group);
    app_set_mouse_grab(&controller->global->input, true);
    if (controller->global->session) {
        session_screen_keyboard_closed(controller->global->session);
    }
    lv_obj_del(kbd_obj);
}

static void open_keyboard(lv_event_t *event) {
    streaming_controller_t *controller = lv_event_get_user_data(event);
    hide_overlay(event);
    if (controller->soft_kbd) {
        return; /* Already showing */
    }
    session_screen_keyboard_opened(controller->global->session);
    controller->soft_kbd = soft_keyboard_create(
        lv_layer_top(),
        controller->global->session,
        soft_keyboard_close_cb,
        controller);
    lv_group_t *kbd_group = soft_keyboard_get_group(controller->soft_kbd);
    if (kbd_group) {
        app_input_set_group(&controller->global->ui.input, kbd_group);
    }
    /* Mostrar cursor e liberar mouse para Magic Remote / ponteiro funcionarem */
    app_set_mouse_grab(&controller->global->input, false);
}

static void toggle_vmouse(lv_event_t *event) {
    streaming_controller_t *controller = lv_event_get_user_data(event);
    hide_overlay(event);
    app_t *app = controller->global;
    session_toggle_vmouse(app->session);
}

static void stream_fragment_del_timer_cb(lv_timer_t *timer) {
    lv_fragment_t *fragment = timer->user_data;
    lv_timer_del(timer);
    lv_fragment_del(fragment);
}

bool show_overlay(streaming_controller_t *controller) {
    if (overlay_showing) {
        return false;
    }
    overlay_showing = true;
    lv_obj_clear_flag(controller->base.obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(controller->page_shortcuts, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(controller->page_quick, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(controller->dock, LV_OBJ_FLAG_HIDDEN);
    app_input_set_group(&controller->global->ui.input, controller->group);
    if (overlay_pinned) {
        lv_obj_add_state(controller->stats_btn, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(controller->stats_btn, LV_STATE_CHECKED);
    }

    /* The game keeps its full size under the dock; only the mouse is handed to the menu. */
    overlay_release_mouse(controller);
    log_overlay_set_right_inset(streaming_dock_width());
    streaming_stats_fit(controller);
    streaming_refresh_stats();

    app_stop_text_input(&controller->global->ui.input);

    update_buttons_layout(controller);

    return true;
}

static void overlay_release_mouse(streaming_controller_t *controller) {
    app_set_mouse_grab(&controller->global->input, false);
    if (controller->global->session != NULL) {
        session_set_mouse_grab(controller->global->session, false);
    }
}

/* B/Back: close keyboard if shown, leave the shortcuts page, else return to the game */
static void on_cancel_key(lv_event_t *event) {
    streaming_controller_t *controller = lv_event_get_user_data(event);
    if (streaming_soft_keyboard_shown()) {
        soft_keyboard_close_cb(controller);
    } else if (shortcuts_page_shown(controller)) {
        shortcuts_page_close(controller);
    } else if (quick_page_shown(controller)) {
        quick_page_close(controller);
    } else {
        hide_overlay(event);
    }
}

static void hide_overlay_impl(streaming_controller_t *controller) {
    app_input_set_button_points(&controller->global->ui.input, NULL);
    lv_obj_add_flag(controller->base.obj, LV_OBJ_FLAG_HIDDEN);
    if (shortcuts_page_shown(controller)) {
        lv_obj_add_flag(controller->page_shortcuts, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
        app_input_set_group(&controller->global->ui.input, controller->group);
    }
    if (quick_page_shown(controller)) {
        quick_page_hide(controller);
    }
    /* A pinned panel stays up while playing; don't leave the focus outline on it. */
    if (stats_btn_focused(controller) ||
        lv_group_get_focused(controller->group) == log_overlay_get_close_btn()) {
        lv_group_focus_obj(controller->kbd_btn);
    }
    log_overlay_set_right_inset(0);
    if (!overlay_showing) {
        return;
    }
    overlay_showing = false;
    /* Pinned stats go back to the edge the dock was on. */
    streaming_stats_fit(controller);
    app_set_mouse_grab(&controller->global->input, true);
    session_set_mouse_grab(controller->global->session, true);
}

static void hide_overlay(lv_event_t *event) {
    hide_overlay_impl((streaming_controller_t *) lv_event_get_user_data(event));
}

/* A click on the game around the dock returns to it; clicks inside the dock bubble up here too. */
static void overlay_clicked(lv_event_t *event) {
    if (lv_event_get_target(event) != lv_event_get_current_target(event)) {
        return;
    }
    hide_overlay(event);
}

static void overlay_key_cb(lv_event_t *e) {
    streaming_controller_t *controller = lv_event_get_user_data(e);
    if (shortcuts_page_shown(controller) || quick_page_shown(controller)) {
        /* Those pages' rows handle their own keys. */
        return;
    }
    uint32_t key = lv_event_get_key(e);
    switch (key) {
        case UI_KEY_Y:
            lv_event_send(controller->kbd_btn, LV_EVENT_CLICKED, NULL);
            break;
        case UI_KEY_X:
            lv_event_send(controller->vmouse_btn, LV_EVENT_CLICKED, NULL);
            break;
        case UI_KEY_LB:
            lv_event_send(controller->shortcuts_btn, LV_EVENT_CLICKED, NULL);
            break;
        case UI_KEY_RB:
            lv_event_send(controller->stats_btn, LV_EVENT_CLICKED, NULL);
            break;
        case LV_KEY_LEFT:
        case LV_KEY_RIGHT:
        case LV_KEY_UP:
        case LV_KEY_DOWN:
            dock_navigate(controller, key);
            break;
        default:
            break;
    }
}

/* The dock is a small grid: two cards per row, then Log, Settings, and Disconnect / Quit game.
 * The stats panel's two buttons sit "above" it, as they did over the old action bar, and the
 * log's close button "below" it. */
static void dock_navigate(streaming_controller_t *controller, uint32_t key) {
    lv_obj_t *rows[7][2] = {
            {controller->stats_compact_btn, controller->stats_pin},
            {controller->kbd_btn,           controller->vmouse_btn},
            {controller->shortcuts_btn,     controller->stats_btn},
            {controller->log_btn,      NULL},
            {controller->settings_btn, NULL},
            {controller->suspend_btn,       controller->quit_btn},
            {log_overlay_get_close_btn(), NULL},
    };
    const int row_count = log_overlay_is_enabled() && rows[6][0] != NULL ? 7 : 6;
    lv_obj_t *focused = lv_group_get_focused(controller->group);
    int row = 1, col = 0;
    for (int r = 0; r < 7; r++) {
        for (int c = 0; c < 2; c++) {
            if (rows[r][c] != NULL && rows[r][c] == focused) {
                row = r;
                col = c;
            }
        }
    }
    switch (key) {
        case LV_KEY_LEFT:
            col = 0;
            break;
        case LV_KEY_RIGHT:
            if (rows[row][1] != NULL) {
                col = 1;
            }
            break;
        case LV_KEY_UP:
            if (row > 0) {
                row--;
            }
            break;
        case LV_KEY_DOWN:
            if (row < row_count - 1) {
                row++;
            }
            break;
        default:
            return;
    }
    /* No stats buttons while the panel is hidden (they would take focus off screen). */
    if (row == 0 && (controller->stats == NULL || lv_obj_has_flag(controller->stats, LV_OBJ_FLAG_HIDDEN) ||
                     (controller->stats_buttons != NULL &&
                      lv_obj_has_flag(controller->stats_buttons, LV_OBJ_FLAG_HIDDEN)))) {
        row = 1;
    }
    lv_obj_t *target = rows[row][col] != NULL ? rows[row][col] : rows[row][0];
    if (target != NULL && target != focused) {
        lv_group_focus_obj(target);
        lv_obj_add_state(target, LV_STATE_FOCUS_KEY);
    }
}

static void open_shortcuts(lv_event_t *event) {
    shortcuts_page_show(lv_event_get_user_data(event));
}

static void stats_card_clicked(lv_event_t *event) {
    streaming_controller_t *controller = lv_event_get_user_data(event);
    streaming_set_stats_pinned(controller, !overlay_pinned);
}

static void log_row_clicked(lv_event_t *event) {
    (void) event;
    log_overlay_set_enabled(!log_overlay_is_enabled());
}

/* Shown, frozen or closed, from the menu, the yellow key, the settings or its own button. */
static void log_changed(void *userdata) {
    streaming_controller_t *controller = userdata;
    if (log_overlay_is_enabled()) {
        lv_obj_add_state(controller->log_btn, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(controller->log_btn, LV_STATE_CHECKED);
        if (lv_group_get_focused(controller->group) == log_overlay_get_close_btn()) {
            /* Not left on a button that is gone. */
            lv_group_focus_obj(controller->log_btn);
            lv_obj_add_state(controller->log_btn, LV_STATE_FOCUS_KEY);
        }
    }
    if (quick_page_shown(controller)) {
        quick_refresh(controller);
    }
}

/* Settings open as a card over the running game; the stream menu keeps blocking game input
 * (overlay_showing stays true) until the card closes and the dock comes back. */
static void open_settings_impl(streaming_controller_t *controller) {
    if (controller->settings_fragment != NULL) {
        return;
    }
    settings_open_args_t args = {
            .app = controller->global,
            .launcher = NULL,
            .overlay = true,
            .closed_cb = settings_closed_cb,
            .closed_userdata = controller,
    };
    lv_obj_add_flag(controller->dock, LV_OBJ_FLAG_HIDDEN);
    app_input_set_button_points(&controller->global->ui.input, NULL);
    lv_fragment_t *fragment = lv_fragment_create(&settings_controller_cls, &args);
    controller->settings_fragment = fragment;
    lv_fragment_create_obj(fragment, lv_layer_top());
}

static void settings_closed_cb(void *userdata) {
    streaming_controller_t *controller = userdata;
    if (controller->settings_fragment == NULL) {
        return;
    }
    controller->settings_fragment = NULL;
    lv_obj_clear_flag(controller->dock, LV_OBJ_FLAG_HIDDEN);
    app_input_set_group(&controller->global->ui.input, controller->group);
    lv_group_focus_obj(controller->settings_btn);
    lv_obj_add_state(controller->settings_btn, LV_STATE_FOCUS_KEY);
    update_buttons_layout(controller);
}

/* ---- Quick settings page ----------------------------------------------- */
/* ProsperoLight's in-game settings: what is worth changing mid-game, one row each. A or
 * Right changes a row, Left steps back, B returns to the menu. "All settings" opens the full
 * card. Changes are saved to aurora.ini when the page closes. */

typedef enum {
    QUICK_STATS,
    QUICK_STATS_STYLE,
    QUICK_STATS_POSITION,
    QUICK_STATS_AT_START,
    QUICK_LOGS,
    QUICK_MOUSE,
    QUICK_KEYBOARD_LAYOUT,
#if TARGET_WEBOS
    QUICK_PICTURE_METHOD,
    QUICK_PICTURE_BRIGHTNESS,
    QUICK_PICTURE_CONTRAST,
    QUICK_PICTURE_SATURATION,
    QUICK_PICTURE_TEMPERATURE,
    QUICK_PICTURE_RESET,
#endif
    QUICK_ALL_SETTINGS,
    QUICK_COUNT,
} quick_item_t;

typedef struct {
    streaming_controller_t *controller;
    quick_item_t item;
} quick_row_t;

/* Translated once per process: locstr allocates on webOS. */
static const char *quick_text(const char **cache, const char *msgid) {
    if (*cache == NULL) {
        *cache = locstr(msgid);
    }
    return *cache;
}

#define QUICK_TEXT(id) ({ static const char *cache_ = NULL; quick_text(&cache_, id); })

static const char *stats_position_text(int pos) {
    switch (pos) {
        case STATS_POS_TOP_CENTER:
            return QUICK_TEXT(translatable("Top"));
        case STATS_POS_TOP_RIGHT:
            return QUICK_TEXT(translatable("Top right"));
        case STATS_POS_BOTTOM_LEFT:
            return QUICK_TEXT(translatable("Bottom left"));
        case STATS_POS_BOTTOM_CENTER:
            return QUICK_TEXT(translatable("Bottom"));
        case STATS_POS_BOTTOM_RIGHT:
            return QUICK_TEXT(translatable("Bottom right"));
        default:
            return QUICK_TEXT(translatable("Top left"));
    }
}

static const char *quick_on_off(bool on) {
    return on ? QUICK_TEXT(translatable("On")) : QUICK_TEXT(translatable("Off"));
}

static const char *quick_title(quick_item_t item) {
    switch (item) {
        case QUICK_STATS:
            return QUICK_TEXT(translatable("Performance statistics"));
        case QUICK_STATS_STYLE:
            return QUICK_TEXT(translatable("Statistics style"));
        case QUICK_STATS_POSITION:
            return QUICK_TEXT(translatable("Statistics position"));
        case QUICK_STATS_AT_START:
            return QUICK_TEXT(translatable("Show statistics at start"));
        case QUICK_MOUSE:
            return QUICK_TEXT(translatable("Mouse mode (the controller moves the pointer)"));
        case QUICK_KEYBOARD_LAYOUT:
            return QUICK_TEXT(translatable("Keyboard layout (match the PC's)"));
        case QUICK_LOGS:
            return QUICK_TEXT(translatable("On-screen log"));
#if TARGET_WEBOS
        case QUICK_PICTURE_METHOD:
            return QUICK_TEXT(translatable("Picture calibration method"));
        case QUICK_PICTURE_BRIGHTNESS:
            return QUICK_TEXT(translatable("Brightness"));
        case QUICK_PICTURE_CONTRAST:
            return QUICK_TEXT(translatable("Contrast"));
        case QUICK_PICTURE_SATURATION:
            return QUICK_TEXT(translatable("Saturation"));
        case QUICK_PICTURE_TEMPERATURE:
            return QUICK_TEXT(translatable("Color temperature"));
        case QUICK_PICTURE_RESET:
            return QUICK_TEXT(translatable("Reset picture"));
#endif
        case QUICK_ALL_SETTINGS:
            return QUICK_TEXT(translatable("All settings"));
        default:
            return "";
    }
}

static void quick_value(streaming_controller_t *controller, quick_item_t item, char *out, size_t len) {
    out[0] = '\0';
    switch (item) {
        case QUICK_STATS:
            snprintf(out, len, "%s", quick_on_off(overlay_pinned));
            break;
        case QUICK_STATS_STYLE:
            snprintf(out, len, "<  %s  >",
                     app_configuration->stats_style == STATS_STYLE_MICRO ? QUICK_TEXT(translatable("Micro"))
                     : app_configuration->stats_style == STATS_STYLE_COMPACT ? QUICK_TEXT(translatable("Compact"))
                     : QUICK_TEXT(translatable("Detailed")));
            break;
        case QUICK_STATS_POSITION:
            snprintf(out, len, "<  %s  >", stats_position_text(app_configuration->stats_position));
            break;
        case QUICK_STATS_AT_START:
            snprintf(out, len, "%s", quick_on_off(app_configuration->show_stats_on_start));
            break;
        case QUICK_MOUSE:
            snprintf(out, len, "%s", quick_on_off(session_is_vmouse_active(controller->global->session)));
            break;
        case QUICK_KEYBOARD_LAYOUT:
            snprintf(out, len, "<  %s  >", app_configuration->keyboard_layout == KEYBOARD_LAYOUT_ABNT2
                                           ? QUICK_TEXT(translatable("Portuguese (Brazil, ABNT2)")) : QUICK_TEXT(translatable("English (US)")));
            break;
        case QUICK_LOGS:
            snprintf(out, len, "%s", quick_on_off(app_configuration->show_logs));
            break;
#if TARGET_WEBOS
        case QUICK_PICTURE_BRIGHTNESS:
        case QUICK_PICTURE_CONTRAST:
        case QUICK_PICTURE_SATURATION:
        case QUICK_PICTURE_TEMPERATURE: {
            int value = item == QUICK_PICTURE_BRIGHTNESS ? app_configuration->picture_brightness
                        : item == QUICK_PICTURE_CONTRAST ? app_configuration->picture_contrast
                        : item == QUICK_PICTURE_SATURATION ? app_configuration->picture_saturation
                                                           : app_configuration->picture_temperature;
            if (item == QUICK_PICTURE_TEMPERATURE && value != 0) {
                snprintf(out, len, "<  %s %d  >", value > 0 ? QUICK_TEXT(translatable("Warmer")) : QUICK_TEXT(translatable("Cooler")),
                         value > 0 ? value : -value);
            } else {
                snprintf(out, len, "<  %+d  >", value);
            }
            break;
        }
        case QUICK_PICTURE_RESET:
            snprintf(out, len, "%s", QUICK_TEXT(translatable("Back to the TV's own picture")));
            break;
        case QUICK_PICTURE_METHOD: {
            const char *method = app_configuration->picture_method == PICTURE_METHOD_TV
                                 ? QUICK_TEXT(translatable("TV picture settings"))
                                 : app_configuration->picture_method == PICTURE_METHOD_FILM
                                   ? QUICK_TEXT(translatable("Film over the video"))
                                   : QUICK_TEXT(translatable("Automatic"));
            snprintf(out, len, "<  %s  >", method);
            break;
        }
#endif
        default:
            break;
    }
}

static void quick_refresh(streaming_controller_t *controller) {
    char value[96];
    uint32_t count = lv_obj_get_child_cnt(controller->quick_list);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *row = lv_obj_get_child(controller->quick_list, (int32_t) i);
        quick_row_t *data = lv_obj_get_user_data(row);
        if (data == NULL || lv_obj_get_child_cnt(row) < 2) {
            continue;
        }
        quick_value(controller, data->item, value, sizeof(value));
        lv_label_set_text(lv_obj_get_child(row, 1), value);
    }
}

#if TARGET_WEBOS
static void quick_step_picture(int *value, int direction, int limit, int step) {
    int next = *value + (direction ? direction : 1) * step;
    *value = next < -limit ? -limit : next > limit ? limit : next;
}
#endif

/* direction: -1 Left, +1 Right, 0 A. */
static void quick_change(streaming_controller_t *controller, quick_item_t item, int direction) {
    switch (item) {
        case QUICK_STATS:
            streaming_set_stats_pinned(controller, !overlay_pinned);
            break;
        case QUICK_STATS_STYLE:
            /* Rebuilds the stats panel; deferred like the panel's own button. */
            stats_style_step = direction < 0 ? -1 : 1;
            lv_async_call(stats_toggle_compact, controller);
            controller->quick_dirty = true;
            return; /* refreshed by stats_toggle_compact */
        case QUICK_STATS_POSITION: {
            int step = direction ? direction : 1;
            app_configuration->stats_position =
                    ((app_configuration->stats_position + step) % STATS_POS_COUNT + STATS_POS_COUNT) %
                    STATS_POS_COUNT;
            streaming_stats_fit(controller);
            controller->quick_dirty = true;
            break;
        }
        case QUICK_STATS_AT_START:
            app_configuration->show_stats_on_start = !app_configuration->show_stats_on_start;
            controller->quick_dirty = true;
            break;
        case QUICK_MOUSE:
            if (controller->global->session != NULL) {
                session_toggle_vmouse(controller->global->session);
            }
            break;
        case QUICK_KEYBOARD_LAYOUT: {
            int step = direction ? direction : 1;
            app_configuration->keyboard_layout =
                    ((app_configuration->keyboard_layout + step) % KEYBOARD_LAYOUT_COUNT + KEYBOARD_LAYOUT_COUNT) %
                    KEYBOARD_LAYOUT_COUNT;
            controller->quick_dirty = true;
            break;
        }
        case QUICK_LOGS:
            app_configuration->show_logs = !app_configuration->show_logs;
            log_overlay_set_enabled(app_configuration->show_logs);
            controller->quick_dirty = true;
            break;
#if TARGET_WEBOS
        case QUICK_PICTURE_BRIGHTNESS:
        case QUICK_PICTURE_CONTRAST:
        case QUICK_PICTURE_SATURATION:
        case QUICK_PICTURE_TEMPERATURE:
            if (direction == 0) {
                return;
            }
            if (item == QUICK_PICTURE_BRIGHTNESS) {
                quick_step_picture(&app_configuration->picture_brightness, direction, PICTURE_BRIGHTNESS_LIMIT, 5);
            } else if (item == QUICK_PICTURE_CONTRAST) {
                quick_step_picture(&app_configuration->picture_contrast, direction, PICTURE_CONTRAST_LIMIT, 5);
            } else if (item == QUICK_PICTURE_SATURATION) {
                quick_step_picture(&app_configuration->picture_saturation, direction, PICTURE_SATURATION_LIMIT, 10);
            } else {
                quick_step_picture(&app_configuration->picture_temperature, direction, PICTURE_TEMPERATURE_LIMIT, 5);
            }
            webos_picture_calibration_update();
            picture_film_refresh(controller->picture_film);
            picture_pattern_refresh(controller->picture_pattern);
            controller->quick_dirty = true;
            break;
        case QUICK_PICTURE_METHOD: {
            int step = direction ? direction : 1;
            app_configuration->picture_method =
                    ((app_configuration->picture_method + step) % PICTURE_METHOD_COUNT + PICTURE_METHOD_COUNT) %
                    PICTURE_METHOD_COUNT;
            webos_picture_calibration_update();
            picture_film_refresh(controller->picture_film);
            picture_pattern_refresh(controller->picture_pattern);
            controller->quick_dirty = true;
            break;
        }
        case QUICK_PICTURE_RESET:
            if (direction != 0) {
                return;
            }
            app_configuration->picture_brightness = 0;
            app_configuration->picture_contrast = 0;
            app_configuration->picture_saturation = 0;
            app_configuration->picture_temperature = 0;
            webos_picture_calibration_update();
            picture_film_refresh(controller->picture_film);
            picture_pattern_refresh(controller->picture_pattern);
            controller->quick_dirty = true;
            break;
#endif
        case QUICK_ALL_SETTINGS:
            if (direction == 0) {
                quick_page_hide(controller);
                lv_obj_clear_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
                open_settings_impl(controller);
            }
            return;
        default:
            return;
    }
    quick_refresh(controller);
}

static void quick_row_clicked(lv_event_t *e) {
    quick_row_t *row = lv_event_get_user_data(e);
    quick_change(row->controller, row->item, 0);
}

static void quick_row_key(lv_event_t *e) {
    quick_row_t *row = lv_event_get_user_data(e);
    streaming_controller_t *controller = row->controller;
    lv_group_t *group = controller->quick_group;
    switch (lv_event_get_key(e)) {
        case LV_KEY_UP:
            lv_group_focus_prev(group);
            break;
        case LV_KEY_DOWN:
            lv_group_focus_next(group);
            break;
        case LV_KEY_LEFT:
            quick_change(controller, row->item, -1);
            return;
        case LV_KEY_RIGHT:
            quick_change(controller, row->item, 1);
            return;
        default:
            return;
    }
    lv_obj_t *focused = lv_group_get_focused(group);
    if (focused != NULL) {
        lv_obj_add_state(focused, LV_STATE_FOCUS_KEY);
        lv_obj_scroll_to_view(focused, LV_ANIM_ON);
    }
}

static void quick_row_focused(lv_event_t *e) {
    quick_row_t *row = lv_event_get_user_data(e);
#if TARGET_WEBOS
    bool picture = row->item >= QUICK_PICTURE_METHOD && row->item <= QUICK_PICTURE_RESET;
#else
    bool picture = false;
#endif
    picture_pattern_show(row->controller->picture_pattern, picture);
}

static void quick_row_cancel(lv_event_t *e) {
    quick_row_t *row = lv_event_get_user_data(e);
    quick_page_close(row->controller);
}

static void quick_row_delete_cb(lv_event_t *e) {
    lv_mem_free(lv_event_get_user_data(e));
}

static void quick_rebuild(streaming_controller_t *controller, int focus_index) {
    lv_obj_t *list = controller->quick_list;
    lv_obj_clean(list);
    char value[96];
    for (int i = 0; i < QUICK_COUNT; i++) {
        quick_item_t item = (quick_item_t) i;
        quick_value(controller, item, value, sizeof(value));
        lv_obj_t *btn = streaming_shortcut_item(list, quick_title(item), value[0] ? value : NULL, false);
        quick_row_t *row = lv_mem_alloc(sizeof(quick_row_t));
        row->controller = controller;
        row->item = item;
        lv_obj_set_user_data(btn, row);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_group_add_obj(controller->quick_group, btn);
        lv_obj_add_event_cb(btn, quick_row_clicked, LV_EVENT_CLICKED, row);
        lv_obj_add_event_cb(btn, quick_row_key, LV_EVENT_KEY, row);
        lv_obj_add_event_cb(btn, quick_row_cancel, LV_EVENT_CANCEL, row);
        lv_obj_add_event_cb(btn, quick_row_focused, LV_EVENT_FOCUSED, row);
        lv_obj_add_event_cb(btn, quick_row_delete_cb, LV_EVENT_DELETE, row);
    }
    if (focus_index < 0 || focus_index >= QUICK_COUNT) {
        focus_index = 0;
    }
    lv_obj_t *target = lv_obj_get_child(list, focus_index);
    lv_group_focus_obj(target);
    lv_obj_add_state(target, LV_STATE_FOCUS_KEY);
    lv_obj_update_layout(list);
    lv_obj_scroll_to_view(target, LV_ANIM_OFF);
}

static bool quick_page_shown(streaming_controller_t *controller) {
    return controller->page_quick != NULL && !lv_obj_has_flag(controller->page_quick, LV_OBJ_FLAG_HIDDEN);
}

static void quick_page_show(streaming_controller_t *controller) {
    lv_obj_add_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(controller->page_quick, LV_OBJ_FLAG_HIDDEN);
    app_input_set_button_points(&controller->global->ui.input, NULL);
    app_input_set_group(&controller->global->ui.input, controller->quick_group);
    controller->quick_dirty = false;
    quick_rebuild(controller, 0);
}

/* Leaves the page without coming back to the menu (the game resumes, or the full card opens). */
static void quick_page_hide(streaming_controller_t *controller) {
    lv_obj_add_flag(controller->page_quick, LV_OBJ_FLAG_HIDDEN);
    picture_pattern_show(controller->picture_pattern, false);
    lv_obj_clean(controller->quick_list);
    app_input_set_group(&controller->global->ui.input, controller->group);
    if (controller->quick_dirty) {
        controller->quick_dirty = false;
        settings_save(app_configuration);
    }
}

static void quick_page_close(streaming_controller_t *controller) {
    quick_page_hide(controller);
    lv_obj_clear_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
    lv_group_focus_obj(controller->settings_btn);
    lv_obj_add_state(controller->settings_btn, LV_STATE_FOCUS_KEY);
    update_buttons_layout(controller);
}

static void open_quick_settings(lv_event_t *event) {
    quick_page_show(lv_event_get_user_data(event));
}

/* ---- Shortcuts page ---------------------------------------------------- */

typedef struct {
    streaming_controller_t *controller;
    int custom_index;   /* -1 for a built-in */
    int builtin_index;  /* -1 for a custom one */
} shortcut_row_t;

static void shortcut_row_delete_cb(lv_event_t *e) {
    lv_mem_free(lv_event_get_user_data(e));
}

static bool shortcuts_page_shown(streaming_controller_t *controller) {
    return controller->page_shortcuts != NULL && !lv_obj_has_flag(controller->page_shortcuts, LV_OBJ_FLAG_HIDDEN);
}

static void shortcuts_page_show(streaming_controller_t *controller) {
    lv_obj_add_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(controller->page_shortcuts, LV_OBJ_FLAG_HIDDEN);
    app_input_set_button_points(&controller->global->ui.input, NULL);
    app_input_set_group(&controller->global->ui.input, controller->shortcuts_group);
    shortcuts_rebuild(controller, 0);
}

static void shortcuts_page_close(streaming_controller_t *controller) {
    lv_obj_add_flag(controller->page_shortcuts, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(controller->page_main, LV_OBJ_FLAG_HIDDEN);
    app_input_set_group(&controller->global->ui.input, controller->group);
    lv_group_focus_obj(controller->shortcuts_btn);
    lv_obj_add_state(controller->shortcuts_btn, LV_STATE_FOCUS_KEY);
    update_buttons_layout(controller);
}

static void shortcut_send(streaming_controller_t *controller, const shortcut_t *shortcut) {
    app_t *app = controller->global;
    if (app->session == NULL) {
        return;
    }
    /* Back in the game first, so the host receives the keys with the stream focused. */
    hide_overlay_impl(controller);
    keyboard_input_send_shortcut(session_get_input(app->session), shortcut->keys, shortcut->key_count);
}

static void shortcut_delete_confirm_cb(lv_event_t *e) {
    lv_obj_t *msgbox = lv_event_get_current_target(e);
    shortcut_row_t *row = lv_event_get_user_data(e);
    streaming_controller_t *controller = row->controller;
    int index = row->custom_index;
    bool remove = lv_msgbox_get_active_btn(msgbox) == 1;
    lv_msgbox_close_async(msgbox);
    app_input_set_group(&controller->global->ui.input, controller->shortcuts_group);
    if (!remove || index < 0 || index >= app_configuration->custom_shortcuts_count) {
        return;
    }
    shortcut_t *list = app_configuration->custom_shortcuts;
    int count = app_configuration->custom_shortcuts_count;
    memmove(&list[index], &list[index + 1], sizeof(shortcut_t) * (size_t) (count - index - 1));
    app_configuration->custom_shortcuts_count = count - 1;
    settings_save(app_configuration);
    size_t builtin_count = 0;
    shortcut_builtins(&builtin_count);
    shortcuts_rebuild(controller, (int) builtin_count + index);
}

static void shortcut_ask_delete(streaming_controller_t *controller, int custom_index) {
    static const char *btn_txts[] = {translatable("Cancel"), translatable("Delete"), ""};
    char message[160];
    snprintf(message, sizeof(message), locstr("Delete the shortcut \"%s\"?"),
             app_configuration->custom_shortcuts[custom_index].name);
    lv_obj_t *msgbox = lv_msgbox_create_i18n(NULL, NULL, message, btn_txts, false);
    lv_obj_center(msgbox);
    shortcut_row_t *ctx = lv_mem_alloc(sizeof(shortcut_row_t));
    ctx->controller = controller;
    ctx->custom_index = custom_index;
    ctx->builtin_index = -1;
    lv_obj_add_event_cb(msgbox, shortcut_delete_confirm_cb, LV_EVENT_VALUE_CHANGED, ctx);
    lv_obj_add_event_cb(msgbox, shortcut_row_delete_cb, LV_EVENT_DELETE, ctx);
}

static void shortcut_editor_done(void *userdata, bool saved) {
    streaming_controller_t *controller = userdata;
    if (current_controller != controller) {
        return;
    }
    app_input_set_group(&controller->global->ui.input, controller->shortcuts_group);
    if (saved) {
        size_t builtin_count = 0;
        shortcut_builtins(&builtin_count);
        shortcuts_rebuild(controller, (int) builtin_count + app_configuration->custom_shortcuts_count - 1);
    }
}

static void shortcut_row_clicked(lv_event_t *e) {
    shortcut_row_t *row = lv_event_get_user_data(e);
    streaming_controller_t *controller = row->controller;
    if (row->builtin_index >= 0) {
        size_t count = 0;
        const shortcut_t *builtins = shortcut_builtins(&count);
        shortcut_send(controller, &builtins[row->builtin_index]);
    } else if (row->custom_index >= 0) {
        shortcut_send(controller, &app_configuration->custom_shortcuts[row->custom_index]);
    } else {
        shortcut_editor_open(shortcut_editor_done, controller);
    }
}

static void shortcut_row_key(lv_event_t *e) {
    shortcut_row_t *row = lv_event_get_user_data(e);
    streaming_controller_t *controller = row->controller;
    lv_group_t *group = controller->shortcuts_group;
    switch (lv_event_get_key(e)) {
        case LV_KEY_UP:
            lv_group_focus_prev(group);
            break;
        case LV_KEY_DOWN:
            lv_group_focus_next(group);
            break;
        case UI_KEY_Y:
            if (row->custom_index >= 0) {
                shortcut_ask_delete(controller, row->custom_index);
            }
            break;
        case UI_KEY_LB:
            /* Same button that opened the page closes it. */
            shortcuts_page_close(controller);
            return;
        default:
            return;
    }
    lv_obj_t *focused = lv_group_get_focused(group);
    if (focused != NULL) {
        lv_obj_add_state(focused, LV_STATE_FOCUS_KEY);
        lv_obj_scroll_to_view(focused, LV_ANIM_ON);
    }
}

static void shortcut_row_cancel(lv_event_t *e) {
    shortcut_row_t *row = lv_event_get_user_data(e);
    shortcuts_page_close(row->controller);
}

static void shortcut_row_bind(lv_obj_t *btn, streaming_controller_t *controller, int builtin_index,
                              int custom_index) {
    shortcut_row_t *row = lv_mem_alloc(sizeof(shortcut_row_t));
    row->controller = controller;
    row->builtin_index = builtin_index;
    row->custom_index = custom_index;
    /* Keys stay on the row: the page has its own group, outside the dock's navigation. */
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_group_add_obj(controller->shortcuts_group, btn);
    lv_obj_add_event_cb(btn, shortcut_row_clicked, LV_EVENT_CLICKED, row);
    lv_obj_add_event_cb(btn, shortcut_row_key, LV_EVENT_KEY, row);
    lv_obj_add_event_cb(btn, shortcut_row_cancel, LV_EVENT_CANCEL, row);
    lv_obj_add_event_cb(btn, shortcut_row_delete_cb, LV_EVENT_DELETE, row);
}

/* Rebuilt on every visit and after each change; translating the few names here is cheap and
 * happens only on a button press, never per frame. */
static void shortcuts_rebuild(streaming_controller_t *controller, int focus_index) {
    lv_obj_t *list = controller->shortcuts_list;
    lv_obj_clean(list);
    char chord[96];

    size_t builtin_count = 0;
    const shortcut_t *builtins = shortcut_builtins(&builtin_count);
    for (size_t i = 0; i < builtin_count; i++) {
        shortcut_chord_text(&builtins[i], chord, sizeof(chord));
        lv_obj_t *btn = streaming_shortcut_item(list, locstr(builtins[i].name), chord, false);
        shortcut_row_bind(btn, controller, (int) i, -1);
    }
    for (int i = 0; i < app_configuration->custom_shortcuts_count; i++) {
        const shortcut_t *custom = &app_configuration->custom_shortcuts[i];
        shortcut_chord_text(custom, chord, sizeof(chord));
        lv_obj_t *btn = streaming_shortcut_item(list, custom->name, chord, true);
        shortcut_row_bind(btn, controller, -1, i);
    }
    if (app_configuration->custom_shortcuts_count < SHORTCUTS_CUSTOM_MAX) {
        lv_obj_t *btn = streaming_shortcut_item(list, locstr("Add shortcut"), NULL, false);
        lv_obj_t *icon = lv_label_create(btn);
        lv_obj_set_style_text_font(icon, lv_theme_moonlight_get_iconfont_small(btn), 0);
        lv_label_set_text_static(icon, MAT_SYMBOL_ADD);
        lv_obj_move_to_index(icon, 0);
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_gap(btn, LV_DPX(8), 0);
        lv_obj_set_width(lv_obj_get_child(btn, 1), LV_SIZE_CONTENT);
        shortcut_row_bind(btn, controller, -1, -1);
    }

    uint32_t count = lv_obj_get_child_cnt(list);
    if (count == 0) {
        return;
    }
    if (focus_index < 0) {
        focus_index = 0;
    } else if ((uint32_t) focus_index >= count) {
        focus_index = (int) count - 1;
    }
    lv_obj_t *target = lv_obj_get_child(list, focus_index);
    lv_group_focus_obj(target);
    lv_obj_add_state(target, LV_STATE_FOCUS_KEY);
    lv_obj_update_layout(list);
    lv_obj_scroll_to_view(target, LV_ANIM_OFF);
}

static bool stats_btn_focused(streaming_controller_t *controller) {
    lv_obj_t *focused = lv_group_get_focused(controller->group);
    return focused != NULL && (focused == controller->stats_pin || focused == controller->stats_compact_btn);
}

static void update_buttons_layout(streaming_controller_t *controller) {
    lv_area_t coords;
    lv_obj_get_coords(controller->quit_btn, &coords);
    lv_area_center(&coords, &controller->button_points[1]);
    lv_obj_get_coords(controller->suspend_btn, &coords);
    lv_area_center(&coords, &controller->button_points[3]);
    /* Remote colour keys: red quits, green toggles the mouse, yellow disconnects, blue types. */
    lv_obj_update_layout(controller->dock);
    lv_obj_get_coords(controller->vmouse_btn, &coords);
    lv_area_center(&coords, &controller->button_points[2]);
    lv_obj_get_coords(controller->kbd_btn, &coords);
    lv_area_center(&coords, &controller->button_points[4]);
    app_input_set_button_points(&controller->global->ui.input, controller->button_points);
}

void streaming_toggle_stats_pin(void) {
    if (!current_controller) {
        return;
    }
    streaming_set_stats_pinned(current_controller, !overlay_pinned);
}

static void streaming_set_stats_pinned(streaming_controller_t *controller, bool pinned) {
    if (!controller || !controller->stats) {
        return;
    }
    lv_obj_t *stats = controller->stats;
    bool currently_pinned = stats->parent == lv_layer_top();
    if (pinned == currently_pinned) {
        overlay_pinned = pinned;
        return;
    }
    overlay_pinned = pinned;
    if (pinned) {
        lv_obj_clear_flag(stats, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_parent(stats, lv_layer_top());
        lv_obj_add_state(stats, LV_STATE_USER_1);
        lv_obj_add_state(controller->stats_pin, LV_STATE_CHECKED);
        streaming_refresh_stats();
    } else {
        lv_obj_set_parent(stats, controller->base.obj);
        lv_obj_clear_state(stats, LV_STATE_USER_1);
        lv_obj_clear_state(controller->stats_pin, LV_STATE_CHECKED);
    }
    streaming_stats_fit(controller);
    if (pinned) {
        lv_obj_add_state(controller->stats_btn, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(controller->stats_btn, LV_STATE_CHECKED);
    }
}

static void pin_toggle(lv_event_t *e) {
    lv_obj_t *toggle_view = lv_event_get_user_data(e);
    lv_fragment_t *fragment = lv_obj_get_user_data(toggle_view);
    bool checked = lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED);
    streaming_set_stats_pinned((streaming_controller_t *) fragment, checked);
}

// Not LV_OBJ_FLAG_CHECKABLE: that also flips it on the arrow keys used to move focus away.
static void pin_clicked(lv_event_t *e) {
    lv_obj_t *pin = lv_event_get_current_target(e);
    if (lv_obj_has_state(pin, LV_STATE_CHECKED)) {
        lv_obj_clear_state(pin, LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(pin, LV_STATE_CHECKED);
    }
    lv_event_send(pin, LV_EVENT_VALUE_CHANGED, NULL);
}

static void compact_clicked(lv_event_t *e) {
    stats_style_step = 1;
    // Rebuilding the panel deletes this button, so wait until its event is done
    lv_async_call(stats_toggle_compact, lv_event_get_user_data(e));
}

static void stats_toggle_compact(void *userdata) {
    streaming_controller_t *controller = userdata;
    lv_obj_t *old_stats = controller->stats;
    lv_obj_t *parent = lv_obj_get_parent(old_stats);
    bool hidden = lv_obj_has_flag(old_stats, LV_OBJ_FLAG_HIDDEN);
    bool key_focus = lv_obj_has_state(controller->stats_compact_btn, LV_STATE_FOCUS_KEY);

    // Saved on exit with the other settings, same as Settings -> "Statistics style"
    app_configuration->stats_style =
            ((app_configuration->stats_style + stats_style_step) % STATS_STYLE_COUNT + STATS_STYLE_COUNT) %
            STATS_STYLE_COUNT;
    stats_style_step = 1;
    lv_obj_del(old_stats);
    streaming_stats_create(controller, parent);
    stats_bind(controller);
    if (hidden) {
        lv_obj_add_flag(controller->stats, LV_OBJ_FLAG_HIDDEN);
    }
    if (overlay_pinned) {
        lv_obj_add_state(controller->stats, LV_STATE_USER_1);
        lv_obj_add_state(controller->stats_pin, LV_STATE_CHECKED);
    }

    lv_group_focus_obj(controller->stats_compact_btn);
    if (key_focus) {
        // Focus set outside input handling doesn't get the keypad outline by itself
        lv_obj_add_state(controller->stats_compact_btn, LV_STATE_FOCUS_KEY);
    }
    streaming_refresh_stats();
    if (quick_page_shown(controller)) {
        quick_refresh(controller);
    }
}

/* Runs again after every rebuild of the stats panel. */
static void stats_bind(streaming_controller_t *controller) {
    lv_obj_add_event_cb(controller->stats_pin, pin_toggle, LV_EVENT_VALUE_CHANGED, controller->stats);
    lv_obj_add_event_cb(controller->stats_pin, pin_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(controller->stats_compact_btn, compact_clicked, LV_EVENT_CLICKED, controller);
    // Keys don't bubble from the panel to the overlay (and it moves to the top layer when pinned)
    lv_obj_t *buttons[] = {controller->stats_compact_btn, controller->stats_pin};
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        lv_obj_add_event_cb(buttons[i], overlay_key_cb, LV_EVENT_KEY, controller);
        lv_obj_add_event_cb(buttons[i], on_cancel_key, LV_EVENT_CANCEL, controller);
    }
}
