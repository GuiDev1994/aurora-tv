#include "net_watch.h"

#include <dirent.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool read_u64(const char *path, uint64_t *value) {
    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        return false;
    }
    bool ok = fscanf(fp, "%" SCNu64, value) == 1;
    fclose(fp);
    return ok;
}

static bool read_if(const net_watch_t *watch, const char *leaf, uint64_t *value) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s/%s", watch->sysfs_net, watch->ifname, leaf);
    return read_u64(path, value);
}

static bool read_counters(const net_watch_t *watch, net_watch_counters_t *out) {
    memset(out, 0, sizeof(*out));
    if (!read_if(watch, "statistics/rx_packets", &out->rx_packets) ||
        !read_if(watch, "statistics/tx_packets", &out->tx_packets)) {
        return false;
    }
    read_if(watch, "statistics/rx_bytes", &out->rx_bytes);
    read_if(watch, "statistics/rx_errors", &out->rx_errors);
    read_if(watch, "statistics/rx_dropped", &out->rx_dropped);
    read_if(watch, "statistics/tx_errors", &out->tx_errors);
    read_if(watch, "statistics/tx_dropped", &out->tx_dropped);
    return true;
}

/* The interface hangs off a USB interface, whose parent is the device with idVendor and speed. */
static void read_hardware(net_watch_t *watch) {
    char path[PATH_MAX + 16], real[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s/device/driver", watch->sysfs_net, watch->ifname);
    if (realpath(path, real) != NULL) {
        snprintf(watch->driver, sizeof(watch->driver), "%.31s", strrchr(real, '/') + 1);
    }
    snprintf(path, sizeof(path), "%s/%s/device", watch->sysfs_net, watch->ifname);
    if (realpath(path, real) == NULL) {
        return;
    }
    for (int up = 0; up < 3; up++) {
        uint64_t speed;
        snprintf(path, sizeof(path), "%s/idVendor", real);
        if (access(path, F_OK) == 0) {
            snprintf(path, sizeof(path), "%s/speed", real);
            watch->usb_mbps = read_u64(path, &speed) ? (int) speed : 0;
            return;
        }
        char *slash = strrchr(real, '/');
        if (slash == NULL || slash == real) {
            return;
        }
        *slash = '\0';
    }
}

bool net_watch_init(net_watch_t *watch, const char *sysfs_net, const char *ifname, uint32_t now_ms) {
    memset(watch, 0, sizeof(*watch));
    snprintf(watch->sysfs_net, sizeof(watch->sysfs_net), "%s", sysfs_net);
    snprintf(watch->ifname, sizeof(watch->ifname), "%s", ifname);
    if (ifname[0] == '\0' || !read_counters(watch, &watch->last)) {
        return false;
    }
    uint64_t carrier;
    watch->had_carrier = read_if(watch, "carrier", &carrier) && carrier == 1;
    read_hardware(watch);
    watch->readable = true;
    watch->reported = watch->last;
    watch->tx_at_last_rx = watch->last.tx_packets;
    watch->last_rx_ms = watch->reported_ms = now_ms;
    return true;
}

bool net_watch_sample(net_watch_t *watch, uint32_t now_ms) {
    if (!watch->readable) {
        return false;
    }
    net_watch_state_t state = NET_WATCH_OK;
    net_watch_counters_t now;
    if (!read_counters(watch, &now)) {
        state = NET_WATCH_GONE;
    } else {
        if (now.rx_packets != watch->last.rx_packets) {
            watch->last_rx_ms = now_ms;
            watch->tx_at_last_rx = now.tx_packets;
        }
        watch->last = now;
        /* Reading carrier fails on an interface that was taken down. */
        uint64_t carrier = 0;
        bool up = read_if(watch, "carrier", &carrier) && carrier == 1;
        if (up) {
            watch->had_carrier = true;
        }
        if (watch->had_carrier && !up) {
            state = NET_WATCH_LINK_DOWN;
        } else if (now_ms - watch->last_rx_ms >= NET_WATCH_SILENT_MS) {
            state = NET_WATCH_SILENT;
        }
    }
    bool changed = state != watch->state;
    watch->state = state;
    return changed;
}

/* An adapter that came back starts its counters over. */
static uint64_t since(uint64_t now, uint64_t before) {
    return now >= before ? now - before : now;
}

void net_watch_summary(net_watch_t *watch, uint32_t now_ms, char *buf, size_t size) {
    const net_watch_counters_t *n = &watch->last, *b = &watch->reported;
    uint32_t ms = now_ms - watch->reported_ms;
    if (ms == 0) {
        ms = 1;
    }
    snprintf(buf, size,
             "%s %s usb=%d rx %.1f Mb/s %" PRIu64 " pkt/s, tx %" PRIu64 " pkt/s, rx err %" PRIu64 " drop %" PRIu64
             ", tx err %" PRIu64 " drop %" PRIu64,
             watch->ifname, watch->driver[0] ? watch->driver : "?", watch->usb_mbps,
             (double) since(n->rx_bytes, b->rx_bytes) * 8.0 / 1000.0 / ms,
             since(n->rx_packets, b->rx_packets) * 1000 / ms, since(n->tx_packets, b->tx_packets) * 1000 / ms,
             since(n->rx_errors, b->rx_errors), since(n->rx_dropped, b->rx_dropped),
             since(n->tx_errors, b->tx_errors), since(n->tx_dropped, b->tx_dropped));
    watch->reported = watch->last;
    watch->reported_ms = now_ms;
}

static long read_field(const char *path, const char *name) {
    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        return -1;
    }
    char line[128];
    long value = -1;
    size_t len = strlen(name);
    while (value < 0 && fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, name, len) == 0 && line[len] == ':') {
            value = strtol(line + len + 1, NULL, 10);
        }
    }
    fclose(fp);
    return value;
}

void net_watch_resources(char *buf, size_t size) {
    int files = -1;
    DIR *dir = opendir("/proc/self/fd");
    if (dir != NULL) {
        files = 0;
        for (struct dirent *entry; (entry = readdir(dir)) != NULL;) {
            files += entry->d_name[0] != '.';
        }
        closedir(dir);
        files--; /* the one opendir holds */
    }
    long rss = read_field("/proc/self/status", "VmRSS");
    long available = read_field("/proc/meminfo", "MemAvailable");
    snprintf(buf, size, "app %ld MB, %ld threads, %d files, TV %ld MB free", rss < 0 ? -1 : rss / 1024,
             read_field("/proc/self/status", "Threads"), files, available < 0 ? -1 : available / 1024);
}
