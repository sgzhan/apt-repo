/* SPDX-License-Identifier: MIT */
#ifndef L540_SIZE_H
#define L540_SIZE_H
enum { LANES = 3, MIN_WIDTH = 256, MIN_HEIGHT = 144 };
static inline int stream_size(unsigned w, unsigned h)
{
    return w >= MIN_WIDTH && h >= MIN_HEIGHT && w <= 3840 && h <= 2160 && !((w | h) & 1);
}
#endif
