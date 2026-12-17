#include "picture_calibration.h"
#include "game_mode.h"

#include "app.h"
#include "app_settings.h"
#include "logging.h"

#include <SDL.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

/* What each offset does to the TV's picture key. ProsperoLight's offsets are shader units;
 * the scales keep the TV's 0..100 settings in a range that looks like what they did there. */
typedef struct {
    const char *key;
    int scale_num, scale_den;
    int min, max;
} picture_key_t;

enum {
    PIC_BRIGHTNESS,
    PIC_CONTRAST,
    PIC_COLOR,
    PIC_TEMPERATURE,
    PIC_COUNT,
};

static const picture_key_t picture_keys[PIC_COUNT] = {
        [PIC_BRIGHTNESS] = {"brightness", 1, 2, 0, 100},
        [PIC_CONTRAST] = {"contrast", 1, 2, 0, 100},
        [PIC_COLOR] = {"color", 1, 4, 0, 100},
        /* webOS: negative is cooler, positive warmer, like ours. */
        [PIC_TEMPERATURE] = {"colorTemperature", 1, 1, -50, 50},
};

#define FLAG_REBASE 1u
#define FLAG_APPLY 2u
#define FLAG_SUSPEND 4u
#define FLAG_STOP 8u

static struct {
    SDL_mutex *lock;
    SDL_cond *cond;
    SDL_Thread *thread;
    unsigned flags;
    /* Bumped by the worker each time a suspend finished, so suspend() knows its own one did. */
    unsigned suspended_seq;
    int offsets[PIC_COUNT];
    /* Worker thread only. */
    bool have_base[PIC_COUNT];
    int base[PIC_COUNT];
    int applied[PIC_COUNT];
} cal;

bool webos_picture_calibration_supported(void) {
    return webos_game_mode_is_rooted();
}

static void snapshot_offsets(int out[PIC_COUNT]) {
    out[PIC_BRIGHTNESS] = app_configuration->picture_brightness;
    out[PIC_CONTRAST] = app_configuration->picture_contrast;
    out[PIC_COLOR] = app_configuration->picture_saturation;
    out[PIC_TEMPERATURE] = app_configuration->picture_temperature;
}

static bool parse_int(const char *s, int *out) {
    if (s == NULL || *s == '\0') {
        return false;
    }
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int) v;
    return true;
}

static void read_bases(void) {
    for (int i = 0; i < PIC_COUNT; i++) {
        char *value = webos_tv_setting_get("picture", picture_keys[i].key);
        cal.have_base[i] = parse_int(value, &cal.base[i]);
        if (cal.have_base[i]) {
            cal.applied[i] = cal.base[i];
            commons_log_info("Picture", "TV %s=%d", picture_keys[i].key, cal.base[i]);
        } else {
            /* Not numeric (old firmware names temperatures "warm2" and so on): leave it alone. */
            commons_log_info("Picture", "TV %s=%s, not adjusted", picture_keys[i].key,
                             value != NULL ? value : "(none)");
        }
        free(value);
    }
}

static void set_value(int i, int value) {
    if (cal.applied[i] == value) {
        return;
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", value);
    if (webos_tv_setting_set("picture", picture_keys[i].key, buf)) {
        cal.applied[i] = value;
        commons_log_info("Picture", "set %s=%d", picture_keys[i].key, value);
    } else {
        commons_log_warn("Picture", "could not set %s=%d", picture_keys[i].key, value);
    }
}

static void apply_offsets(const int offsets[PIC_COUNT]) {
    for (int i = 0; i < PIC_COUNT; i++) {
        if (!cal.have_base[i]) {
            continue;
        }
        const picture_key_t *k = &picture_keys[i];
        int value = cal.base[i] + offsets[i] * k->scale_num / k->scale_den;
        if (value < k->min) {
            value = k->min;
        } else if (value > k->max) {
            value = k->max;
        }
        set_value(i, value);
    }
}

static void restore_bases(void) {
    for (int i = PIC_COUNT; i > 0; i--) {
        if (cal.have_base[i - 1]) {
            set_value(i - 1, cal.base[i - 1]);
        }
    }
}

static int worker_main(void *arg) {
    (void) arg;
    bool suspended = false;
    SDL_LockMutex(cal.lock);
    for (;;) {
        while (cal.flags == 0) {
            SDL_CondWait(cal.cond, cal.lock);
        }
        unsigned flags = cal.flags;
        cal.flags = 0;
        int offsets[PIC_COUNT];
        SDL_memcpy(offsets, cal.offsets, sizeof(offsets));
        SDL_UnlockMutex(cal.lock);

        if (flags & (FLAG_SUSPEND | FLAG_STOP)) {
            if (!suspended) {
                restore_bases();
            }
            suspended = true;
        }
        if (!(flags & FLAG_STOP)) {
            if (flags & FLAG_REBASE) {
                read_bases();
                suspended = false;
            }
            if (!suspended && (flags & (FLAG_REBASE | FLAG_APPLY))) {
                apply_offsets(offsets);
            }
        }

        SDL_LockMutex(cal.lock);
        if (flags & FLAG_SUSPEND) {
            cal.suspended_seq++;
            SDL_CondBroadcast(cal.cond);
        }
        if (flags & FLAG_STOP) {
            break;
        }
    }
    SDL_UnlockMutex(cal.lock);
    return 0;
}

static void post(unsigned flag) {
    SDL_LockMutex(cal.lock);
    snapshot_offsets(cal.offsets);
    cal.flags |= flag;
    SDL_CondBroadcast(cal.cond);
    SDL_UnlockMutex(cal.lock);
}

void webos_picture_calibration_begin(void) {
    if (cal.thread != NULL || !webos_picture_calibration_supported()) {
        return;
    }
    if (cal.lock == NULL) {
        cal.lock = SDL_CreateMutex();
        cal.cond = SDL_CreateCond();
    }
    cal.flags = 0;
    cal.thread = SDL_CreateThread(worker_main, "picture_cal", NULL);
    if (cal.thread == NULL) {
        commons_log_warn("Picture", "worker thread: %s", SDL_GetError());
        return;
    }
    post(FLAG_REBASE);
}

void webos_picture_calibration_suspend(void) {
    if (cal.thread == NULL) {
        return;
    }
    SDL_LockMutex(cal.lock);
    unsigned seq = cal.suspended_seq;
    cal.flags |= FLAG_SUSPEND;
    SDL_CondBroadcast(cal.cond);
    while (cal.suspended_seq == seq) {
        SDL_CondWait(cal.cond, cal.lock);
    }
    SDL_UnlockMutex(cal.lock);
}

void webos_picture_calibration_resume(void) {
    if (cal.thread == NULL) {
        return;
    }
    post(FLAG_REBASE);
}

void webos_picture_calibration_update(void) {
    if (cal.thread == NULL) {
        return;
    }
    post(FLAG_APPLY);
}

void webos_picture_calibration_end(void) {
    if (cal.thread == NULL) {
        return;
    }
    post(FLAG_STOP);
    SDL_WaitThread(cal.thread, NULL);
    cal.thread = NULL;
}
