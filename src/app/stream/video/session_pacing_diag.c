#include "session_pacing_diag.h"

#include "app.h"
#include "logging.h"

#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Frame timing log (Experimental -> "Frame timing log", or AURORA_FRAME_DIAG=1 / the flag file
 * /tmp/aurora_frame_diag.enable). One line a second that tells where unevenness starts:
 *
 *   host   spacing of the host's own frame timestamps: uneven here means the PC captured or
 *          encoded the frames unevenly, before the network (game pacing, capture, refresh).
 *   arrive spacing of the frames as they finished arriving: uneven here with an even host
 *          means the network or the host's send pacing bunched them.
 *   lag    range of (arrival - host timestamp) over the second: how far the transport moved
 *          frames around.
 *   feed   spacing of the NDL Feed calls (what the TV decoder gets; HEVC presents on arrival).
 *   dec    decoder latency SS4S reports, min/max sampled per frame.
 *
 * "odd" counts intervals more than 2 ms off the period; "bunch" counts a short interval
 * (< half a period) next to a long one (> 1.5 periods): one frame early, the next late, which
 * shows as a repeat and a skip on the panel with no change in the FPS figure.
 * Does not change Feed, PTS, codec or bitrate.
 */

#define DIAG_WINDOW_MS 1000
#define DIAG_MAX 512
#define DIAG_ODD_MS 2.0

static int diag_enabled = -1; /* -1 unknown, 0 off, 1 on */
static bool diag_verbose;     /* flag file / env: also one line per bad frame */
static uint64_t window_start_us;
static uint64_t last_pts_us, last_recv_us, last_feed_us;
static float pts_d[DIAG_MAX], recv_d[DIAG_MAX], feed_d[DIAG_MAX];
static unsigned pts_n, recv_n, feed_n, frames_n;
static double lag_min, lag_max, dec_min, dec_max;
static int rq_max;

static uint64_t pacing_now_us(void) {
    const uint64_t f = SDL_GetPerformanceFrequency();
    if (f == 0) {
        return (uint64_t) SDL_GetTicks() * 1000ull;
    }
    return SDL_GetPerformanceCounter() * 1000000ull / f;
}

static int diag_is_on(void) {
    if (diag_enabled >= 0) {
        return diag_enabled;
    }
    diag_verbose = false;
    const char *env = getenv("AURORA_FRAME_DIAG");
    if (env != NULL && env[0] == '1') {
        diag_verbose = true;
    } else {
        FILE *fp = fopen("/tmp/aurora_frame_diag.enable", "r");
        if (fp != NULL) {
            fclose(fp);
            diag_verbose = true;
        }
    }
    diag_enabled = diag_verbose || (app_configuration != NULL && app_configuration->frame_diag) ? 1 : 0;
    if (diag_enabled) {
        commons_log_info("Pacing", "Frame timing log ON: host = PC frame spacing, arrive = network, "
                                   "feed = to the TV decoder, dec = decoder latency. odd > 2 ms off, "
                                   "bunch = early frame next to a late one");
    }
    return diag_enabled;
}

static void window_clear(void) {
    pts_n = recv_n = feed_n = frames_n = 0;
    lag_min = 1e9;
    lag_max = -1e9;
    dec_min = 1e9;
    dec_max = 0;
    rq_max = -1;
}

void session_pacing_diag_reset(void) {
    last_pts_us = last_recv_us = last_feed_us = 0;
    window_start_us = 0;
    window_clear();
    diag_enabled = -1;
}

static void push(float *arr, unsigned *n, double v) {
    if (*n < DIAG_MAX) {
        arr[(*n)++] = (float) v;
    }
}

typedef struct {
    double min, max;
    unsigned odd, bunch;
} spread_t;

static spread_t spread(const float *d, unsigned n, double period) {
    spread_t s = {0, 0, 0, 0};
    if (n == 0) {
        return s;
    }
    s.min = 1e9;
    for (unsigned i = 0; i < n; i++) {
        if (d[i] < s.min) {
            s.min = d[i];
        }
        if (d[i] > s.max) {
            s.max = d[i];
        }
        double off = d[i] - period;
        if (off > DIAG_ODD_MS || off < -DIAG_ODD_MS) {
            s.odd++;
        }
        if (i > 0) {
            bool short_long = d[i - 1] < period * 0.5 && d[i] > period * 1.5;
            bool long_short = d[i - 1] > period * 1.5 && d[i] < period * 0.5;
            if (short_long || long_short) {
                s.bunch++;
            }
        }
    }
    return s;
}

static double period_of(const float *d, unsigned n) {
    /* Median: one hitch must not move the period the others are judged against. */
    if (n == 0) {
        return 0;
    }
    float tmp[DIAG_MAX];
    memcpy(tmp, d, n * sizeof(float));
    for (unsigned i = 1; i < n; i++) {
        float v = tmp[i];
        unsigned j = i;
        while (j > 0 && tmp[j - 1] > v) {
            tmp[j] = tmp[j - 1];
            j--;
        }
        tmp[j] = v;
    }
    return tmp[n / 2];
}

static void summary(double elapsed_s) {
    double period = period_of(pts_d, pts_n);
    if (period <= 0.5) {
        period = period_of(recv_d, recv_n);
    }
    spread_t host = spread(pts_d, pts_n, period);
    spread_t arrive = spread(recv_d, recv_n, period);
    spread_t feed = spread(feed_d, feed_n, period);
    const char *verdict = "even";
    if (host.odd > 2 || host.bunch > 0) {
        verdict = "PC side (host frame times already uneven)";
    } else if (arrive.bunch > 0 || arrive.odd > 4) {
        verdict = "network / host send pacing";
    } else if (feed.bunch > 0 || feed.odd > 4) {
        verdict = "client before the decoder";
    } else if (dec_max - dec_min > period * 0.5) {
        verdict = "decoder time varies";
    }
    commons_log_info("Pacing",
                     "1s: %.0f fps P=%.2f | host %.1f-%.1f odd %u bunch %u | arrive %.1f-%.1f odd %u bunch %u"
                     " | lag %.1f | feed odd %u bunch %u | dec %.1f-%.1f rq %d | %s",
                     elapsed_s > 0 ? frames_n / elapsed_s : 0, period,
                     host.min, host.max, host.odd, host.bunch,
                     arrive.min, arrive.max, arrive.odd, arrive.bunch,
                     lag_max > lag_min ? lag_max - lag_min : 0,
                     feed.odd, feed.bunch,
                     dec_min < 1e8 ? dec_min : 0, dec_max, rq_max, verdict);
}

void session_pacing_diag_on_present(PDECODE_UNIT decodeUnit, SS4S_Player *player, int feed_ok) {
    if (!diag_is_on() || decodeUnit == NULL) {
        return;
    }
    const uint64_t now = pacing_now_us();
    if (window_start_us == 0) {
        window_start_us = now;
        window_clear();
    }
    frames_n++;

    const uint64_t pts = decodeUnit->presentationTimeUs;
    const uint64_t recv = decodeUnit->receiveTimeUs;
    if (pts != 0 && last_pts_us != 0 && pts > last_pts_us) {
        push(pts_d, &pts_n, (double) (pts - last_pts_us) / 1000.0);
    }
    if (recv != 0 && last_recv_us != 0 && recv > last_recv_us) {
        push(recv_d, &recv_n, (double) (recv - last_recv_us) / 1000.0);
    }
    double feed_delta = 0;
    if (feed_ok) {
        if (last_feed_us != 0) {
            feed_delta = (double) (now - last_feed_us) / 1000.0;
            push(feed_d, &feed_n, feed_delta);
        }
        last_feed_us = now;
    }
    if (pts != 0 && recv != 0) {
        /* Different clocks: only the range over the window means anything. */
        double lag = ((double) recv - (double) pts) / 1000.0;
        if (lag < lag_min) {
            lag_min = lag;
        }
        if (lag > lag_max) {
            lag_max = lag;
        }
    }
    last_pts_us = pts;
    last_recv_us = recv;

    int rq = -1, latency_us = 0;
    if (player != NULL) {
        SS4S_PlayerGetVideoRenderQueueLength(player, &rq);
        if (SS4S_PlayerGetVideoLatency(player, 0, &latency_us) && latency_us > 0) {
            double dec = latency_us / 1000.0;
            if (dec < dec_min) {
                dec_min = dec;
            }
            if (dec > dec_max) {
                dec_max = dec;
            }
        }
    }
    if (rq > rq_max) {
        rq_max = rq;
    }

    if (diag_verbose && feed_delta > 12.5) {
        commons_log_warn("Pacing", "late feed %.2f ms frame=%d host=%.2f arrive=%.2f rq=%d", feed_delta,
                         decodeUnit->frameNumber, pts_n ? pts_d[pts_n - 1] : 0.0f,
                         recv_n ? recv_d[recv_n - 1] : 0.0f, rq);
    }

    if (now - window_start_us >= DIAG_WINDOW_MS * 1000ull) {
        summary((double) (now - window_start_us) / 1e6);
        window_start_us = now;
        window_clear();
    }
}
