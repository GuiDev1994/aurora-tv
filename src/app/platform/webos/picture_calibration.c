#include "picture_calibration.h"
#include "game_mode.h"
#include "lg_ssap.h"

#include "app.h"
#include "app_settings.h"
#include "logging.h"
#include "util/path.h"

#include <SDL.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#define BACKEND_NONE 0
#define BACKEND_ROOT 1
#define BACKEND_SSAP 2
#define BACKEND_FAILED 3

/* The user may need a while to find the remote and read the TV's prompt. */
#define SSAP_PROMPT_MS 60000

static struct {
    SDL_mutex *lock;
    SDL_cond *cond;
    SDL_Thread *thread;
    unsigned flags;
    /* Bumped by the worker each time a suspend finished, so suspend() knows its own one did. */
    unsigned suspended_seq;
    int offsets[PIC_COUNT];
    int method;
    SDL_atomic_t status;
    /* Worker thread only. */
    int backend; /* BACKEND_* */
    lg_ssap_t *ssap;
    bool bases_read, restored;
    bool have_base[PIC_COUNT];
    int base[PIC_COUNT];
    int applied[PIC_COUNT];
} cal;

bool webos_picture_calibration_supported(void) {
    return true;
}

picture_tv_status_t webos_picture_calibration_status(void) {
    return (picture_tv_status_t) SDL_AtomicGet(&cal.status);
}

bool webos_picture_calibration_tv_active(void) {
    picture_tv_status_t status = webos_picture_calibration_status();
    return status == PICTURE_TV_ROOT || status == PICTURE_TV_LG_API;
}

static void set_status(picture_tv_status_t status) {
    SDL_AtomicSet(&cal.status, (int) status);
}

static void on_ssap_prompt(void *userdata) {
    (void) userdata;
    set_status(PICTURE_TV_PROMPT);
}

/* Picks the way into the TV's settings the first time something has to be applied. */
static bool ensure_backend(void) {
    if (cal.backend == BACKEND_ROOT || cal.backend == BACKEND_SSAP) {
        return true;
    }
    if (cal.backend == BACKEND_FAILED) {
        return false;
    }
    if (webos_game_mode_is_rooted()) {
        cal.backend = BACKEND_ROOT;
        set_status(PICTURE_TV_ROOT);
        commons_log_info("Picture", "using root exec");
        return true;
    }
    set_status(PICTURE_TV_CONNECTING);
    char *key_path = app_configuration != NULL && app_configuration->conf_dir != NULL
                     ? path_join(app_configuration->conf_dir, "lg_ssap_key") : NULL;
    lg_ssap_result_t result = lg_ssap_open(&cal.ssap, key_path, SSAP_PROMPT_MS, on_ssap_prompt, NULL);
    free(key_path);
    if (result == LG_SSAP_OK) {
        cal.backend = BACKEND_SSAP;
        set_status(PICTURE_TV_LG_API);
        commons_log_info("Picture", "using the TV's control API");
        return true;
    }
    commons_log_warn("Picture", "TV control API unavailable (%d): the film is used instead", (int) result);
    cal.backend = BACKEND_FAILED;
    set_status(PICTURE_TV_UNAVAILABLE);
    return false;
}

static char *backend_get(const char *key) {
    if (cal.backend == BACKEND_ROOT) {
        return webos_tv_setting_get("picture", key);
    }
    if (cal.backend == BACKEND_SSAP) {
        return lg_ssap_get_setting(cal.ssap, "picture", key);
    }
    return NULL;
}

static void snapshot_offsets(int out[PIC_COUNT]) {
    out[PIC_BRIGHTNESS] = app_configuration->picture_brightness;
    out[PIC_CONTRAST] = app_configuration->picture_contrast;
    out[PIC_COLOR] = app_configuration->picture_saturation;
    out[PIC_TEMPERATURE] = app_configuration->picture_temperature;
    cal.method = app_configuration->picture_method;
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
        char *value = backend_get(picture_keys[i].key);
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

/* Writes the values that differ from what was applied last: one call per key with root, one
 * call for all of them through the control API (each of its writes may flash an alert). */
static void set_values(const int values[PIC_COUNT]) {
    if (cal.backend == BACKEND_ROOT) {
        for (int i = 0; i < PIC_COUNT; i++) {
            if (!cal.have_base[i] || cal.applied[i] == values[i]) {
                continue;
            }
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", values[i]);
            if (webos_tv_setting_set("picture", picture_keys[i].key, buf)) {
                cal.applied[i] = values[i];
                commons_log_info("Picture", "set %s=%d", picture_keys[i].key, values[i]);
            } else {
                commons_log_warn("Picture", "could not set %s=%d", picture_keys[i].key, values[i]);
            }
        }
        return;
    }
    if (cal.backend != BACKEND_SSAP) {
        return;
    }
    char json[256];
    size_t used = 0;
    json[used++] = '{';
    for (int i = 0; i < PIC_COUNT; i++) {
        if (!cal.have_base[i] || cal.applied[i] == values[i]) {
            continue;
        }
        int n = snprintf(json + used, sizeof(json) - used, "%s\"%s\":\"%d\"", used > 1 ? "," : "",
                         picture_keys[i].key, values[i]);
        if (n < 0 || (size_t) n >= sizeof(json) - used - 2) {
            break;
        }
        used += (size_t) n;
    }
    if (used == 1) {
        return;
    }
    json[used++] = '}';
    json[used] = '\0';
    if (lg_ssap_set_settings(cal.ssap, "picture", json)) {
        for (int i = 0; i < PIC_COUNT; i++) {
            if (cal.have_base[i]) {
                cal.applied[i] = values[i];
            }
        }
        commons_log_info("Picture", "set %s", json);
    } else {
        commons_log_warn("Picture", "could not set %s", json);
    }
}

static void apply_offsets(const int offsets[PIC_COUNT]) {
    int values[PIC_COUNT];
    for (int i = 0; i < PIC_COUNT; i++) {
        const picture_key_t *k = &picture_keys[i];
        int value = cal.have_base[i] ? cal.base[i] + offsets[i] * k->scale_num / k->scale_den : 0;
        if (value < k->min) {
            value = k->min;
        } else if (value > k->max) {
            value = k->max;
        }
        values[i] = value;
    }
    set_values(values);
}

static void restore_bases(void) {
    set_values(cal.base);
}

static bool all_zero(const int offsets[PIC_COUNT]) {
    for (int i = 0; i < PIC_COUNT; i++) {
        if (offsets[i] != 0) {
            return false;
        }
    }
    return true;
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
        int method = cal.method;
        SDL_UnlockMutex(cal.lock);

        if (flags & (FLAG_SUSPEND | FLAG_STOP)) {
            if (cal.bases_read && !cal.restored) {
                restore_bases();
            }
            cal.restored = true;
            cal.bases_read = false;
            suspended = (flags & FLAG_SUSPEND) != 0;
        }
        if (!(flags & FLAG_STOP)) {
            if (flags & FLAG_REBASE) {
                if (cal.bases_read && !cal.restored) {
                    restore_bases();
                }
                cal.bases_read = false;
                suspended = false;
            }
            bool want_tv = method != PICTURE_METHOD_FILM;
            if (!suspended && !want_tv) {
                if (cal.bases_read && !cal.restored) {
                    restore_bases();
                }
                cal.restored = true;
                set_status(PICTURE_TV_OFF);
            } else if (!suspended && (cal.bases_read || !all_zero(offsets) || webos_game_mode_is_rooted())) {
                /* Without root the TV is only contacted once there is something to apply, so a
                 * stream that never touches the calibration never sees the TV's prompt. */
                if (ensure_backend()) {
                    if (!cal.bases_read) {
                        read_bases();
                        cal.bases_read = true;
                    }
                    apply_offsets(offsets);
                    cal.restored = all_zero(offsets);
                    set_status(cal.backend == BACKEND_ROOT ? PICTURE_TV_ROOT : PICTURE_TV_LG_API);
                }
            } else if (!suspended && cal.backend == BACKEND_NONE) {
                set_status(PICTURE_TV_IDLE);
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
    lg_ssap_close(cal.ssap);
    cal.ssap = NULL;
    cal.backend = BACKEND_NONE;
    set_status(PICTURE_TV_OFF);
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
    cal.backend = BACKEND_NONE;
    cal.bases_read = false;
    cal.restored = true;
    set_status(PICTURE_TV_IDLE);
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
    /* While the worker waits on the TV's prompt it has applied nothing yet, and waiting for it
     * here would hold the HDR switch for as long as the prompt stays up. */
    picture_tv_status_t status = webos_picture_calibration_status();
    bool busy = status == PICTURE_TV_CONNECTING || status == PICTURE_TV_PROMPT;
    while (!busy && cal.suspended_seq == seq) {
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
