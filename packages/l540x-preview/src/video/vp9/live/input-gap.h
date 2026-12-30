/* SPDX-License-Identifier: MIT
 * One observation per transition, never a watchdog. A lack of input can
 * mean pause, backpressure, seek, or depleted media. Never flush a VDEC
 * reference chain just because a caller has stopped submitting pictures.
 */
#ifndef L540_INPUT_GAP_H
#define L540_INPUT_GAP_H

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#define GAP_IDLE_MS 3000u

struct input_gap {
    uint64_t last_us;
    uint64_t arrival_us;
    int reported;
};

static uint64_t gap_clock(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        return 0;
    return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u;
}

static void gap_log(const struct input_gap *g, const char *phase, unsigned epoch, unsigned seq,
                    uint64_t now)
{
    uint64_t input = g->arrival_us ? g->arrival_us : now;
    uint64_t gap = input > g->last_us ? input - g->last_us : 0;
    uint64_t decode = now > input ? now - input : 0;
    fprintf(stderr,
            "GAP epoch=%u frames=%u mono_ms=%" PRIu64 " wait_ms=%" PRIu64
            " frame_us=%" PRIu64 " phase=%s\n",
            epoch, seq, now / 1000u, gap / 1000u, decode, phase);
}

/* Use an infinite poll before the first output and after the one idle report.
 * Release messages can arrive without a new picture. They must not restart
 * the timer. Bound the additional wakeups to one per idle period. */
static int gap_poll_ms(struct input_gap *g, unsigned epoch, unsigned seq)
{
    if (!g->last_us || g->reported)
        return -1;
    uint64_t now = gap_clock();
    if (now < g->last_us)
        return -1;
    uint64_t elapsed = (now - g->last_us) / 1000u;
    if (elapsed < GAP_IDLE_MS)
        return (int)(GAP_IDLE_MS - elapsed);
    g->reported = 1;
    gap_log(g, "idle", epoch, seq, now);
    return -1;
}

static void gap_input(struct input_gap *g, unsigned epoch, unsigned seq)
{
    if (!g->last_us)
        return;
    uint64_t now = gap_clock();
    if (now < g->last_us)
        return;
    if (!g->reported && (now - g->last_us) / 1000u >= GAP_IDLE_MS) {
        g->reported = 1;
        gap_log(g, "idle", epoch, seq, now);
    }
    if (g->reported) {
        g->arrival_us = now;
        gap_log(g, "input", epoch, seq, now);
    }
}

static void gap_output(struct input_gap *g, unsigned epoch, unsigned seq)
{
    uint64_t now = gap_clock();
    if (g->reported && g->arrival_us && now >= g->arrival_us)
        gap_log(g, "output", epoch, seq, now);
    *g = (struct input_gap){.last_us = now};
}

#endif
