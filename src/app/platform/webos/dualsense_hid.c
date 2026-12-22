#include "dualsense_hid.h"

#include "ds5_hidfd.h"
#include "logging.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>

#include <SDL.h>
#include <Limelight.h>

/* Sony DualSense / DualSense Edge */
#define DS_VENDOR 0x054cu
#define DS_PID_DS5 0x0ce6u
#define DS_PID_EDGE 0x0df2u
#define BUS_USB 0x03u
#define BUS_BLUETOOTH 0x05u

/* Hardcode ioctl numbers — webOS NDK may lack linux/hidraw.h. */
#define HIDIOCGRAWINFO ((2U << 30) | (8U << 16) | ((unsigned) ('H') << 8) | 0x03U)
#define HIDIOCGRAWUNIQ(len) ((2U << 30) | ((unsigned) (len) << 16) | ((unsigned) ('H') << 8) | 0x08U)

#define DS_USB_REPORT_LEN 63
/* Bluetooth 0x31: id, seq/tag, tag 0x10, 47 common bytes, 24 reserved, CRC32. */
#define DS_BT_REPORT_LEN 78
#define DS_BT_COMMON_OFF 3
#define DS_BT_OUTPUT_TAG 0x10u
#define DS_USB_COMMON_OFF 1
#define DS_COMMON_LEN 47
#define DS_EFFECT_LEN 11

#define FLAG0_RIGHT_TRIGGER 0x04u
#define FLAG0_LEFT_TRIGGER 0x08u
#define FLAG1_MIC_LED 0x01u
#define FLAG1_LIGHTBAR 0x04u
#define FLAG1_PLAYER_LEDS 0x10u

#define OFF_MIC_LED 8
#define OFF_RIGHT_TRIGGER 10
#define OFF_LEFT_TRIGGER 21
#define OFF_PLAYER_LEDS 43
#define OFF_LIGHTBAR_RED 44

#define MAX_HIDRAW_NODES 16

struct hidraw_devinfo {
    uint32_t bustype;
    int16_t vendor;
    int16_t product;
};

struct dualsense_hid_t {
    int fd;
    char path[32];
    bool bluetooth;
    uint8_t bt_seq;
    bool triggers_owned;
    bool lightbar_owned;
    bool player_led_owned;
    bool mic_led_owned;
    uint8_t left_effect[DS_EFFECT_LEN];
    uint8_t right_effect[DS_EFFECT_LEN];
    uint8_t lightbar[3];
    uint8_t player_leds;
    uint8_t mic_led;
    bool write_fail_logged;
};

uint32_t dualsense_bt_crc32(const uint8_t *report, size_t len) {
    /* CRC32 of the 0xA2 (HID output) prefix byte followed by the report. */
    uint32_t crc = ~UINT32_C(0xEADA2D49);
    for (size_t i = 0; i < len; i++) {
        crc ^= report[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (UINT32_C(0xEDB88320) & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void dualsense_bt_seal(uint8_t *report, size_t len) {
    uint32_t crc = dualsense_bt_crc32(report, len - 4);
    for (unsigned i = 0; i < 4; i++) {
        report[len - 4 + i] = (uint8_t) (crc >> (8 * i));
    }
}

static void normalize_mac(char *dst, size_t dst_len, const char *src) {
    size_t o = 0;
    if (src == NULL || dst_len == 0) {
        if (dst_len > 0) {
            dst[0] = '\0';
        }
        return;
    }
    for (const char *p = src; *p && o + 1 < dst_len; p++) {
        char c = *p;
        if (c == '-' || c == ':') {
            continue;
        }
        if (c >= 'A' && c <= 'F') {
            c = (char) (c - 'A' + 'a');
        }
        dst[o++] = c;
    }
    dst[o] = '\0';
}

static bool hidraw_read_uniq(int fd, char *out, size_t out_len) {
    char buf[128];
    memset(buf, 0, sizeof(buf));
    if (ioctl(fd, HIDIOCGRAWUNIQ(sizeof(buf)), buf) < 0) {
        return false;
    }
    normalize_mac(out, out_len, buf);
    return out[0] != '\0';
}

/* Returns the bus (USB or Bluetooth) of a DualSense node, 0 for anything else. */
static uint32_t hidraw_dualsense_bus(int fd) {
    struct hidraw_devinfo info;
    memset(&info, 0, sizeof(info));
    if (ioctl(fd, HIDIOCGRAWINFO, &info) < 0) {
        return 0;
    }
    uint16_t vendor = (uint16_t) info.vendor;
    uint16_t product = (uint16_t) info.product;
    if (vendor != DS_VENDOR || (product != DS_PID_DS5 && product != DS_PID_EDGE)) {
        return 0;
    }
    return info.bustype == BUS_USB || info.bustype == BUS_BLUETOOTH ? info.bustype : 0;
}

static int open_dualsense_node(const char *path, uint32_t *bus) {
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 && (errno == ENOENT || errno == EACCES || errno == EPERM)) {
        /* The jail's /dev is a snapshot: a pad paired later may have no node in it.
         * A root ds5_txd broker (webos-ds5-raw-acl) can hand over the real one. */
        fd = ds5_hidfd_request(path);
    }
    if (fd < 0) {
        return -1;
    }
    *bus = hidraw_dualsense_bus(fd);
    if (*bus == 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool serials_match(const char *a, const char *b) {
    char na[32], nb[32];
    normalize_mac(na, sizeof(na), a);
    normalize_mac(nb, sizeof(nb), b);
    return na[0] != '\0' && strcmp(na, nb) == 0;
}

static void fill_common(uint8_t *c, const dualsense_hid_t *ds) {
    memset(c, 0, DS_COMMON_LEN);
    if (ds->triggers_owned) {
        c[0] = (uint8_t) (FLAG0_RIGHT_TRIGGER | FLAG0_LEFT_TRIGGER);
        memcpy(c + OFF_RIGHT_TRIGGER, ds->right_effect, DS_EFFECT_LEN);
        memcpy(c + OFF_LEFT_TRIGGER, ds->left_effect, DS_EFFECT_LEN);
    }
    if (ds->mic_led_owned) {
        c[1] |= FLAG1_MIC_LED;
        c[OFF_MIC_LED] = ds->mic_led;
    }
    if (ds->lightbar_owned) {
        c[1] |= FLAG1_LIGHTBAR;
        c[OFF_LIGHTBAR_RED] = ds->lightbar[0];
        c[OFF_LIGHTBAR_RED + 1] = ds->lightbar[1];
        c[OFF_LIGHTBAR_RED + 2] = ds->lightbar[2];
    }
    if (ds->player_led_owned) {
        c[1] |= FLAG1_PLAYER_LEDS;
        c[OFF_PLAYER_LEDS] = (uint8_t) (ds->player_leds & 0x1Fu);
    }
}

static ssize_t write_report(int fd, const uint8_t *report, size_t len) {
    ssize_t n = write(fd, report, len);
    if (n < 0 && errno == EAGAIN) {
        /* webOS sends Bluetooth HID output one report at a time; wait briefly once. */
        struct pollfd p = {.fd = fd, .events = POLLOUT};
        if (poll(&p, 1, 20) > 0) {
            n = write(fd, report, len);
        }
    }
    return n;
}

static bool flush_report(dualsense_hid_t *ds) {
    uint8_t report[DS_BT_REPORT_LEN];
    size_t len;
    memset(report, 0, sizeof(report));
    if (ds->bluetooth) {
        len = DS_BT_REPORT_LEN;
        report[0] = 0x31;
        report[1] = (uint8_t) (ds->bt_seq << 4);
        ds->bt_seq = (uint8_t) ((ds->bt_seq + 1) & 0x0F);
        report[2] = DS_BT_OUTPUT_TAG;
        fill_common(report + DS_BT_COMMON_OFF, ds);
        dualsense_bt_seal(report, len);
    } else {
        len = DS_USB_REPORT_LEN;
        report[0] = 0x02;
        fill_common(report + DS_USB_COMMON_OFF, ds);
    }

    ssize_t n = write_report(ds->fd, report, len);
    if (n != (ssize_t) len) {
        if (!ds->write_fail_logged) {
            commons_log_warn("Input", "DualSense write to %s failed: %s (further errors quiet)",
                             ds->path, n < 0 ? strerror(errno) : "short write");
            ds->write_fail_logged = true;
        }
        return false;
    }
    ds->write_fail_logged = false;
    return true;
}

dualsense_hid_t *dualsense_hid_open(SDL_GameController *controller) {
    if (controller == NULL) {
        return NULL;
    }
#if SDL_VERSION_ATLEAST(2, 0, 16)
    if (SDL_GameControllerGetType(controller) != SDL_CONTROLLER_TYPE_PS5) {
        return NULL;
    }
#else
    return NULL;
#endif

    SDL_Joystick *js = SDL_GameControllerGetJoystick(controller);
    const char *serial = NULL;
#if SDL_VERSION_ATLEAST(2, 0, 14)
    serial = js != NULL ? SDL_JoystickGetSerial(js) : NULL;
#endif

    int fd = -1;
    uint32_t bus = 0;
    char path[32] = {0};

#if SDL_VERSION_ATLEAST(2, 0, 18)
    const char *sdl_path = SDL_GameControllerPath(controller);
    if (sdl_path != NULL && strncmp(sdl_path, "/dev/hidraw", 11) == 0) {
        fd = open_dualsense_node(sdl_path, &bus);
        if (fd >= 0) {
            snprintf(path, sizeof(path), "%s", sdl_path);
        }
    }
#endif

    if (fd < 0) {
        int fallback_fd = -1;
        uint32_t fallback_bus = 0;
        char fallback_path[32] = {0};
        for (int i = 0; i < MAX_HIDRAW_NODES; i++) {
            char candidate[32];
            uint32_t try_bus = 0;
            snprintf(candidate, sizeof(candidate), "/dev/hidraw%d", i);
            int try_fd = open_dualsense_node(candidate, &try_bus);
            if (try_fd < 0) {
                continue;
            }
            if (serial != NULL && serial[0] != '\0') {
                char uniq[32];
                if (hidraw_read_uniq(try_fd, uniq, sizeof(uniq)) && serials_match(uniq, serial)) {
                    fd = try_fd;
                    bus = try_bus;
                    snprintf(path, sizeof(path), "%s", candidate);
                    if (fallback_fd >= 0) {
                        close(fallback_fd);
                        fallback_fd = -1;
                    }
                    break;
                }
                if (fallback_fd < 0) {
                    fallback_fd = try_fd;
                    fallback_bus = try_bus;
                    snprintf(fallback_path, sizeof(fallback_path), "%s", candidate);
                } else {
                    close(try_fd);
                }
                continue;
            }
            fd = try_fd;
            bus = try_bus;
            snprintf(path, sizeof(path), "%s", candidate);
            break;
        }
        if (fd < 0 && fallback_fd >= 0) {
            fd = fallback_fd;
            bus = fallback_bus;
            snprintf(path, sizeof(path), "%s", fallback_path);
        } else if (fallback_fd >= 0) {
            close(fallback_fd);
        }
    }

    if (fd < 0) {
        commons_log_info("Input", "DualSense hidraw unavailable (no node in the app jail)");
        return NULL;
    }

    dualsense_hid_t *ds = calloc(1, sizeof(*ds));
    if (ds == NULL) {
        close(fd);
        return NULL;
    }
    ds->fd = fd;
    ds->bluetooth = bus == BUS_BLUETOOTH;
    snprintf(ds->path, sizeof(ds->path), "%s", path);
    commons_log_info("Input", "DualSense %s feedback on %s", ds->bluetooth ? "Bluetooth" : "USB", ds->path);
    return ds;
}

const char *dualsense_hid_path(const dualsense_hid_t *ds) {
    return ds != NULL ? ds->path : NULL;
}

bool dualsense_hid_is_bluetooth(const dualsense_hid_t *ds) {
    return ds != NULL && ds->bluetooth;
}

int dualsense_hid_dup_fd(const dualsense_hid_t *ds) {
    return ds != NULL ? fcntl(ds->fd, F_DUPFD_CLOEXEC, 0) : -1;
}

void dualsense_hid_close(dualsense_hid_t *ds, bool release) {
    if (ds == NULL) {
        return;
    }
    /* Release trigger resistance so the pad is not left stiff after disconnect. */
    if (release) {
        ds->triggers_owned = true;
        memset(ds->left_effect, 0, sizeof(ds->left_effect));
        memset(ds->right_effect, 0, sizeof(ds->right_effect));
        (void) flush_report(ds);
    }
    close(ds->fd);
    free(ds);
}

bool dualsense_hid_set_adaptive_triggers(dualsense_hid_t *ds, uint8_t eventFlags,
                                         uint8_t typeLeft, uint8_t typeRight,
                                         const uint8_t *left, const uint8_t *right) {
    if (ds == NULL) {
        return false;
    }
    if (eventFlags & DS_EFFECT_RIGHT_TRIGGER) {
        ds->right_effect[0] = typeRight;
        if (right != NULL) {
            memcpy(ds->right_effect + 1, right, DS_EFFECT_PAYLOAD_SIZE);
        }
    }
    if (eventFlags & DS_EFFECT_LEFT_TRIGGER) {
        ds->left_effect[0] = typeLeft;
        if (left != NULL) {
            memcpy(ds->left_effect + 1, left, DS_EFFECT_PAYLOAD_SIZE);
        }
    }
    ds->triggers_owned = true;
    return flush_report(ds);
}

bool dualsense_hid_set_lightbar(dualsense_hid_t *ds, uint8_t r, uint8_t g, uint8_t b) {
    if (ds == NULL) {
        return false;
    }
    ds->lightbar[0] = r;
    ds->lightbar[1] = g;
    ds->lightbar[2] = b;
    ds->lightbar_owned = true;
    return flush_report(ds);
}

bool dualsense_hid_set_player_led(dualsense_hid_t *ds, uint8_t ledValue) {
    if (ds == NULL) {
        return false;
    }
    ds->player_leds = ledValue;
    ds->player_led_owned = true;
    return flush_report(ds);
}

bool dualsense_hid_set_mic_led(dualsense_hid_t *ds, uint8_t ledState) {
    if (ds == NULL) {
        return false;
    }
    ds->mic_led = ledState;
    ds->mic_led_owned = true;
    return flush_report(ds);
}
