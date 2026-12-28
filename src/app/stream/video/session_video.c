#include "session_video.h"
#include "frame_intervals.h"
#include "session_pacing_diag.h"

#include "config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "stream/session.h"

#include "app_settings.h"
#include "sps_parser.h"

#include "ui/streaming/streaming.controller.h"
#include "util/bus.h"
#include "logging.h"
#include "ss4s.h"
#include "stream/connection/session_connection.h"
#include "stream/session_priv.h"
#include "app.h"

#include <SDL.h>
#include <assert.h>

/* Starting capacity for the decode-unit reassembly buffer. Grows on
 * demand to accommodate larger frames (e.g. 4K IDR frames at high
 * bitrate), capped to keep a malformed stream from exhausting memory. */
#define DECODER_BUFFER_MAX_SIZE (32 * 1024 * 1024)

/** Slices hint for pipeline decode while later slices still arrive (high bitrate / 120 Hz). */
#define VDEC_STREAM_SLICES_MIN 4
#define VDEC_STREAM_SLICES_MAX 8
/** After first successful Feed, bail if the decoder stops accepting frames this long. */
#define VDEC_DEAD_PIPELINE_MS 10000u

/** HEVC access unit delimiter (any slice type). It opens the next frame, so a decoder that reads it
 * knows the current one is over. */
static const unsigned char hevc_aud[] = {0x00, 0x00, 0x00, 0x01, 0x46, 0x01, 0x50};

static unsigned vdec_slices_for_stream(int width, int height, int fps) {
    if (fps <= 0) {
        fps = 60;
    }
    const int64_t load = (int64_t) width * (int64_t) height * (int64_t) fps;
    if (load >= (int64_t) 3840 * 2160 * 90) {
        return VDEC_STREAM_SLICES_MAX;
    }
    if (load >= (int64_t) 2560 * 1440 * 90) {
        return 6;
    }
    return VDEC_STREAM_SLICES_MIN;
}

static int vdec_stream_target_fps = 60;

static int frames_since_idr = 0;

static session_t *session = NULL;
static SS4S_Player *player = NULL;
static unsigned char *buffer = NULL;
static size_t buffer_size = 0;
static size_t buffer_initial_size = 0;
static int lastFrameNumber;
/** The last frame was left out on purpose, and so were the ones missing after it. */
static bool vdec_frame_skipped;
/* Set when SS4S_PlayerVideoFeed returns NOT_READY. Consumed on the next
 * successful Feed: ask Limelight for one IDR so the decoder can resync. */
static bool need_idr_on_resume = false;
/** SDL_GetTicks of last FEED_OK; 0 until the first accepted frame (load prime). */
static Uint32 last_feed_ok_ticks = 0;
static bool dead_pipeline_tripped = false;
static struct VIDEO_STATS vdec_temp_stats;
/** Arrival of the window's first frame, in microseconds: whole milliseconds are too coarse for "119.89". */
static uint64_t vdec_window_start_us = 0;
static int vdec_stream_format = 0;
static bool vdec_aud_after_frame;
static bool vdec_warned_near_buffer_limit;
VIDEO_STATS vdec_summary_stats;
/* Seqlock for vdec_summary_stats: odd while vdec_stat_submit is mid-write. */
static unsigned vdec_stats_seq;
VIDEO_INFO vdec_stream_info;

static int vdec_delegate_setup(int videoFormat, int width, int height, int redrawRate, void *context, int drFlags);

static void vdec_delegate_cleanup(void);

static int vdec_delegate_submit(PDECODE_UNIT decodeUnit);

static int vdec_finish_feed(SS4S_VideoFeedResult result, PDECODE_UNIT decodeUnit);

static void vdec_stat_submit(const struct VIDEO_STATS *src, uint64_t now_us);

static void stream_info_parse_size(PDECODE_UNIT decodeUnit, struct VIDEO_INFO *info);

static size_t vdec_buffer_initial_bytes(void) {
    return (size_t) VDEC_REASSEMBLY_BUFFER_MB * 1024U * 1024U;
}

DECODER_RENDERER_CALLBACKS ss4s_dec_callbacks = {
        .setup = vdec_delegate_setup,
        .cleanup = vdec_delegate_cleanup,
        .submitDecodeUnit = vdec_delegate_submit,
        .capabilities = CAPABILITY_DIRECT_SUBMIT,
};

void session_video_prepare_stream(const STREAM_CONFIGURATION *stream) {
    int caps = CAPABILITY_DIRECT_SUBMIT;
    /* From the stream, not the settings: a game can have a codec of its own. */
    const bool hevc = (stream->supportedVideoFormats & VIDEO_FORMAT_MASK_H265) != 0;
    const bool sliced = hevc && app_configuration != NULL && app_configuration->hevc_sliced_frames;
    unsigned slices = 1;
    /* Also how frames are left out when LG's decoder falls behind, see DR_FRAME_SKIPPED. */
    caps |= CAPABILITY_REFERENCE_FRAME_INVALIDATION_AV1;
    if (hevc) {
        caps |= CAPABILITY_REFERENCE_FRAME_INVALIDATION_HEVC;
        if (sliced) {
            slices = vdec_slices_for_stream(stream->width, stream->height, stream->fps);
            caps |= CAPABILITY_SLICES_PER_FRAME(slices);
        }
    }
    commons_log_info("Session", "Video SDP caps: direct submit, %s, %u slices/frame%s",
                     hevc ? "RFI" : "RFI for AV1 only", slices, sliced ? "" : " (sliced frames off)");
    ss4s_dec_callbacks.capabilities = caps;
}

static const char *video_format_name(int videoFormat) {
    switch (videoFormat) {
        case VIDEO_FORMAT_H264:
            return "H264";
        case VIDEO_FORMAT_H265:
            return "H265";
        case VIDEO_FORMAT_H265_MAIN10:
            return "H265 10bit";
        case VIDEO_FORMAT_AV1_MAIN8:
            return "AV1 8bit";
        case VIDEO_FORMAT_AV1_MAIN10:
            return "AV1 10bit";
        default:
            if (videoFormat & VIDEO_FORMAT_MASK_AV1) {
                return "AV1";
            }
            return "Unknown";
    }
}

int vdec_delegate_setup(int videoFormat, int width, int height, int redrawRate, void *context, int drFlags) {
    (void) drFlags;
    session = context;
    player = session->player;
    buffer_initial_size = vdec_buffer_initial_bytes();
    buffer_size = buffer_initial_size;
    buffer = malloc(buffer_size);
    if (!buffer) {
        commons_log_error("Session", "Failed to allocate video reassembly buffer (%zu bytes)", buffer_size);
        return CALLBACKS_SESSION_ERROR_VDEC_ERROR;
    }
    memset(&vdec_temp_stats, 0, sizeof(vdec_temp_stats));
    memset(&vdec_stream_info, 0, sizeof(vdec_stream_info));
    vdec_stream_format = videoFormat;
    vdec_stream_info.format = video_format_name(videoFormat);
    lastFrameNumber = 0;
    vdec_frame_skipped = false;
    need_idr_on_resume = false;
    last_feed_ok_ticks = 0;
    dead_pipeline_tripped = false;
    frames_since_idr = 0;
    vdec_stream_target_fps = redrawRate > 0 ? redrawRate : 60;
    vdec_warned_near_buffer_limit = false;
    frame_intervals_reset();
    session_pacing_diag_reset();

    if (videoFormat & VIDEO_FORMAT_MASK_AV1) {
        vdec_stream_info.width = width;
        vdec_stream_info.height = height;
    }

    SS4S_VideoInfo info;
    memset(&info, 0, sizeof(info));
    info.width = width;
    info.height = height;
    /* When NTSC fractional refresh is set, pass it as num/den so Starfish
     * advertises the same rate as clientRefreshRateX100. */
    if (session != NULL && session->config.stream.clientRefreshRateX100 > 0 &&
        (session->config.stream.clientRefreshRateX100 % 100) != 0) {
        info.frameRateNumerator = session->config.stream.clientRefreshRateX100;
        info.frameRateDenominator = 100;
    } else {
        info.frameRateNumerator = vdec_stream_target_fps;
        info.frameRateDenominator = 1;
    }
    switch (videoFormat) {
        case VIDEO_FORMAT_H264:
            info.codec = SS4S_VIDEO_H264;
            break;
        case VIDEO_FORMAT_H265:
        case VIDEO_FORMAT_H265_MAIN10:
            info.codec = SS4S_VIDEO_H265;
            break;
        case VIDEO_FORMAT_AV1_MAIN8:
        case VIDEO_FORMAT_AV1_MAIN10:
            info.codec = SS4S_VIDEO_AV1;
            commons_log_info("Session",
                              "AV1 path: %s %dx%d@%d (HEVC decoder/pacing/NDL feed unchanged)",
                              video_format_name(videoFormat), width, height,
                              vdec_stream_target_fps);
            break;
        default: {
            commons_log_error("Session", "Unsupported codec %s", vdec_stream_info.format);
            free(buffer);
            buffer = NULL;
            return CALLBACKS_SESSION_ERROR_VDEC_UNSUPPORTED;
        }
    }

    app_t *app = session->app;
    const char *module = SS4S_ModuleInfoGetId(app->ss4s.selection.video_module);
    vdec_aud_after_frame = module != NULL && strcmp(module, "ndl-webos5") == 0 && info.codec == SS4S_VIDEO_H265;
    if (app->ss4s.video_cap.transform & SS4S_VIDEO_CAP_TRANSFORM_UI_EXCLUSIVE) {
        app_bus_post_sync(app, (bus_actionfunc) app_ui_close, &app->ui);
    }

    switch (SS4S_PlayerVideoOpen(player, &info)) {
        case SS4S_VIDEO_OPEN_OK: {
            return 0;
        }
        case SS4S_VIDEO_OPEN_UNSUPPORTED_CODEC:
            free(buffer);
            buffer = NULL;
            return CALLBACKS_SESSION_ERROR_VDEC_UNSUPPORTED;
        default:
            free(buffer);
            buffer = NULL;
            return CALLBACKS_SESSION_ERROR_VDEC_ERROR;
    }
}

void vdec_delegate_cleanup(void) {
    assert(player != NULL);
    free(buffer);
    buffer = NULL;
    buffer_size = 0;
    buffer_initial_size = 0;
    SS4S_PlayerVideoClose(player);
    session_pacing_diag_reset();
    session = NULL;
}

static int vdec_finish_feed(SS4S_VideoFeedResult result, PDECODE_UNIT decodeUnit) {
    vdec_frame_skipped = result == SS4S_VIDEO_FEED_SKIPPED || result == SS4S_VIDEO_FEED_HELD;
    if (result == SS4S_VIDEO_FEED_OK) {
        last_feed_ok_ticks = SDL_GetTicks();
        if (decodeUnit->frameType == FRAME_TYPE_IDR) {
            frames_since_idr = 0;
        } else {
            frames_since_idr++;
        }
        /* Optional periodic HEVC IDR (Settings → Video). Off by default (0).
         * When enabled (e.g. 10000 ms) it can cause a hitch every interval. */
        const int idr_ms = app_configuration ? app_configuration->idr_refresh_interval_ms : 0;
        const bool hevc_stream = vdec_stream_format == VIDEO_FORMAT_H265 ||
                                 vdec_stream_format == VIDEO_FORMAT_H265_MAIN10;
        if (hevc_stream && idr_ms >= 500 && vdec_stream_target_fps > 0) {
            const int frames_threshold = (vdec_stream_target_fps * idr_ms + 500) / 1000;
            if (frames_threshold > 0 && frames_since_idr >= frames_threshold) {
                commons_log_info("Session", "IDR reason: periodic refresh (%d ms)", idr_ms);
                LiRequestIdrFrame();
                frames_since_idr = 0;
            }
        }
        if (vdec_stream_info.width == 0 || vdec_stream_info.height == 0) {
            stream_info_parse_size(decodeUnit, &vdec_stream_info);
        }
        vdec_temp_stats.totalSubmitTime += (uint32_t) ((LiGetMicroseconds() - decodeUnit->enqueueTimeUs) / 1000);
        vdec_temp_stats.submittedFrames++;
        session_pacing_diag_on_present(decodeUnit, player, 1);
        if (need_idr_on_resume) {
            need_idr_on_resume = false;
            commons_log_info("Session", "IDR reason: resume after decoder NOT_READY/BufferFull");
            return DR_NEED_IDR;
        }
        return DR_OK;
    } else if (result == SS4S_VIDEO_FEED_REQUEST_KEYFRAME) {
        commons_log_info("Session", "IDR reason: decoder REQUEST_KEYFRAME");
        return DR_NEED_IDR;
    } else if (result == SS4S_VIDEO_FEED_SKIPPED) {
        return DR_FRAME_SKIPPED;
    } else if (result == SS4S_VIDEO_FEED_HELD) {
        return DR_FRAME_HELD;
    } else if (result == SS4S_VIDEO_FEED_NOT_READY) {
        need_idr_on_resume = true;
        /* After the pipeline has accepted at least one frame, prolonged NOT_READY
         * usually means the TV stole the NDL surface (settings overlay, etc.). */
        if (!dead_pipeline_tripped && last_feed_ok_ticks != 0) {
            const Uint32 now = SDL_GetTicks();
            if (now - last_feed_ok_ticks >= VDEC_DEAD_PIPELINE_MS) {
                dead_pipeline_tripped = true;
                commons_log_error("Session",
                                  "Video pipeline dead: no Feed OK for %u ms after prior success",
                                  (unsigned) (now - last_feed_ok_ticks));
                session_interrupt(session, false, STREAMING_INTERRUPT_WATCHDOG);
            }
        }
        return DR_OK;
    } else {
        commons_log_error("Session", "Video feed error %d", result);
        session_interrupt(session, false, STREAMING_INTERRUPT_DECODER);
        return DR_OK;
    }
}

int vdec_delegate_submit(PDECODE_UNIT decodeUnit) {
    if ((size_t) decodeUnit->fullLength + sizeof(hevc_aud) > buffer_size) {
        if ((size_t) decodeUnit->fullLength > DECODER_BUFFER_MAX_SIZE) {
            commons_log_error("Session", "Decode unit %d bytes exceeds %zu byte cap, dropping",
                              decodeUnit->fullLength, (size_t) DECODER_BUFFER_MAX_SIZE);
            return DR_NEED_IDR;
        }
        size_t new_size = buffer_size > 0 ? buffer_size : buffer_initial_size;
        if (new_size == 0) {
            new_size = vdec_buffer_initial_bytes();
        }
        while (new_size < (size_t) decodeUnit->fullLength + sizeof(hevc_aud)) {
            new_size *= 2;
        }
        unsigned char *new_buffer = realloc(buffer, new_size);
        if (new_buffer == NULL) {
            commons_log_error("Session", "Failed to grow decode buffer to %zu bytes", new_size);
            return DR_NEED_IDR;
        }
        commons_log_info("Session", "Grew decode buffer %zu -> %zu bytes (frame needed %d)",
                         buffer_size, new_size, decodeUnit->fullLength);
        buffer = new_buffer;
        buffer_size = new_size;
    }
    unsigned long ticksms = SDL_GetTicks();
    if (lastFrameNumber <= 0) {
        vdec_temp_stats.measurementStartTimestamp = ticksms;
        vdec_window_start_us = decodeUnit->receiveTimeUs;
        lastFrameNumber = decodeUnit->frameNumber;
    } else {
        if (!vdec_frame_skipped) {
            vdec_temp_stats.networkDroppedFrames += decodeUnit->frameNumber - (lastFrameNumber + 1);
        }
        vdec_temp_stats.totalFrames += decodeUnit->frameNumber - (lastFrameNumber + 1);
        lastFrameNumber = decodeUnit->frameNumber;
    }
    unsigned stats_window_ms = streaming_stats_shown() ? 1000u : 2000u;
    if (ticksms - vdec_temp_stats.measurementStartTimestamp > stats_window_ms) {
        vdec_stat_submit(&vdec_temp_stats, decodeUnit->receiveTimeUs);
        memset(&vdec_temp_stats, 0, sizeof(vdec_temp_stats));
        vdec_temp_stats.measurementStartTimestamp = ticksms;
        vdec_window_start_us = decodeUnit->receiveTimeUs;
    }

    vdec_temp_stats.receivedFrames++;
    vdec_temp_stats.totalFrames++;
    vdec_temp_stats.receivedBytes += (uint64_t) decodeUnit->fullLength;

    vdec_temp_stats.totalCaptureLatency += decodeUnit->frameHostProcessingLatency;
    vdec_temp_stats.totalReassemblyTime += (uint32_t) ((decodeUnit->enqueueTimeUs - decodeUnit->receiveTimeUs) / 1000);
    vdec_stream_info.has_host_latency |= decodeUnit->frameHostProcessingLatency > 0;
    if (!vdec_warned_near_buffer_limit && buffer_initial_size > 0 &&
        (size_t) decodeUnit->fullLength > (buffer_initial_size * 9 / 10)) {
        vdec_warned_near_buffer_limit = true;
        commons_log_warn("Session", "Video frame size %d is near initial decoder buffer (%zu)",
                         decodeUnit->fullLength, buffer_initial_size);
    }
    size_t length = 0;
    PLENTRY entry = decodeUnit->bufferList;
    if (entry != NULL && entry->next == NULL) {
        memcpy(buffer, entry->data, entry->length);
        length = (size_t) entry->length;
    } else {
        for (; entry != NULL; entry = entry->next) {
            memcpy(buffer + length, entry->data, entry->length);
            length += entry->length;
        }
    }
    SS4S_VideoFeedFlags flags = SS4S_VIDEO_FEED_DATA_FRAME_START | SS4S_VIDEO_FEED_DATA_FRAME_END;
    if (decodeUnit->frameType == FRAME_TYPE_IDR) {
        flags |= SS4S_VIDEO_FEED_DATA_KEYFRAME;
    }
    /* LG's decoder waits for the start of the next frame before it finishes this one. Handing it that
     * start now saves a whole frame: 21.5 -> 12-13 ms on a C5 at 3.6K 120. */
    if (vdec_aud_after_frame) {
        memcpy(buffer + length, hevc_aud, sizeof(hevc_aud));
        length += sizeof(hevc_aud);
    }
    /* Host capture PTS. Modules use it only when a host-clock pacer is enabled; the NDL
     * frame diagnostics always record it. */
    const int64_t pts_us = decodeUnit->presentationTimeUs > 0
                           ? (int64_t) decodeUnit->presentationTimeUs
                           : (int64_t) -1;
    frame_intervals_add(LiGetMicroseconds());
    SS4S_VideoFeedResult result = SS4S_PlayerVideoFeedWithPTS(player, buffer, length, flags, pts_us);
    return vdec_finish_feed(result, decodeUnit);
}

static inline void vdec_stats_write_begin(void) {
    vdec_stats_seq++; /* odd: write in progress */
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static inline void vdec_stats_write_end(void) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
    vdec_stats_seq++; /* even: consistent */
}

void vdec_stats_snapshot(struct VIDEO_STATS *out) {
    unsigned s1, s2;
    do {
        s1 = __atomic_load_n(&vdec_stats_seq, __ATOMIC_ACQUIRE);
        memcpy(out, &vdec_summary_stats, sizeof(*out));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        s2 = __atomic_load_n(&vdec_stats_seq, __ATOMIC_RELAXED);
    } while ((s1 & 1u) != 0 || s1 != s2);
}

void vdec_stat_submit(const struct VIDEO_STATS *src, uint64_t now_us) {
    struct VIDEO_STATS *dst = &vdec_summary_stats;
    vdec_stats_write_begin();
    memcpy(dst, src, sizeof(struct VIDEO_STATS));
    if (now_us <= vdec_window_start_us) {
        vdec_stats_write_end();
        return;
    }
    const float delta = (float) (now_us - vdec_window_start_us) / 1000.0f;
    dst->totalFps = (float) dst->totalFrames / (delta / 1000);
    dst->receivedFps = (float) dst->receivedFrames / (delta / 1000);
    dst->decodedFps = (float) dst->submittedFrames / (delta / 1000);
    dst->currentBitrateKbps = (uint32_t) ((dst->receivedBytes * 8) / (delta / 1000.0f));
    const bool show_stats = streaming_stats_shown();
    if (show_stats) {
        LiGetEstimatedRttInfo(&dst->rtt, &dst->rttVariance);
    }

    /* Always sample latency/RQ for overlay when shown. */
    int latencyUS = 0;
    if (player != NULL && SS4S_PlayerGetVideoLatency(player, 0, &latencyUS)) {
        dst->avgDecoderLatency = (float) latencyUS / 1000.0f;
        vdec_stream_info.has_decoder_latency = true;
    } else {
        dst->avgDecoderLatency = 0;
        vdec_stream_info.has_decoder_latency = false;
    }
    int rq = -1;
    if (player != NULL && SS4S_PlayerGetVideoRenderQueueLength(player, &rq)) {
        dst->videoRenderQueue = rq;
        vdec_stream_info.has_render_queue = true;
    } else {
        dst->videoRenderQueue = -1;
    }
    vdec_stats_write_end();

    if (show_stats) {
        app_bus_post(session->app, (bus_actionfunc) streaming_refresh_stats, NULL);
    }
}

void stream_info_parse_size(PDECODE_UNIT decodeUnit, struct VIDEO_INFO *info) {
    if (decodeUnit->frameType != FRAME_TYPE_IDR) { return; }
    if (vdec_stream_format & VIDEO_FORMAT_MASK_AV1) {
        return;
    }
    for (PLENTRY entry = decodeUnit->bufferList; entry != NULL; entry = entry->next) {
        if (entry->bufferType != BUFFER_TYPE_SPS) { continue; }
        sps_dimension_t dimension;
        if (vdec_stream_format & VIDEO_FORMAT_MASK_H264) {
            sps_parse_dimension_h264((const unsigned char *) &entry->data[4], &dimension);
        } else if (vdec_stream_format & VIDEO_FORMAT_MASK_H265) {
            sps_parse_dimension_hevc((const unsigned char *) &entry->data[4], &dimension);
        } else {
            info->width = info->height = -1;
            return;
        }
        info->width = dimension.width;
        info->height = dimension.height;
        return;
    }
}
