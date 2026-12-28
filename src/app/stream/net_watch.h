#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Follows the network interface a stream arrives through, from sysfs counters any app can read, to
 * tell a dead network adapter from a host that went away. Aurora cannot reset the adapter itself:
 * that needs root.
 */

typedef enum {
    NET_WATCH_OK,
    /** Link up, yet not one packet from anyone. */
    NET_WATCH_SILENT,
    NET_WATCH_LINK_DOWN,
    /** The interface is not there any more. */
    NET_WATCH_GONE,
} net_watch_state_t;

/** This long without a packet is silence. Shorter than the 10 s the control stream waits. */
#define NET_WATCH_SILENT_MS 5000

typedef struct {
    uint64_t rx_packets, rx_bytes, rx_errors, rx_dropped;
    uint64_t tx_packets, tx_errors, tx_dropped;
} net_watch_counters_t;

typedef struct {
    char sysfs_net[64];
    char ifname[16];
    /** Kernel driver, such as r8152; empty when unknown. */
    char driver[32];
    /** Speed of the USB port in Mb/s; 0 when the interface is not on USB or it is unknown. */
    int usb_mbps;
    bool readable, had_carrier;
    net_watch_state_t state;
    net_watch_counters_t last, reported;
    /** Packets sent when the last one arrived. */
    uint64_t tx_at_last_rx;
    uint32_t last_rx_ms, reported_ms;
} net_watch_t;

/** sysfs_net is normally /sys/class/net. Returns false when the counters cannot be read. */
bool net_watch_init(net_watch_t *watch, const char *sysfs_net, const char *ifname, uint32_t now_ms);

/** Reads the counters again. Returns true when the state changed. */
bool net_watch_sample(net_watch_t *watch, uint32_t now_ms);

/** One line of rates and errors since the previous call. */
void net_watch_summary(net_watch_t *watch, uint32_t now_ms, char *buf, size_t size);

/** This process's memory, threads and open files, and the TV's free memory; -1 for what is unreadable. */
void net_watch_resources(char *buf, size_t size);
