#include "app.h"
#include "app_session.h"
#include "streaming.controller.h"
#include "soft_keyboard.h"

#include <SDL.h>
#include "stream/video/session_video.h"
#include "ui/root.h"
#include "ui/common/progress_dialog.h"
#include "lvgl/lv_ext_utils.h"
#include "lvgl/util/lv_app_utils.h"

#include "util/bus.h"
#include "stream/session.h"
#include "util/user_event.h"
#include "util/i18n.h"
#include "logging.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void exit_streaming(lv_event_t *event);

static void suspend_streaming(lv_event_t *event);

static void open_keyboard(lv_event_t *event);

static void toggle_vmouse(lv_event_t *event);

static void stream_fragment_del_timer_cb(lv_timer_t *timer);

static void hide_overlay(lv_event_t *event);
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

static void stats_bind(streaming_controller_t *controller);

static bool stats_btn_focused(streaming_controller_t *controller);

static void overlay_place_video(streaming_controller_t *controller);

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
static unsigned sys_ram_used_mb;
static unsigned sys_ram_total_mb;
static unsigned long long sys_cpu_idle;
static unsigned long long sys_cpu_total;

/* ~1 Hz via streaming_refresh_stats. Two small /proc reads, no extra threads. */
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
        bool have_render = false;
        bool have_decode = false;
        bool have_encode = false;
        if (dst->submittedFrames) {
            submitMs = (float) dst->totalSubmitTime / (float) dst->submittedFrames;
            have_render = true;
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

        int len = snprintf(stats_line, sizeof(stats_line),
                           "%dx%d %s%s FPS %.1f "
                           "RTT %u/%u ms FD %.2f%% BW %.1f Mbps",
                           w, h, codec, hdr_suffix,
                           dst->decodedFps,
                           (unsigned) dst->rtt, (unsigned) dst->rttVariance,
                           lossPct, bitrateMbps);
        if (len > 0 && (size_t) len < sizeof(stats_line) && (have_render || have_decode || have_encode)) {
            len += snprintf(stats_line + len, sizeof(stats_line) - (size_t) len, " |");
            bool first = true;
            if (have_render && len > 0 && (size_t) len < sizeof(stats_line)) {
                len += snprintf(stats_line + len, sizeof(stats_line) - (size_t) len,
                                "%sS %.2fms", first ? "" : " \xb7 ", submitMs);
                first = false;
            }
            if (have_decode && len > 0 && (size_t) len < sizeof(stats_line)) {
                len += snprintf(stats_line + len, sizeof(stats_line) - (size_t) len,
                                "%sD %.2fms", first ? "" : " \xb7 ", decOnlyMs);
                first = false;
            }
            if (have_encode && len > 0 && (size_t) len < sizeof(stats_line)) {
                len += snprintf(stats_line + len, sizeof(stats_line) - (size_t) len,
                                "%sEn %.1fms", first ? "" : " \xb7 ", hostMs);
                first = false;
            }
            (void) first;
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
        if (sys_ram_pct >= 0) {
            size_t used = strlen(stats_line);
            if (used < sizeof(stats_line) - 16) {
                if (sys_cpu_pct >= 0) {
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
    lv_label_set_text_fmt(controller->stats_items.bandwidth, "%.3f Mbps",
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

    if (dst->submittedFrames) {
        if (vdec_stream_info.has_host_latency) {
            float avgCapLatency = (float) dst->totalCaptureLatency / (float) dst->submittedFrames / 10.0f;
            lv_label_set_text_fmt(controller->stats_items.host_latency, "%.2f ms", avgCapLatency);
        } else {
            lv_label_set_text(controller->stats_items.host_latency, locstr("not available"));
        }
        if (vdec_stream_info.has_decoder_latency) {
            float avgSubmitTime = (float) dst->totalSubmitTime / (float) dst->submittedFrames;
            lv_label_set_text_fmt(controller->stats_items.vdec_latency, "%.2f + %.2f ms",
                                  avgSubmitTime, dst->avgDecoderLatency);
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
            if (streaming_soft_keyboard_shown()) {
                soft_keyboard_close_cb(controller);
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
    lv_obj_add_event_cb(controller->base.obj, hide_overlay, LV_EVENT_CLICKED, self);
    lv_obj_add_event_cb(controller->overlay, overlay_key_cb, LV_EVENT_KEY, controller);
    lv_obj_add_event_cb(controller->base.obj, on_cancel_key, LV_EVENT_CANCEL, controller);

    lv_obj_t *notice = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(notice, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(notice, LV_ALIGN_TOP_RIGHT, -LV_DPX(20), LV_DPX(20));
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
    if (controller->notice) {
        lv_obj_del(controller->notice);
    }
    if (controller->stats->parent != controller->overlay) {
        lv_obj_del(controller->stats);
    }
    app_input_set_group(&controller->global->ui.input, NULL);
    lv_group_del(controller->group);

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

    overlay_place_video(controller);
    streaming_refresh_stats();

    app_stop_text_input(&controller->global->ui.input);

    update_buttons_layout(controller);

    return true;
}

static void overlay_place_video(streaming_controller_t *controller) {
    lv_obj_update_layout(controller->video);
    lv_area_t coords = controller->video->coords;
    streaming_enter_overlay(controller->global->session, coords.x1, coords.y1, lv_area_get_width(&coords),
                            lv_area_get_height(&coords));
}

/* B/Back: close keyboard if shown, else hide overlay */
static void on_cancel_key(lv_event_t *event) {
    streaming_controller_t *controller = lv_event_get_user_data(event);
    if (streaming_soft_keyboard_shown()) {
        soft_keyboard_close_cb(controller);
    } else {
        hide_overlay(event);
    }
}

static void hide_overlay_impl(streaming_controller_t *controller) {
    app_input_set_button_points(&controller->global->ui.input, NULL);
    lv_obj_add_flag(controller->base.obj, LV_OBJ_FLAG_HIDDEN);
    /* A pinned panel stays up while playing; don't leave the focus outline on it. */
    if (stats_btn_focused(controller)) {
        lv_group_focus_obj(controller->quit_btn);
    }
    if (!overlay_showing) {
        return;
    }
    overlay_showing = false;
    app_set_mouse_grab(&controller->global->input, true);
    session_set_mouse_grab(controller->global->session, true);
    streaming_enter_fullscreen(controller->global->session);
}

static void hide_overlay(lv_event_t *event) {
    hide_overlay_impl((streaming_controller_t *) lv_event_get_user_data(event));
}

static void overlay_key_cb(lv_event_t *e) {
    streaming_controller_t *controller = lv_event_get_user_data(e);
    lv_group_t *group = controller->group;
    bool on_stats = stats_btn_focused(controller);
    switch (lv_event_get_key(e)) {
        case LV_KEY_LEFT:
            lv_group_focus_prev(group);
            break;
        case LV_KEY_RIGHT:
            lv_group_focus_next(group);
            break;
        case LV_KEY_UP:
            if (!on_stats) {
                lv_group_focus_obj(controller->stats_pin);
            }
            break;
        case LV_KEY_DOWN:
            if (on_stats) {
                lv_group_focus_obj(controller->quit_btn);
            }
            break;
        default:
            break;
    }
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
        if (app_configuration->show_stats_compact) {
            lv_obj_align(stats, LV_ALIGN_TOP_LEFT, 0, 0);
        } else {
            lv_obj_align(stats, LV_ALIGN_TOP_RIGHT, -LV_DPX(12), LV_DPX(12));
        }
        lv_obj_add_state(stats, LV_STATE_USER_1);
        lv_obj_add_state(controller->stats_pin, LV_STATE_CHECKED);
        streaming_refresh_stats();
    } else {
        lv_obj_set_parent(stats, controller->base.obj);
        lv_obj_clear_state(stats, LV_STATE_USER_1);
        lv_obj_clear_state(controller->stats_pin, LV_STATE_CHECKED);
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
    // Rebuilding the panel deletes this button, so wait until its event is done
    lv_async_call(stats_toggle_compact, lv_event_get_user_data(e));
}

static void stats_toggle_compact(void *userdata) {
    streaming_controller_t *controller = userdata;
    lv_obj_t *old_stats = controller->stats;
    lv_obj_t *parent = lv_obj_get_parent(old_stats);
    bool hidden = lv_obj_has_flag(old_stats, LV_OBJ_FLAG_HIDDEN);
    bool key_focus = lv_obj_has_state(controller->stats_compact_btn, LV_STATE_FOCUS_KEY);

    // Saved on exit with the other settings, same as the "Compact stats" checkbox
    app_configuration->show_stats_compact = !app_configuration->show_stats_compact;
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
    if (overlay_showing) {
        overlay_place_video(controller);
    }
    streaming_refresh_stats();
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
