/* SPDX-License-Identifier: MIT
 * FFmpeg splits a VP9 superframe into VA pictures. The HiSilicon IL
 * component accepts the original packet, including its size index.
 * Support Profile 0 hidden predictors followed by one visible picture.
 * Never synthesize a visible surface for an unshown picture.
 */
#ifndef L540_VP9_PACKET
#define L540_VP9_PACKET
#include <stdint.h>
#include <string.h>

struct vp9_group {
    uint32_t sizes[8];
    unsigned count, used;
    uint8_t data[MAX_BYTES];
};
/* Return -1 on error, 0 while staging, 1 when ready. Error is terminal. */
static inline int pack_vp9(struct vp9_group *g, int show, const uint8_t **data, uint32_t *n)
{
    if (!g || !data || !*data || !n || !*n || *n > MAX_BYTES ||
        g->count > 7 || (!show && g->count == 7) || g->used > MAX_BYTES - *n)
        return -1;
    uint8_t header = (*data)[0];
    if ((header & 0xf8) != 0x80 || !!(header & 2) != show)
        return -1;
    if (!g->count && show)
        return 1;
    memcpy(g->data + g->used, *data, *n);
    g->sizes[g->count++] = *n;
    g->used += *n;
    if (!show)
        return 0;

    uint32_t largest = 0;
    for (unsigned i = 0; i < g->count; ++i)
        if (g->sizes[i] > largest)
            largest = g->sizes[i];
    unsigned width = 1;
    while (width < 4 && (largest >> (8 * width)) != 0)
        ++width;
    if (g->used > MAX_BYTES - 2 - g->count * width)
        return -1;
    const uint8_t marker = 0xc0 | ((width - 1) << 3) | (g->count - 1);
    g->data[g->used++] = marker;
    for (unsigned i = 0; i < g->count; ++i)
        for (unsigned j = 0; j < width; ++j)
            g->data[g->used++] = g->sizes[i] >> (8 * j);
    g->data[g->used++] = marker;
    *data = g->data;
    *n = g->used;
    g->used = g->count = 0;
    return 1;
}
#endif
