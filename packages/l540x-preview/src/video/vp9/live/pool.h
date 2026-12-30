/* SPDX-License-Identifier: MIT
 * A pool entry has a single owner. RESTART precedes the next frame in the
 * byte stream so the worker cannot decode across a stream boundary. */
#ifndef L540_POOL_H
#define L540_POOL_H
#include <limits.h>
static atomic_int pool[LANES] = {[0 ... LANES - 1] = -1};
static int registered;
static int stream_mode(const char *want)
{
    const char *mode = getenv("L540_VP9_MODE");
    return mode && !strcmp(want, mode);
}
static unsigned frame_limit(void) { return UINT_MAX; }
static int borrow(void)
{
    for (unsigned i = 0; i < LANES; i++) {
        int fd = atomic_exchange(&pool[i], -1);
        if (fd >= 0)
            return fd;
    }
    return -1;
}
static int park(int fd)
{
    for (unsigned i = 0; i < LANES; i++) {
        int empty = -1;
        if (atomic_compare_exchange_strong(&pool[i], &empty, fd))
            return 1;
    }
    return 0;
}
#endif
