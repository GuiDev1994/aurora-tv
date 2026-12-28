#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "unity.h"
#include "stream/net_watch.h"

static char sysfs[64];
static net_watch_t watch;

static void path_of(char *path, size_t size, const char *leaf) {
    snprintf(path, size, "%s/%s", sysfs, leaf);
}

static void make_dir(const char *leaf) {
    char path[256];
    path_of(path, sizeof(path), leaf);
    TEST_ASSERT_EQUAL_INT(0, mkdir(path, 0755));
}

static void write_file(const char *leaf, const char *content) {
    char path[256];
    path_of(path, sizeof(path), leaf);
    FILE *fp = fopen(path, "w");
    TEST_ASSERT_NOT_NULL(fp);
    fputs(content, fp);
    fclose(fp);
}

static void set_packets(int rx, int tx) {
    char value[16];
    snprintf(value, sizeof(value), "%d\n", rx);
    write_file("eth1/statistics/rx_packets", value);
    snprintf(value, sizeof(value), "%d\n", tx);
    write_file("eth1/statistics/tx_packets", value);
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void) st;
    (void) flag;
    (void) ftw;
    return remove(path);
}

void setUp() {
    snprintf(sysfs, sizeof(sysfs), "/tmp/aurora-sysfs-XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(sysfs));
    make_dir("eth1");
    make_dir("eth1/statistics");
    write_file("eth1/carrier", "1\n");
    set_packets(1000, 100);
    TEST_ASSERT_TRUE(net_watch_init(&watch, sysfs, "eth1", 0));
}

void tearDown() {
    nftw(sysfs, remove_entry, 8, FTW_DEPTH | FTW_PHYS);
}

void testSilentAdapter() {
    set_packets(2000, 200);
    TEST_ASSERT_FALSE(net_watch_sample(&watch, 1000));
    set_packets(2000, 300);
    TEST_ASSERT_FALSE(net_watch_sample(&watch, 5999));
    TEST_ASSERT_TRUE(net_watch_sample(&watch, 6000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_SILENT, watch.state);
    TEST_ASSERT_EQUAL_UINT(200, watch.tx_at_last_rx);
    TEST_ASSERT_FALSE(net_watch_sample(&watch, 7000));
    /* Any packet at all ends it, and so does a counter that started over. */
    set_packets(1, 301);
    TEST_ASSERT_TRUE(net_watch_sample(&watch, 8000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_OK, watch.state);
}

void testLinkDown() {
    write_file("eth1/carrier", "0\n");
    TEST_ASSERT_TRUE(net_watch_sample(&watch, 1000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_LINK_DOWN, watch.state);
    write_file("eth1/carrier", "1\n");
    TEST_ASSERT_TRUE(net_watch_sample(&watch, 2000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_OK, watch.state);
}

void testGone() {
    char path[256];
    path_of(path, sizeof(path), "eth1/statistics/rx_packets");
    remove(path);
    TEST_ASSERT_TRUE(net_watch_sample(&watch, 1000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_GONE, watch.state);
}

void testUnreadableIsNotWatched() {
    net_watch_t none;
    TEST_ASSERT_FALSE(net_watch_init(&none, sysfs, "eth9", 0));
    TEST_ASSERT_FALSE(net_watch_sample(&none, 60000));
    TEST_ASSERT_EQUAL_INT(NET_WATCH_OK, none.state);
}

void testUsbHardware() {
    char target[256], link[256];
    make_dir("usb1");
    make_dir("usb1/1-1:1.0");
    make_dir("r8152");
    write_file("usb1/idVendor", "0bda\n");
    write_file("usb1/speed", "480\n");
    path_of(target, sizeof(target), "usb1/1-1:1.0");
    path_of(link, sizeof(link), "eth1/device");
    TEST_ASSERT_EQUAL_INT(0, symlink(target, link));
    path_of(target, sizeof(target), "r8152");
    path_of(link, sizeof(link), "usb1/1-1:1.0/driver");
    TEST_ASSERT_EQUAL_INT(0, symlink(target, link));
    TEST_ASSERT_TRUE(net_watch_init(&watch, sysfs, "eth1", 0));
    TEST_ASSERT_EQUAL_STRING("r8152", watch.driver);
    TEST_ASSERT_EQUAL_INT(480, watch.usb_mbps);
}

void testSummary() {
    char line[256];
    write_file("eth1/statistics/rx_bytes", "10000000\n");
    write_file("eth1/statistics/rx_errors", "7\n");
    set_packets(11000, 1100);
    net_watch_sample(&watch, 1000);
    net_watch_summary(&watch, 1000, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("eth1 ? usb=0 rx 80.0 Mb/s 10000 pkt/s, tx 1000 pkt/s, rx err 7 drop 0, "
                             "tx err 0 drop 0", line);
}

void testResources() {
    char line[128];
    net_watch_resources(line, sizeof(line));
    TEST_ASSERT_NULL_MESSAGE(strstr(line, "-1"), line);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(testSilentAdapter);
    RUN_TEST(testLinkDown);
    RUN_TEST(testGone);
    RUN_TEST(testUnreadableIsNotWatched);
    RUN_TEST(testUsbHardware);
    RUN_TEST(testSummary);
    RUN_TEST(testResources);
    return UNITY_END();
}
