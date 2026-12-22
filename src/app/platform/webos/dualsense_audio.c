#include "dualsense_audio.h"

#include "ds5_acl_tx.h"
#include "dualsense_hid.h"
#include "logging.h"

#include <opus.h>

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <webos-helpers/libhelpers.h>

/* --- libasound, loaded at runtime so the IPK does not depend on it ------------- */

typedef struct _snd_pcm snd_pcm_t;

#define SND_PCM_STREAM_PLAYBACK 0
#define SND_PCM_FORMAT_S16_LE 2
#define SND_PCM_ACCESS_RW_INTERLEAVED 3

static struct {
    bool loaded;
    int (*pcm_open)(snd_pcm_t **pcm, const char *name, int stream, int mode);
    int (*pcm_set_params)(snd_pcm_t *pcm, int format, int access, unsigned int channels, unsigned int rate,
                          int soft_resample, unsigned int latency_us);
    long (*pcm_writei)(snd_pcm_t *pcm, const void *buffer, unsigned long frames);
    int (*pcm_recover)(snd_pcm_t *pcm, int err, int silent);
    int (*pcm_drop)(snd_pcm_t *pcm);
    int (*pcm_close)(snd_pcm_t *pcm);
    const char *(*strerror)(int errnum);
} alsa;

static pthread_once_t alsa_once = PTHREAD_ONCE_INIT;

static void alsa_load(void) {
    void *lib = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
    if (lib == NULL) {
        lib = dlopen("libasound.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (lib == NULL) {
        commons_log_warn("DualSense", "libasound not available (%s): no waveform haptics or pad speaker",
                         dlerror());
        return;
    }
    alsa.pcm_open = dlsym(lib, "snd_pcm_open");
    alsa.pcm_set_params = dlsym(lib, "snd_pcm_set_params");
    alsa.pcm_writei = dlsym(lib, "snd_pcm_writei");
    alsa.pcm_recover = dlsym(lib, "snd_pcm_recover");
    alsa.pcm_drop = dlsym(lib, "snd_pcm_drop");
    alsa.pcm_close = dlsym(lib, "snd_pcm_close");
    alsa.strerror = dlsym(lib, "snd_strerror");
    alsa.loaded = alsa.pcm_open && alsa.pcm_set_params && alsa.pcm_writei && alsa.pcm_recover &&
                  alsa.pcm_drop && alsa.pcm_close && alsa.strerror;
    if (!alsa.loaded) {
        commons_log_warn("DualSense", "libasound lacks the PCM API: no waveform haptics or pad speaker");
    }
}

/* --- Timing and queue sizes ---------------------------------------------------- */

#define RATE 48000
#define CHANNELS 4
/* One Vibepollo block: 240 frames = 5 ms. */
#define PERIOD_FRAMES 240
/* ALSA buffer: the steady-state device latency. */
#define ALSA_LATENCY_US 20000

#define RING_FRAMES 19200 /* 400 ms of stereo: the Bluetooth speaker's pre-fill rides in it */

/* Haptics: short prime, tight cap (latency matters more than gaps). */
#define HAP_PRIME_FRAMES 480   /* 10 ms */
#define HAP_MAX_FRAMES 2880    /* 60 ms */
#define HAP_TARGET_FRAMES 960  /* 20 ms */
/* Speaker: jitter buffer like ProsperoLight's. */
#define SPK_PRIME_FRAMES 1920  /* 40 ms */
#define SPK_MAX_FRAMES 4800    /* 100 ms */
#define SPK_TARGET_FRAMES 1920 /* 40 ms */

/* Waveform owns the actuators until this long after its last nonzero block. */
#define HAP_ACTIVE_HOLD_MS 120
/* Close the card after this long without any block. */
#define IDLE_CLOSE_MS 1500
#define RETRY_OPEN_MS 1000

#define DS_SPEAKER_FLAG_DISCONTINUITY 0x0001u

/* Bluetooth: one report per 32 frames at 3 kHz = 10.667 ms = 512 host frames. */
#define BT_RATE 3000
#define BT_HAPTIC_FRAMES 32
#define BT_HAPTIC_BYTES (BT_HAPTIC_FRAMES * 2)
#define BT_HOST_FRAMES 512
#define BT_DECIMATE (BT_HOST_FRAMES / BT_HAPTIC_FRAMES)
#define BT_PERIOD_NS (1000000000LL * BT_HAPTIC_FRAMES / BT_RATE)
#define BT_HAPTIC_REPORT_BYTES 142
#define BT_AUDIO_REPORT_BYTES 398
#define BT_OPUS_FRAMES 480
#define BT_OPUS_BYTES 200
/* Prime two haptic reports: blocks arrive every 5 ms, reports leave every 10.67 ms. */
#define BT_PRIME_FRAMES (BT_HOST_FRAMES * 2)
#define BT_SPEAKER_HOLD_MS 80
/* The five config bytes of the 0x36 report's 0x11 packet ("audio buffer length"), as
 * punktfunk/client-webos sends them (verified on a G5). */
#define BT_AUDIO_CONFIG 64
/* Speaker reports held back before a burst starts, then sent two per tick, so the pad's FIFO
 * holds ~100 ms and rides out the link's 35-45 ms scheduling gaps (punktfunk's measurement). */
#define BT_SPEAKER_PREFILL 10
/* No speaker block for this long: the burst is over, so a short one plays what it has. */
#define BT_SPEAKER_QUIET_MS 40

/* Bluetooth output through the TV's Bluetooth service rather than hidraw. hidraw on webOS
 * takes one report at a time (~62/s), short of the pad's 93.75/s; the service queues them. */
#define BT_SEND_DATA_URI "luna://com.webos.service.bluetooth2/hid/internal/sendData"
#define LUNA_SLOTS 64
#define LUNA_MAX_INFLIGHT 8
/* A finished slot is reused only after this long, in case libhelpers still reads it. */
#define LUNA_SLOT_REUSE_MS 100
#define LUNA_PROBE_MS 500
/* The service took nothing for this long, or refused this many reports in a row: hidraw. */
#define LUNA_STALL_MS 1000
#define LUNA_FAIL_STREAK 20

typedef struct {
    int16_t buf[RING_FRAMES * 2];
    size_t head;  /* read position, frames */
    size_t count; /* queued frames */
} ring_t;

typedef struct {
    int slot;
    char device[32];
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool stop;

    ring_t hap;
    ring_t spk;
    bool hap_primed;
    bool spk_primed;

    bool hap_have_seq;
    uint32_t hap_seq;
    uint64_t hap_last_nonzero_ms;

    uint64_t speaker_owner;
    bool spk_have_gen;
    uint32_t spk_gen;
    bool spk_have_seq;
    uint32_t spk_seq;

    uint64_t last_push_ms;
    uint64_t retry_after_ms;
    uint64_t spk_last_nonzero_ms;
    uint64_t spk_last_rx_ms;

    /* Bluetooth only. */
    bool bluetooth;
    int bt_fd;
    OpusEncoder *opus; /* NULL: the pad takes haptic reports but not audio ones */
    uint8_t bt_seq;
    uint8_t bt_audio_seq;
    char bt_addr[18];  /* aa:bb:cc:dd:ee:ff, from the hidraw node */
    bool luna;         /* reports go through the Bluetooth service */
    uint64_t luna_busy_since_ms;
    uint32_t luna_seen_ok, luna_seen_failed, luna_fail_streak;
    bool luna_refusal_logged;
    char luna_payload[2048];

    /* Counters, logged when the card closes. */
    uint32_t hap_rx, spk_rx, dropped, trimmed, xruns, busy, sent, caught_up, waited;
    /* Speaker diagnostics: blocks the network lost (sequence jumps), lane restarts, and our
     * estimate of the pad's FIFO in reports (sent minus played): its low point and how many
     * times it would have run dry (each one a cut). */
    uint32_t spk_gaps, spk_restarts, pad_starved;
    int pad_fifo, pad_fifo_min;
} ds_audio_t;

static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static ds_audio_t *registry[DUALSENSE_AUDIO_MAX_SLOTS];
static uint64_t owner_counter;

/* Optional root raw-ACL forwarder. It holds one connection template, so it is only
 * used while exactly one Bluetooth pad is attached. Guarded by registry_lock. */
static ds5_acl_tx_t *acl_tx;
static int bt_pads;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000u + (uint64_t) ts.tv_nsec / 1000000u;
}

/* --- Ring ---------------------------------------------------------------------- */

static void ring_clear(ring_t *r) {
    r->head = 0;
    r->count = 0;
}

static void ring_drop(ring_t *r, size_t frames) {
    if (frames > r->count) {
        frames = r->count;
    }
    r->head = (r->head + frames) % RING_FRAMES;
    r->count -= frames;
}

/* Appends stereo frames; the oldest are dropped when full. Returns frames dropped. */
static size_t ring_push(ring_t *r, const uint8_t *pcm, size_t frames) {
    size_t dropped = 0;
    if (frames > RING_FRAMES) {
        pcm += (frames - RING_FRAMES) * 4;
        dropped += frames - RING_FRAMES;
        frames = RING_FRAMES;
    }
    if (r->count + frames > RING_FRAMES) {
        size_t over = r->count + frames - RING_FRAMES;
        ring_drop(r, over);
        dropped += over;
    }
    size_t tail = (r->head + r->count) % RING_FRAMES;
    size_t first = RING_FRAMES - tail;
    if (first > frames) {
        first = frames;
    }
    memcpy(&r->buf[tail * 2], pcm, first * 4);
    if (frames > first) {
        memcpy(&r->buf[0], pcm + first * 4, (frames - first) * 4);
    }
    r->count += frames;
    return dropped;
}

/* Copies up to frames stereo frames into channels (ch, ch+1) of a 4-channel buffer. */
static size_t ring_pull_into(ring_t *r, int16_t *out4, size_t frames, int ch) {
    size_t n = frames < r->count ? frames : r->count;
    for (size_t i = 0; i < n; i++) {
        size_t pos = ((r->head + i) % RING_FRAMES) * 2;
        out4[i * CHANNELS + ch] = r->buf[pos];
        out4[i * CHANNELS + ch + 1] = r->buf[pos + 1];
    }
    ring_drop(r, n);
    return n;
}

static bool pcm_has_signal(const uint8_t *pcm, size_t frames) {
    for (size_t i = 0; i < frames * 4; i++) {
        if (pcm[i] != 0) {
            return true;
        }
    }
    return false;
}

/* --- Card lookup ---------------------------------------------------------------- */

/* Resolves a sysfs device link and walks up to the USB device (the dir with idVendor). */
static bool usb_device_of(const char *sys_link, char *out, size_t out_len) {
    char path[PATH_MAX];
    if (realpath(sys_link, path) == NULL) {
        return false;
    }
    for (;;) {
        char probe[PATH_MAX + 16];
        snprintf(probe, sizeof(probe), "%s/idVendor", path);
        if (access(probe, R_OK) == 0) {
            snprintf(out, out_len, "%s", path);
            return true;
        }
        char *slash = strrchr(path, '/');
        if (slash == NULL || slash == path) {
            return false;
        }
        *slash = '\0';
    }
}

static bool card_is_dualsense(int card) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/asound/card%d/usbid", card);
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    char id[16] = {0};
    bool ok = fgets(id, sizeof(id), f) != NULL;
    fclose(f);
    return ok && (strncmp(id, "054c:0ce6", 9) == 0 || strncmp(id, "054c:0df2", 9) == 0);
}

/* The ALSA card on the same USB device as hidraw_path, or -1. */
static int find_card(const char *hidraw_path) {
    char pad_usb[PATH_MAX] = {0};
    const char *node = hidraw_path != NULL ? strrchr(hidraw_path, '/') : NULL;
    if (node != NULL) {
        char link[96];
        snprintf(link, sizeof(link), "/sys/class/hidraw/%s/device", node + 1);
        if (!usb_device_of(link, pad_usb, sizeof(pad_usb))) {
            pad_usb[0] = '\0';
        }
    }

    int only_ds_card = -1, ds_cards = 0;
    for (int card = 0; card < 32; card++) {
        if (!card_is_dualsense(card)) {
            continue;
        }
        ds_cards++;
        only_ds_card = card;
        if (pad_usb[0] != '\0') {
            char link[64], card_usb[PATH_MAX];
            snprintf(link, sizeof(link), "/sys/class/sound/card%d/device", card);
            if (usb_device_of(link, card_usb, sizeof(card_usb)) && strcmp(card_usb, pad_usb) == 0) {
                return card;
            }
        }
    }
    /* sysfs unreadable in the jail: one DualSense card can only be this pad's. */
    if (ds_cards == 1 && pad_usb[0] == '\0') {
        return only_ds_card;
    }
    if (ds_cards == 0) {
        commons_log_info("DualSense", "No DualSense sound card in /proc/asound");
    } else {
        commons_log_warn("DualSense", "%d DualSense sound cards, none matched %s", ds_cards,
                         hidraw_path != NULL ? hidraw_path : "(no hidraw)");
    }
    return -1;
}

static snd_pcm_t *pcm_open(const char *device, bool quiet) {
    snd_pcm_t *pcm = NULL;
    int err = alsa.pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        if (!quiet) {
            commons_log_warn("DualSense", "Cannot open %s: %s", device, alsa.strerror(err));
        }
        return NULL;
    }
    err = alsa.pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, CHANNELS, RATE, 0,
                              ALSA_LATENCY_US);
    if (err < 0) {
        if (!quiet) {
            commons_log_warn("DualSense", "%s rejects 4ch 48 kHz S16LE: %s", device, alsa.strerror(err));
        }
        alsa.pcm_close(pcm);
        return NULL;
    }
    return pcm;
}

/* --- Writer thread --------------------------------------------------------------- */

/* Fills one 4-channel period from the queues. Called with dev->lock held. */
static void fill_period(ds_audio_t *dev, int16_t *out4) {
    memset(out4, 0, PERIOD_FRAMES * CHANNELS * sizeof(int16_t));

    if (dev->hap.count > HAP_MAX_FRAMES) {
        ring_drop(&dev->hap, dev->hap.count - HAP_TARGET_FRAMES);
        dev->trimmed++;
    }
    if (!dev->hap_primed && dev->hap.count >= HAP_PRIME_FRAMES) {
        dev->hap_primed = true;
    }
    if (dev->hap_primed) {
        ring_pull_into(&dev->hap, out4, PERIOD_FRAMES, 2);
        if (dev->hap.count == 0) {
            dev->hap_primed = false;
        }
    }

    if (dev->spk.count > SPK_MAX_FRAMES) {
        ring_drop(&dev->spk, dev->spk.count - SPK_TARGET_FRAMES);
        dev->trimmed++;
    }
    if (!dev->spk_primed && dev->spk.count >= SPK_PRIME_FRAMES) {
        dev->spk_primed = true;
    }
    if (dev->spk_primed) {
        ring_pull_into(&dev->spk, out4, PERIOD_FRAMES, 0);
        if (dev->spk.count == 0) {
            dev->spk_primed = false;
        }
    }
}

static void reset_streams(ds_audio_t *dev) {
    ring_clear(&dev->hap);
    ring_clear(&dev->spk);
    dev->hap_primed = false;
    dev->spk_primed = false;
    dev->hap_have_seq = false;
    dev->spk_have_seq = false;
}

static void log_counters(ds_audio_t *dev, const char *why) {
    if (dev->bluetooth) {
        /* Two short lines: the on-screen log cuts long ones off. */
        commons_log_info("DualSense", "Pad %d BT %s: spk rx %u, hap rx %u, sent %u, busy %u%s", dev->slot, why,
                         dev->spk_rx, dev->hap_rx, dev->sent, dev->busy, dev->luna ? " (service)" : " (hidraw)");
        commons_log_info("DualSense", "Pad %d BT: waited %u, catch-up %u, lost %u, restarts %u, pad FIFO min %d, "
                                      "dry %u, dropped %u", dev->slot, dev->waited, dev->caught_up, dev->spk_gaps,
                         dev->spk_restarts, dev->pad_fifo_min, dev->pad_starved, dev->dropped + dev->trimmed);
        dev->spk_gaps = dev->spk_restarts = dev->pad_starved = 0;
        dev->pad_fifo_min = dev->pad_fifo;
    } else {
        commons_log_info("DualSense", "Pad %d audio %s: haptics rx %u, speaker rx %u, dropped %u, trimmed %u, xruns %u",
                         dev->slot, why, dev->hap_rx, dev->spk_rx, dev->dropped, dev->trimmed, dev->xruns);
    }
    dev->hap_rx = dev->spk_rx = dev->dropped = dev->trimmed = dev->xruns = dev->busy = dev->sent = dev->caught_up = 0;
    dev->waited = 0;
}

static void *writer_main(void *arg) {
    ds_audio_t *dev = arg;
    snd_pcm_t *pcm = NULL;
    int16_t period[PERIOD_FRAMES * CHANNELS];

    pthread_mutex_lock(&dev->lock);
    while (!dev->stop) {
        if (pcm == NULL) {
            while (!dev->stop && dev->hap.count == 0 && dev->spk.count == 0) {
                pthread_cond_wait(&dev->cond, &dev->lock);
            }
            if (dev->stop) {
                break;
            }
            if (now_ms() < dev->retry_after_ms) {
                reset_streams(dev);
                continue;
            }
            pthread_mutex_unlock(&dev->lock);
            pcm = pcm_open(dev->device, false);
            pthread_mutex_lock(&dev->lock);
            if (pcm == NULL) {
                dev->retry_after_ms = now_ms() + RETRY_OPEN_MS;
                reset_streams(dev);
                continue;
            }
            commons_log_info("DualSense", "Pad %d audio started on %s", dev->slot, dev->device);
        }

        if (now_ms() - dev->last_push_ms > IDLE_CLOSE_MS && dev->hap.count == 0 && dev->spk.count == 0) {
            pthread_mutex_unlock(&dev->lock);
            alsa.pcm_drop(pcm);
            alsa.pcm_close(pcm);
            pcm = NULL;
            pthread_mutex_lock(&dev->lock);
            reset_streams(dev);
            log_counters(dev, "idle");
            continue;
        }

        fill_period(dev, period);
        pthread_mutex_unlock(&dev->lock);

        /* Blocks at the device rate once the ALSA buffer is full: this is the clock. */
        long n = alsa.pcm_writei(pcm, period, PERIOD_FRAMES);
        bool failed = false;
        if (n < 0) {
            if (alsa.pcm_recover(pcm, (int) n, 1) < 0) {
                commons_log_warn("DualSense", "Pad %d audio write failed: %s", dev->slot, alsa.strerror((int) n));
                alsa.pcm_close(pcm);
                pcm = NULL;
                failed = true;
            }
        }

        pthread_mutex_lock(&dev->lock);
        if (n < 0) {
            dev->xruns++;
        }
        if (failed) {
            dev->retry_after_ms = now_ms() + RETRY_OPEN_MS;
            reset_streams(dev);
        }
    }
    pthread_mutex_unlock(&dev->lock);

    if (pcm != NULL) {
        alsa.pcm_drop(pcm);
        alsa.pcm_close(pcm);
    }
    return NULL;
}

/* --- Bluetooth ---------------------------------------------------------------------
 *
 * Report layouts follow SAxense by Sdore (Egor Vorontsov), https://github.com/egormanga/SAxense
 * (0x32), and Nonary/moonlight-qt's DualSenseBtAudio (0x36), from
 * https://github.com/mrFunkill/decky-dualsense-wired/blob/main/research/FINDINGS.md. Written
 * anew here from those descriptions; the CRC is dualsense_bt_crc32().
 */

/* Copies up to frames stereo frames into a stereo buffer; the rest stays as it was. */
static size_t ring_pull_stereo(ring_t *r, int16_t *out2, size_t frames) {
    size_t n = frames < r->count ? frames : r->count;
    for (size_t i = 0; i < n; i++) {
        size_t pos = ((r->head + i) % RING_FRAMES) * 2;
        out2[i * 2] = r->buf[pos];
        out2[i * 2 + 1] = r->buf[pos + 1];
    }
    ring_drop(r, n);
    return n;
}

/* 512 frames of 48 kHz S16 stereo -> 32 frames of 3 kHz S8 stereo, averaging each 16. */
static void bt_decimate(const int16_t *in2, uint8_t *out) {
    for (int i = 0; i < BT_HAPTIC_FRAMES; i++) {
        for (int ch = 0; ch < 2; ch++) {
            int32_t sum = 0;
            for (int k = 0; k < BT_DECIMATE; k++) {
                sum += in2[(i * BT_DECIMATE + k) * 2 + ch];
            }
            int32_t v = (sum / BT_DECIMATE + 128) >> 8;
            if (v > 127) {
                v = 127;
            } else if (v < -128) {
                v = -128;
            }
            out[i * 2 + ch] = (uint8_t) (int8_t) v;
        }
    }
}

/* 0x32: packet 0x11 (7 bytes, audio config + counter), packet 0x12 (64 actuator bytes). */
static void bt_haptic_report(ds_audio_t *dev, const uint8_t *samples, uint8_t *report) {
    memset(report, 0, BT_HAPTIC_REPORT_BYTES);
    uint8_t seq = dev->bt_seq;
    dev->bt_seq = (uint8_t) (dev->bt_seq + 1);
    report[0] = 0x32;
    /* SAxense leaves the header sequence at 0; with speaker audio in use it has to follow
     * the 0x36 reports, which share one audio-session sequence (as Nonary's client does). */
    report[1] = dev->opus != NULL ? (uint8_t) ((seq & 0x0F) << 4) : 0;
    report[2] = 0x91;
    report[3] = 7;
    report[4] = 0xfe;
    report[9] = 0xff;
    report[10] = seq;
    report[11] = 0x92;
    report[12] = BT_HAPTIC_BYTES;
    memcpy(report + 13, samples, BT_HAPTIC_BYTES);
    dualsense_bt_seal(report, BT_HAPTIC_REPORT_BYTES);
}

/* 512 host frames -> one 480-frame Opus frame (200 bytes, CBR). The pad plays its speaker
 * at 45 kHz: it consumes 93.75 reports/s, 480 samples each (research FINDINGS.md). The
 * speaker is mono, so both channels carry the L+R mix whichever one it plays. */
static bool bt_encode_speaker(ds_audio_t *dev, const int16_t *speaker512, uint8_t *encoded) {
    int16_t pcm[BT_OPUS_FRAMES * 2];
    /* One steady step of 512/480 host frames per output sample, so the step across report
     * boundaries matches the one inside. Stretching each report to touch both its ends (the
     * old 511/479 step) put a timing kink at every boundary, 94 times a second, heard as a
     * rough, broken sound. The last output sample sits at host frame 510.93: 511 is enough. */
    for (int i = 0; i < BT_OPUS_FRAMES; i++) {
        int num = i * BT_HOST_FRAMES;
        int idx = num / BT_OPUS_FRAMES;
        int frac = num % BT_OPUS_FRAMES;
        int next = idx + 1 < BT_HOST_FRAMES ? idx + 1 : BT_HOST_FRAMES - 1;
        int a = speaker512[idx * 2] + speaker512[idx * 2 + 1];
        int b = speaker512[next * 2] + speaker512[next * 2 + 1];
        int mono = (a * (BT_OPUS_FRAMES - frac) + b * frac) / (2 * BT_OPUS_FRAMES);
        pcm[i * 2] = pcm[i * 2 + 1] = (int16_t) mono;
    }
    /* CBR lands on 200 bytes by itself; a short frame is padded, a failed one stays zero. */
    memset(encoded, 0, BT_OPUS_BYTES);
    return opus_encode(dev->opus, pcm, BT_OPUS_FRAMES, encoded, BT_OPUS_BYTES) > 0;
}

/* Packet 0x11: fe, five audio config bytes, nn counting audio reports. */
static size_t bt_put_stream_header(ds_audio_t *dev, uint8_t *report, size_t off) {
    report[off++] = 0x91;
    report[off++] = 7;
    report[off++] = 0xfe;
    for (int i = 0; i < 5; i++) {
        report[off++] = BT_AUDIO_CONFIG;
    }
    report[off++] = dev->bt_audio_seq++;
    return off;
}

static void bt_put_report_header(ds_audio_t *dev, uint8_t *report, uint8_t id) {
    report[0] = id;
    report[1] = (uint8_t) ((dev->bt_seq & 0x0F) << 4);
    dev->bt_seq = (uint8_t) (dev->bt_seq + 1);
}

/* 0x36: stream header, settings (speaker volume and path only), actuator packet, one Opus
 * frame. This is what DSX and punktfunk stream at 93.75/s while sound plays. */
static void bt_build_single(ds_audio_t *dev, const uint8_t *haptics, const uint8_t *opus, uint8_t *report) {
    memset(report, 0, BT_AUDIO_REPORT_BYTES);
    bt_put_report_header(dev, report, 0x36);
    size_t off = bt_put_stream_header(dev, report, 2);
    report[off++] = 0x90;
    report[off++] = 63;
    /* Audio-related flags only; triggers and LEDs stay with the 0x31 reports. */
    report[off + 0] = 0xa0;  /* valid: speaker volume, audio control */
    report[off + 1] = 0x80;  /* valid: audio control 2 */
    report[off + 5] = 0x64;  /* speaker volume (the pad honours 0x3d..0x64) */
    report[off + 7] = 0x30;  /* audio control: speaker path */
    report[off + 37] = 0x02; /* speaker preamp gain */
    off += 63;
    report[off++] = 0x92;
    report[off++] = BT_HAPTIC_BYTES;
    memcpy(report + off, haptics, BT_HAPTIC_BYTES);
    off += BT_HAPTIC_BYTES;
    report[off++] = 0x93;
    report[off++] = BT_OPUS_BYTES;
    memcpy(report + off, opus, BT_OPUS_BYTES);
    dualsense_bt_seal(report, BT_AUDIO_REPORT_BYTES);
}

/* Silent 0x36 for the attach probe; it also sets speaker volume and path. */
static bool bt_audio_report(ds_audio_t *dev, const int16_t *speaker512, const uint8_t *samples,
                            uint8_t *report) {
    uint8_t haptics[BT_HAPTIC_BYTES];
    uint8_t opus[BT_OPUS_BYTES];
    memset(haptics, 0, sizeof(haptics));
    if (samples != NULL) {
        memcpy(haptics, samples, BT_HAPTIC_BYTES);
    }
    if (!bt_encode_speaker(dev, speaker512, opus)) {
        return false;
    }
    bt_build_single(dev, haptics, opus, report);
    return true;
}

typedef enum {
    BT_SENT,
    BT_BUSY,  /* the stack still holds earlier reports */
    BT_FAILED,
} bt_result_t;

/* --- Bluetooth service transport ---------------------------------------------------
 *
 * com.webos.service.bluetooth2/hid/internal/sendData takes {"address", "reportData": [bytes]}
 * (no reportId key: the first byte is the id; the schema is strict). Calls are asynchronous:
 * a slot stays in flight until its reply, and a refusal arrives in the reply. Slots are
 * process-wide and never freed, so a reply that comes after its pad detached is harmless.
 */

enum {
    LUNA_FREE,
    LUNA_INFLIGHT,
    LUNA_DONE_OK,
    LUNA_DONE_FAILED,
};

typedef struct {
    union {
        HContext ctx;
        unsigned char placeholder[128]; /* as lunasynccall.c: room for libhelpers' own fields */
    } base;
    atomic_int state;
    _Atomic uint64_t done_ms;
} luna_slot_t;

static luna_slot_t luna_slots[LUNA_SLOTS];
static atomic_int luna_inflight;
static atomic_uint luna_ok_count, luna_failed_count;
static pthread_mutex_t luna_error_lock = PTHREAD_MUTEX_INITIALIZER;
static char luna_last_error[192];

static bool luna_reply_ok(const char *msg) {
    const char *p = msg != NULL ? strstr(msg, "\"returnValue\"") : NULL;
    if (p == NULL) {
        return false;
    }
    p += strlen("\"returnValue\"");
    while (*p == ' ' || *p == ':' || *p == '\t') {
        p++;
    }
    return strncmp(p, "true", 4) == 0;
}

static bool luna_reply(LSHandle *sh, LSMessage *reply, void *ctx) {
    (void) sh;
    luna_slot_t *slot = ctx;
    const char *msg = HLunaServiceMessage(reply);
    bool ok = luna_reply_ok(msg);
    if (ok) {
        atomic_fetch_add(&luna_ok_count, 1);
    } else {
        atomic_fetch_add(&luna_failed_count, 1);
        pthread_mutex_lock(&luna_error_lock);
        snprintf(luna_last_error, sizeof(luna_last_error), "%s", msg != NULL ? msg : "(no reply)");
        pthread_mutex_unlock(&luna_error_lock);
    }
    atomic_store(&slot->done_ms, now_ms());
    atomic_store(&slot->state, ok ? LUNA_DONE_OK : LUNA_DONE_FAILED);
    atomic_fetch_sub(&luna_inflight, 1);
    return true;
}

static luna_slot_t *luna_acquire(void) {
    uint64_t now = now_ms();
    for (int i = 0; i < LUNA_SLOTS; i++) {
        luna_slot_t *slot = &luna_slots[i];
        int state = atomic_load(&slot->state);
        if (state == LUNA_INFLIGHT) {
            continue;
        }
        if (state != LUNA_FREE && now - atomic_load(&slot->done_ms) < LUNA_SLOT_REUSE_MS) {
            continue;
        }
        if (atomic_compare_exchange_strong(&slot->state, &state, LUNA_INFLIGHT)) {
            return slot;
        }
    }
    return NULL;
}

/* {"address":"..","reportData":[n,n,...]} into dev->luna_payload. */
static void luna_build_payload(ds_audio_t *dev, const uint8_t *report, size_t len) {
    char *p = dev->luna_payload;
    p += sprintf(p, "{\"address\":\"%s\",\"reportData\":[", dev->bt_addr);
    for (size_t i = 0; i < len; i++) {
        unsigned v = report[i];
        if (i > 0) {
            *p++ = ',';
        }
        if (v >= 100) {
            *p++ = (char) ('0' + v / 100);
        }
        if (v >= 10) {
            *p++ = (char) ('0' + (v / 10) % 10);
        }
        *p++ = (char) ('0' + v % 10);
    }
    *p++ = ']';
    *p++ = '}';
    *p = '\0';
}

/* Starts one sendData call. NULL with *busy set: too many in flight; NULL alone: the call
 * could not be made. */
static luna_slot_t *luna_submit(ds_audio_t *dev, const uint8_t *report, size_t len, bool *busy) {
    *busy = false;
    if (atomic_load(&luna_inflight) >= LUNA_MAX_INFLIGHT) {
        *busy = true;
        return NULL;
    }
    luna_slot_t *slot = luna_acquire();
    if (slot == NULL) {
        *busy = true;
        return NULL;
    }
    luna_build_payload(dev, report, len);
    memset(&slot->base, 0, sizeof(slot->base));
    slot->base.ctx.callback = luna_reply;
    slot->base.ctx.multiple = 0;
    slot->base.ctx.pub = 1;
    atomic_fetch_add(&luna_inflight, 1);
    if (HLunaServiceCall(BT_SEND_DATA_URI, dev->luna_payload, &slot->base.ctx) != 0) {
        atomic_fetch_sub(&luna_inflight, 1);
        atomic_store(&slot->state, LUNA_FREE);
        return NULL;
    }
    return slot;
}

static void luna_fall_back(ds_audio_t *dev, const char *why) {
    dev->luna = false;
    commons_log_warn("DualSense", "Pad %d: Bluetooth service %s; audio reports go to hidraw", dev->slot, why);
}

/* Refusals arrive in replies: log the first, and leave the service after a run of them. */
static void luna_check_replies(ds_audio_t *dev) {
    uint32_t ok = atomic_load(&luna_ok_count);
    uint32_t failed = atomic_load(&luna_failed_count);
    if (failed != dev->luna_seen_failed) {
        if (!dev->luna_refusal_logged) {
            dev->luna_refusal_logged = true;
            pthread_mutex_lock(&luna_error_lock);
            commons_log_warn("DualSense", "Pad %d: Bluetooth service refused a report: %s", dev->slot,
                             luna_last_error);
            pthread_mutex_unlock(&luna_error_lock);
        }
        dev->luna_fail_streak = ok == dev->luna_seen_ok ? dev->luna_fail_streak + (failed - dev->luna_seen_failed)
                                                        : 0;
        if (dev->luna_fail_streak >= LUNA_FAIL_STREAK) {
            luna_fall_back(dev, "refuses the reports");
        }
    } else if (ok != dev->luna_seen_ok) {
        dev->luna_fail_streak = 0;
    }
    dev->luna_seen_ok = ok;
    dev->luna_seen_failed = failed;
}

/* Sends one report through the service and waits for its reply (attach only). */
static bool luna_probe(ds_audio_t *dev, const uint8_t *report, size_t len) {
    bool busy = false;
    luna_slot_t *slot = luna_submit(dev, report, len, &busy);
    if (slot == NULL) {
        commons_log_info("DualSense", "Pad %d: Bluetooth service %s", dev->slot,
                         busy ? "busy at attach" : "call failed (no Luna bus)");
        return false;
    }
    for (int waited = 0; waited < LUNA_PROBE_MS; waited += 2) {
        int state = atomic_load(&slot->state);
        if (state == LUNA_DONE_OK) {
            dev->luna_seen_ok = atomic_load(&luna_ok_count);
            dev->luna_seen_failed = atomic_load(&luna_failed_count);
            return true;
        }
        if (state == LUNA_DONE_FAILED) {
            pthread_mutex_lock(&luna_error_lock);
            commons_log_info("DualSense", "Pad %d: Bluetooth service refused the probe: %s", dev->slot,
                             luna_last_error);
            pthread_mutex_unlock(&luna_error_lock);
            return false;
        }
        usleep(2000);
    }
    commons_log_info("DualSense", "Pad %d: Bluetooth service did not answer the probe", dev->slot);
    return false;
}

/* The pad's address from its hidraw node (HIDIOCGRAWUNIQ), as the Bluetooth service names it. */
static bool bt_read_address(int fd, char *out, size_t out_len) {
    char raw[64];
    memset(raw, 0, sizeof(raw));
    unsigned long req = (2UL << 30) | ((unsigned long) sizeof(raw) << 16) | ((unsigned long) 'H' << 8) | 0x08UL;
    if (ioctl(fd, req, raw) < 0) {
        return false;
    }
    char hex[12];
    int n = 0;
    for (const char *p = raw; *p != '\0' && n < 12; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'F') {
            c = (char) (c - 'A' + 'a');
        }
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
            hex[n++] = c;
        }
    }
    if (n != 12 || out_len < 18) {
        return false;
    }
    snprintf(out, out_len, "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c", hex[0], hex[1], hex[2], hex[3], hex[4], hex[5],
             hex[6], hex[7], hex[8], hex[9], hex[10], hex[11]);
    return true;
}

static bt_result_t bt_send(ds_audio_t *dev, const uint8_t *report, size_t len, int wait_ms) {
    pthread_mutex_lock(&registry_lock);
    ds5_acl_tx_t *acl = bt_pads == 1 ? acl_tx : NULL;
    int rc = acl != NULL ? ds5_acl_tx_send(acl, report, len) : DS5_ACL_TX_HIDRAW;
    pthread_mutex_unlock(&registry_lock);
    if (rc == DS5_ACL_TX_SENT) {
        return BT_SENT;
    }
    if (rc == DS5_ACL_TX_DROP) {
        return BT_BUSY;
    }
    if (dev->luna) {
        bool busy = false;
        if (luna_submit(dev, report, len, &busy) != NULL) {
            dev->luna_busy_since_ms = 0;
            return BT_SENT;
        }
        if (busy) {
            uint64_t now = now_ms();
            if (dev->luna_busy_since_ms == 0) {
                dev->luna_busy_since_ms = now;
            } else if (now - dev->luna_busy_since_ms >= LUNA_STALL_MS) {
                luna_fall_back(dev, "stopped answering");
            }
            return BT_BUSY;
        }
        luna_fall_back(dev, "call failed");
    }
    ssize_t n = write(dev->bt_fd, report, len);
    if (n < 0 && errno == EAGAIN && wait_ms > 0) {
        struct pollfd p = {.fd = dev->bt_fd, .events = POLLOUT};
        if (poll(&p, 1, wait_ms) > 0) {
            n = write(dev->bt_fd, report, len);
        }
    }
    if (n == (ssize_t) len) {
        return BT_SENT;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
        return BT_BUSY;
    }
    commons_log_warn("DualSense", "Pad %d Bluetooth report 0x%02x write failed: %s", dev->slot, report[0],
                     n < 0 ? strerror(errno) : "short write");
    return BT_FAILED;
}

static int64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* Speaker reports for one tick: base (1, or 2 while the pre-fill drains), plus up to two for
 * ticks that slipped by. Each extra needs a whole report of real audio beyond those already
 * counted, so a catch-up never carries silence (punktfunk's reports_for_tick). */
static int bt_reports_for_tick(int base, int skipped, size_t queued) {
    int n = base;
    for (int i = 0; i < skipped && i < 2; i++) {
        if (queued < (size_t) (n + 1) * BT_HOST_FRAMES) {
            break;
        }
        n++;
    }
    return n;
}

/* Pulls one report's actuator frames (zeros unless an effect is primed). Lock held. */
static void bt_pull_haptics(ds_audio_t *dev, bool hap_live, int16_t *host, uint8_t *samples) {
    memset(samples, 0, BT_HAPTIC_BYTES);
    if (hap_live && dev->hap_primed) {
        /* Stays primed for the whole effect: a short underrun plays as silence rather than
         * waiting for a fresh prime. */
        memset(host, 0, BT_HOST_FRAMES * 2 * sizeof(int16_t));
        ring_pull_stereo(&dev->hap, host, BT_HOST_FRAMES);
        bt_decimate(host, samples);
    }
}

static void *writer_bt_main(void *arg) {
    ds_audio_t *dev = arg;
    /* The tick shares a small SoC with video decode; a refusal is harmless. */
    if (setpriority(PRIO_PROCESS, 0, -10) != 0) {
        commons_log_debug("DualSense", "Pad %d: audio thread priority unchanged (%s)", dev->slot, strerror(errno));
    }
    bool active = false, haptics_on = false;
    /* The speaker lane: on while blocks keep coming, live once its pre-fill went out. */
    bool spk_was_on = false, spk_live = false;
    int prefill_left = 0;
    /* Speaker reports skipped because the host's blocks were late; repaid as they arrive. */
    int spk_owed = 0;
    bool pad_playing = false; /* the pad got its first report of this burst */
    uint64_t last_log_ms = 0;
    int64_t next_tick = 0;
    int16_t host[BT_HOST_FRAMES * 2];
    int16_t speaker[BT_HOST_FRAMES * 2];
    uint8_t samples[BT_HAPTIC_BYTES];
    uint8_t opus[BT_OPUS_BYTES];
    uint8_t report[BT_HAPTIC_REPORT_BYTES];
    /* An encoded 0x36 the stack did not take. It goes before anything newer: every frame,
     * silence included, comes from one encoder, and the pad's decoder predicts from the last. */
    uint8_t pending[BT_AUDIO_REPORT_BYTES];
    bool have_pending = false;

    pthread_mutex_lock(&dev->lock);
    while (!dev->stop) {
        if (!active) {
            have_pending = false;
            spk_was_on = spk_live = false;
            prefill_left = 0;
            spk_owed = 0;
            while (!dev->stop && dev->hap.count == 0 && dev->spk.count == 0) {
                pthread_cond_wait(&dev->cond, &dev->lock);
            }
            if (dev->stop) {
                break;
            }
            if (now_ms() < dev->retry_after_ms) {
                reset_streams(dev);
                continue;
            }
            active = true;
            last_log_ms = now_ms();
            next_tick = mono_ns();
            commons_log_info("DualSense", "Pad %d Bluetooth audio started", dev->slot);
        }

        int64_t now_ns = mono_ns();
        if (now_ns < next_tick) {
            /* The cond uses CLOCK_MONOTONIC (see start_device). */
            struct timespec deadline = {.tv_sec = (time_t) (next_tick / 1000000000LL),
                                        .tv_nsec = (long) (next_tick % 1000000000LL)};
            pthread_cond_timedwait(&dev->cond, &dev->lock, &deadline);
            continue;
        }
        /* Whole periods from the last tick hold the pad's phase, and landing in the future
         * keeps an overrun from firing again at once. Ticks that slipped by are counted and
         * repaid from real audio. */
        int skipped = -1;
        while (next_tick <= now_ns) {
            next_tick += BT_PERIOD_NS;
            skipped++;
        }

        if (dev->luna) {
            luna_check_replies(dev);
        }

        uint64_t now = now_ms();
        bool hap_live = dev->hap_last_nonzero_ms != 0 && now - dev->hap_last_nonzero_ms <= HAP_ACTIVE_HOLD_MS;
        if (hap_live) {
            if (dev->hap.count > HAP_MAX_FRAMES) {
                ring_drop(&dev->hap, dev->hap.count - HAP_TARGET_FRAMES);
                dev->trimmed++;
            }
            if (!dev->hap_primed && (dev->hap.count >= BT_PRIME_FRAMES ||
                                    (dev->hap.count > 0 && now - dev->last_push_ms >= 10))) {
                dev->hap_primed = true;
            }
        } else {
            ring_clear(&dev->hap);
            dev->hap_primed = false;
        }

        bool spk_on = dev->opus != NULL && dev->spk_last_nonzero_ms != 0 &&
                      now - dev->spk_last_nonzero_ms <= BT_SPEAKER_HOLD_MS;
        if (spk_was_on && !spk_on) {
            ring_clear(&dev->spk);
            dev->spk_primed = false;
        }
        spk_was_on = spk_on;
        if (!spk_on) {
            spk_live = false;
            prefill_left = 0;
            spk_owed = 0;
            have_pending = false;
        } else if (!spk_live && (dev->spk.count >= BT_SPEAKER_PREFILL * BT_HOST_FRAMES ||
                                 now - dev->spk_last_rx_ms >= BT_SPEAKER_QUIET_MS)) {
            /* Pre-fill is queued (or the burst ended short of it): the next ticks send two, so
             * the surplus lands in the pad's FIFO as headroom rather than in our ring. */
            spk_live = true;
            dev->spk_primed = true;
            prefill_left = BT_SPEAKER_PREFILL - 1;
            dev->spk_restarts++;
            pad_playing = false;
            dev->pad_fifo = 0;
            dev->pad_fifo_min = 0;
        }

        int base = 1, reports = 0;
        if (!spk_live) {
            pad_playing = false;
        } else if (pad_playing) {
            /* The pad played one report per elapsed period since the last tick. */
            dev->pad_fifo -= 1 + skipped;
            if (dev->pad_fifo < 0) {
                dev->pad_starved++;
                dev->pad_fifo = 0;
            }
            if (dev->pad_fifo < dev->pad_fifo_min) {
                dev->pad_fifo_min = dev->pad_fifo;
            }
        }
        if (spk_live) {
            size_t queued = dev->spk.count;
            /* Two per tick only while the pre-fill drains. Later depth is clock drift, not
             * backlog, and the ring's cap absorbs it. */
            if (prefill_left > 0 && queued >= 2 * BT_HOST_FRAMES) {
                prefill_left--;
                base = 2;
            }
            bool burst_on = now - dev->spk_last_rx_ms < BT_SPEAKER_QUIET_MS;
            if (!have_pending && queued < BT_HOST_FRAMES && burst_on) {
                /* The host's next blocks are late (they come every 5 ms, a report takes 10.67):
                 * a report now would carry a run of zeros the pad plays as a click. Send none
                 * and let the pad's FIFO (the pre-fill) play on; the report is owed and goes
                 * out as an extra once the blocks arrive. */
                if (spk_owed < BT_SPEAKER_PREFILL) {
                    spk_owed++;
                }
                dev->waited++;
            } else {
                reports = bt_reports_for_tick(base, skipped + spk_owed, queued);
            }
        }

        bool was_haptics = haptics_on;
        haptics_on = hap_live;
        active = hap_live || spk_on;

        bt_result_t result = BT_SENT;
        if (spk_live) {
            for (int i = 0; i < reports && result == BT_SENT; i++) {
                bool fresh = !have_pending;
                if (fresh) {
                    bt_pull_haptics(dev, hap_live, host, samples);
                    memset(speaker, 0, sizeof(speaker));
                    ring_pull_stereo(&dev->spk, speaker, BT_HOST_FRAMES);
                }
                pthread_mutex_unlock(&dev->lock);
                if (fresh) {
                    bt_encode_speaker(dev, speaker, opus);
                    bt_build_single(dev, samples, opus, pending);
                    have_pending = true;
                }
                result = bt_send(dev, pending, BT_AUDIO_REPORT_BYTES, 3);
                pthread_mutex_lock(&dev->lock);
                if (result == BT_SENT) {
                    have_pending = false;
                    dev->sent++;
                    dev->pad_fifo++;
                    pad_playing = true;
                    if (i >= base) {
                        dev->caught_up++;
                        if (spk_owed > 0) {
                            spk_owed--;
                        }
                    }
                } else if (result == BT_BUSY) {
                    dev->busy++; /* kept: it goes first next tick */
                }
            }
        } else if (hap_live || was_haptics) {
            /* Haptics only, the speaker's pre-fill, or the silent report after an effect ends:
             * 0x32. */
            bt_pull_haptics(dev, hap_live, host, samples);
            pthread_mutex_unlock(&dev->lock);
            bt_haptic_report(dev, samples, report);
            result = bt_send(dev, report, BT_HAPTIC_REPORT_BYTES, 3);
            pthread_mutex_lock(&dev->lock);
            if (result == BT_SENT) {
                dev->sent++;
            } else if (result == BT_BUSY) {
                dev->busy++;
            }
        }

        if (result == BT_FAILED) {
            /* The pad went away; detach follows from SDL's removal event. */
            reset_streams(dev);
            dev->retry_after_ms = now_ms() + RETRY_OPEN_MS;
            active = false;
            haptics_on = false;
            continue;
        }
        if (!active) {
            log_counters(dev, "idle");
        } else if (now - last_log_ms >= 10000) {
            /* Long bursts (a game that keeps the speaker on) would otherwise log nothing. */
            log_counters(dev, "running");
            last_log_ms = now;
        }
    }
    pthread_mutex_unlock(&dev->lock);
    return NULL;
}

static OpusEncoder *bt_opus_create(void) {
    int err = 0;
    /* punktfunk's settings, verified on a G5: Audio, 160 kbps CBR, complexity 0. */
    OpusEncoder *enc = opus_encoder_create(RATE, 2, OPUS_APPLICATION_AUDIO, &err);
    if (err != OPUS_OK || enc == NULL) {
        return NULL;
    }
    if (opus_encoder_ctl(enc, OPUS_SET_BITRATE(160000)) != OPUS_OK ||
        opus_encoder_ctl(enc, OPUS_SET_VBR(0)) != OPUS_OK ||
        opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(0)) != OPUS_OK) {
        opus_encoder_destroy(enc);
        return NULL;
    }
    return enc;
}

static bool bt_probe_write(ds_audio_t *dev, const uint8_t *report, size_t len) {
    for (int attempt = 0; attempt < 5; attempt++) {
        ssize_t n = write(dev->bt_fd, report, len);
        if (n == (ssize_t) len) {
            return true;
        }
        if (n >= 0 || (errno != EAGAIN && errno != EINTR)) {
            commons_log_warn("DualSense", "Pad %d rejects Bluetooth report 0x%02x (%u bytes): %s", dev->slot,
                             report[0], (unsigned) len, n < 0 ? strerror(errno) : "short write");
            return false;
        }
        struct pollfd p = {.fd = dev->bt_fd, .events = POLLOUT};
        poll(&p, 1, 40);
    }
    return false;
}

/* Picks the transport with one silent report: the Bluetooth service when it takes it, else
 * hidraw. With an encoder that report is a 0x36, which also sets the speaker volume and path;
 * some HID stacks take the 142-byte haptic report but not the audio one. */
static void bt_probe_reports(ds_audio_t *dev) {
    int16_t silence[BT_HOST_FRAMES * 2];
    uint8_t report[BT_AUDIO_REPORT_BYTES];
    uint8_t zeros[BT_HAPTIC_BYTES];
    memset(silence, 0, sizeof(silence));
    memset(zeros, 0, sizeof(zeros));
    size_t len = BT_HAPTIC_REPORT_BYTES;
    if (dev->opus != NULL && bt_audio_report(dev, silence, NULL, report)) {
        len = BT_AUDIO_REPORT_BYTES;
    } else {
        bt_haptic_report(dev, zeros, report);
    }

    if (dev->bt_addr[0] != '\0' && luna_probe(dev, report, len)) {
        dev->luna = true;
        return;
    }
    if (len == BT_AUDIO_REPORT_BYTES && !bt_probe_write(dev, report, len)) {
        opus_encoder_destroy(dev->opus);
        dev->opus = NULL;
    }
}

/* --- Public API ---------------------------------------------------------------- */

static void free_device(ds_audio_t *dev) {
    if (dev->opus != NULL) {
        opus_encoder_destroy(dev->opus);
    }
    if (dev->bt_fd >= 0) {
        close(dev->bt_fd);
    }
    free(dev);
}

static bool start_device(ds_audio_t *dev, void *(*main_fn)(void *)) {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_mutex_init(&dev->lock, NULL);
    pthread_cond_init(&dev->cond, &attr);
    pthread_condattr_destroy(&attr);
    if (pthread_create(&dev->thread, NULL, main_fn, dev) != 0) {
        pthread_cond_destroy(&dev->cond);
        pthread_mutex_destroy(&dev->lock);
        return false;
    }
    pthread_mutex_lock(&registry_lock);
    registry[dev->slot] = dev;
    if (dev->bluetooth && bt_pads++ == 0 && acl_tx == NULL) {
        /* Inert unless the root ds5_txd daemon publishes its template. */
        acl_tx = ds5_acl_tx_start(0, NULL, NULL);
    }
    pthread_mutex_unlock(&registry_lock);
    return true;
}

static bool attach_bluetooth(int slot, int bt_fd) {
    ds_audio_t *dev = calloc(1, sizeof(*dev));
    if (dev == NULL) {
        close(bt_fd);
        return false;
    }
    dev->slot = slot;
    dev->bluetooth = true;
    dev->bt_fd = bt_fd;
    snprintf(dev->device, sizeof(dev->device), "bluetooth");
    dev->opus = bt_opus_create();
    if (dev->opus == NULL) {
        commons_log_warn("DualSense", "Pad %d: no Opus encoder, speaker audio stays off", slot);
    }
    if (!bt_read_address(bt_fd, dev->bt_addr, sizeof(dev->bt_addr))) {
        dev->bt_addr[0] = '\0';
    }
    bt_probe_reports(dev);
    if (!start_device(dev, writer_bt_main)) {
        free_device(dev);
        return false;
    }
    commons_log_info("DualSense", "Pad %d (%s): Bluetooth waveform haptics%s, via %s", slot,
                     dev->bt_addr[0] != '\0' ? dev->bt_addr : "no address", dev->opus != NULL ? " and speaker" : "",
                     dev->luna ? "the Bluetooth service" : "hidraw");
    return true;
}

bool dualsense_audio_attach(int slot, const char *hidraw_path, int bt_fd) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        if (bt_fd >= 0) {
            close(bt_fd);
        }
        return false;
    }
    dualsense_audio_detach(slot);
    if (bt_fd >= 0) {
        return attach_bluetooth(slot, bt_fd);
    }

    pthread_once(&alsa_once, alsa_load);
    if (!alsa.loaded) {
        return false;
    }
    int card = find_card(hidraw_path);
    if (card < 0) {
        return false;
    }

    ds_audio_t *dev = calloc(1, sizeof(*dev));
    if (dev == NULL) {
        return false;
    }
    dev->slot = slot;
    dev->bt_fd = -1;
    snprintf(dev->device, sizeof(dev->device), "hw:%d,0", card);

    /* Probe now, so a card the jail cannot open (or that the TV holds) advertises nothing. */
    snd_pcm_t *probe = pcm_open(dev->device, false);
    if (probe == NULL) {
        free_device(dev);
        return false;
    }
    alsa.pcm_close(probe);

    if (!start_device(dev, writer_main)) {
        free_device(dev);
        return false;
    }
    commons_log_info("DualSense", "Pad %d: waveform haptics and speaker on %s (%s)", slot, dev->device,
                     hidraw_path != NULL ? hidraw_path : "no hidraw");
    return true;
}

void dualsense_audio_detach(int slot) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        return;
    }
    ds5_acl_tx_t *acl_to_stop = NULL;
    pthread_mutex_lock(&registry_lock);
    ds_audio_t *dev = registry[slot];
    registry[slot] = NULL;
    if (dev != NULL && dev->bluetooth && --bt_pads == 0) {
        acl_to_stop = acl_tx;
        acl_tx = NULL;
    }
    pthread_mutex_unlock(&registry_lock);
    if (dev == NULL) {
        return;
    }
    pthread_mutex_lock(&dev->lock);
    dev->stop = true;
    pthread_cond_signal(&dev->cond);
    pthread_mutex_unlock(&dev->lock);
    pthread_join(dev->thread, NULL);
    ds5_acl_tx_stop(acl_to_stop);
    log_counters(dev, "closed");
    pthread_cond_destroy(&dev->cond);
    pthread_mutex_destroy(&dev->lock);
    free_device(dev);
}

bool dualsense_audio_available(int slot) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        return false;
    }
    pthread_mutex_lock(&registry_lock);
    bool ok = registry[slot] != NULL;
    pthread_mutex_unlock(&registry_lock);
    return ok;
}

static bool has_speaker(const ds_audio_t *dev) {
    return dev != NULL && (!dev->bluetooth || dev->opus != NULL);
}

bool dualsense_audio_speaker_available(int slot) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        return false;
    }
    pthread_mutex_lock(&registry_lock);
    bool ok = has_speaker(registry[slot]);
    pthread_mutex_unlock(&registry_lock);
    return ok;
}

uint64_t dualsense_audio_new_speaker_owner(int slot) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        return 0;
    }
    uint64_t owner = 0;
    pthread_mutex_lock(&registry_lock);
    ds_audio_t *dev = registry[slot];
    if (has_speaker(dev)) {
        if (owner_counter == 0) {
            /* Distinct per process start; never reused within one. */
            owner_counter = ((uint64_t) time(NULL) << 20) ^ ((uint64_t) getpid() << 8);
        }
        owner = ++owner_counter;
        if (owner == 0) {
            owner = ++owner_counter;
        }
        pthread_mutex_lock(&dev->lock);
        dev->speaker_owner = owner;
        dev->spk_have_gen = false;
        dev->spk_have_seq = false;
        ring_clear(&dev->spk);
        dev->spk_primed = false;
        pthread_mutex_unlock(&dev->lock);
    }
    pthread_mutex_unlock(&registry_lock);
    return owner;
}

bool dualsense_audio_haptics_active(int slot) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS) {
        return false;
    }
    bool active = false;
    pthread_mutex_lock(&registry_lock);
    ds_audio_t *dev = registry[slot];
    if (dev != NULL) {
        pthread_mutex_lock(&dev->lock);
        active = dev->hap_last_nonzero_ms != 0 && now_ms() - dev->hap_last_nonzero_ms < HAP_ACTIVE_HOLD_MS;
        pthread_mutex_unlock(&dev->lock);
    }
    pthread_mutex_unlock(&registry_lock);
    return active;
}

void dualsense_audio_push_haptics(int slot, uint32_t sequence, const uint8_t *pcm, uint16_t frames) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS || pcm == NULL || frames == 0) {
        return;
    }
    pthread_mutex_lock(&registry_lock);
    ds_audio_t *dev = registry[slot];
    if (dev != NULL) {
        pthread_mutex_lock(&dev->lock);
        if (dev->hap_have_seq && (int32_t) (sequence - dev->hap_seq) <= 0) {
            dev->dropped++; /* duplicate or reordered */
        } else {
            dev->hap_have_seq = true;
            dev->hap_seq = sequence;
            dev->hap_rx++;
            uint64_t now = now_ms();
            dev->last_push_ms = now;
            bool signal = pcm_has_signal(pcm, frames);
            if (signal) {
                dev->hap_last_nonzero_ms = now;
            }
            /* Zeros neither start playback nor keep the card busy on their own. */
            if (signal || dev->hap.count > 0 || dev->hap_primed) {
                dev->dropped += ring_push(&dev->hap, pcm, frames) ? 1 : 0;
                pthread_cond_signal(&dev->cond);
            }
        }
        pthread_mutex_unlock(&dev->lock);
    }
    pthread_mutex_unlock(&registry_lock);
}

void dualsense_audio_push_speaker(int slot, uint64_t owner, uint32_t generation, uint32_t sequence,
                                  uint16_t flags, const uint8_t *pcm, uint16_t frames) {
    if (slot < 0 || slot >= DUALSENSE_AUDIO_MAX_SLOTS || pcm == NULL || frames == 0) {
        return;
    }
    pthread_mutex_lock(&registry_lock);
    ds_audio_t *dev = registry[slot];
    if (dev != NULL) {
        pthread_mutex_lock(&dev->lock);
        if (owner == 0 || owner != dev->speaker_owner) {
            dev->dropped++; /* another allocation's audio */
        } else {
            if (!dev->spk_have_gen || generation != dev->spk_gen ||
                (flags & DS_SPEAKER_FLAG_DISCONTINUITY) != 0) {
                ring_clear(&dev->spk);
                dev->spk_primed = false;
                dev->spk_have_gen = true;
                dev->spk_gen = generation;
                dev->spk_have_seq = false;
            }
            if (dev->spk_have_seq && (int32_t) (sequence - dev->spk_seq) <= 0) {
                dev->dropped++;
            } else {
                if (dev->spk_have_seq && sequence - dev->spk_seq > 1) {
                    dev->spk_gaps += sequence - dev->spk_seq - 1;
                }
                dev->spk_have_seq = true;
                dev->spk_seq = sequence;
                dev->spk_rx++;
                uint64_t now = now_ms();
                dev->last_push_ms = now;
                dev->spk_last_rx_ms = now;
                bool signal = pcm_has_signal(pcm, frames);
                if (signal) {
                    dev->spk_last_nonzero_ms = now;
                }
                if (signal || dev->spk.count > 0 || dev->spk_primed) {
                    dev->dropped += ring_push(&dev->spk, pcm, frames) ? 1 : 0;
                    pthread_cond_signal(&dev->cond);
                }
            }
        }
        pthread_mutex_unlock(&dev->lock);
    }
    pthread_mutex_unlock(&registry_lock);
}
