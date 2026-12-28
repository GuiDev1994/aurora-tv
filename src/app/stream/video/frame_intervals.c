#include "frame_intervals.h"

/* Twice what is read, so the writer does not reach the entries being copied. */
#define RING 256u

static uint32_t ring[RING];
static uint32_t written;
static uint64_t last_us;

void frame_intervals_reset(void) {
    last_us = 0;
    __atomic_store_n(&written, 0, __ATOMIC_RELEASE);
}

void frame_intervals_add(uint64_t now_us) {
    if (last_us != 0 && now_us >= last_us) {
        const uint64_t gap = now_us - last_us;
        const uint32_t n = written;
        __atomic_store_n(&ring[n % RING], gap > UINT32_MAX ? UINT32_MAX : (uint32_t) gap, __ATOMIC_RELAXED);
        __atomic_store_n(&written, n + 1, __ATOMIC_RELEASE);
    }
    last_us = now_us;
}

int frame_intervals_read(uint32_t out[FRAME_INTERVALS_MAX]) {
    const uint32_t end = __atomic_load_n(&written, __ATOMIC_ACQUIRE);
    const uint32_t count = end < FRAME_INTERVALS_MAX ? end : FRAME_INTERVALS_MAX;
    for (uint32_t i = 0; i < count; i++) {
        out[i] = __atomic_load_n(&ring[(end - count + i) % RING], __ATOMIC_RELAXED);
    }
    return (int) count;
}
