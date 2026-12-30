/* SPDX-License-Identifier: MIT
 * Decoder-side framing policy, independent of the VA request's dimensions.
 * No access to the device until an entire visible group passes these checks.
 * Entropy-coded payload decoding remains the job of the isolated VDEC.
 */
#ifndef L540_VALIDATE_H
#define L540_VALIDATE_H
#define GST_USE_UNSTABLE_API
#include <gst/codecparsers/gstvp9parser.h>
#include "wire.h"
#include "size.h"
struct stream_check {
    GstVp9Parser *parser;
    uint64_t pictures, hidden, keys;
};
static inline int check_group(struct stream_check *s, const uint8_t *data, uint32_t n, unsigned w,
                              unsigned h)
{
    if (!s || !data || !n || n > MAX_BYTES || !stream_size(w, h))
        return __LINE__;
    if (!s->parser)
        s->parser = gst_vp9_parser_new();
    if (!s->parser)
        return __LINE__;
    GstVp9SuperframeInfo idx = {0};
    if (gst_vp9_parser_parse_superframe_info(s->parser, &idx, data, n) != GST_VP9_PARSER_OK ||
        !idx.frames_in_superframe || idx.frames_in_superframe > 8 || idx.superframe_index_size >= n)
        return __LINE__;
    unsigned count = idx.frames_in_superframe;
    if (idx.superframe_index_size) {
        if (idx.bytes_per_framesize < 1 || idx.bytes_per_framesize > 4 ||
            idx.superframe_index_size != 2 + count * idx.bytes_per_framesize ||
            data[n - idx.superframe_index_size] != data[n - 1])
            return __LINE__;
    } else if (count != 1)
        return __LINE__;
    unsigned left = n - idx.superframe_index_size;
    for (unsigned i = 0; i < count; i++) {
        unsigned len = idx.frame_sizes[i];
        if (!len || len > left || (data[0] & 0xf8) != 0x80)
            return __LINE__;
        GstVp9FrameHdr f = {0};
        if (gst_vp9_parser_parse_frame_header(s->parser, &f, data, len) != GST_VP9_PARSER_OK ||
            f.profile != 0 || f.show_existing_frame || f.width != w || f.height != h ||
            s->parser->bit_depth != 8 || s->parser->subsampling_x != 1 ||
            s->parser->subsampling_y != 1 || !!f.show_frame != (i + 1 == count) ||
            (!s->pictures && f.frame_type) ||
            (f.display_size_enabled && (f.display_width != w || f.display_height != h)))
            return __LINE__;
        if (!f.frame_header_length_in_bytes || f.frame_header_length_in_bytes >= len ||
            !f.first_partition_size ||
            f.first_partition_size >= len - f.frame_header_length_in_bytes ||
            (unsigned)f.log2_tile_rows > 2 || (unsigned)f.log2_tile_columns > 6)
            return __LINE__;
        const unsigned tiles = 1u << (f.log2_tile_rows + f.log2_tile_columns);
        unsigned off = f.frame_header_length_in_bytes + f.first_partition_size;
        for (unsigned j = 1; j < tiles; j++) {
            if (len - off <= 4)
                return __LINE__;
            const uint8_t *p = data + off;
            uint32_t bytes =
                ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
            off += 4;
            if (!bytes || bytes >= len - off)
                return __LINE__;
            off += bytes;
        }
        s->pictures++;
        s->keys += !f.frame_type;
        s->hidden += !f.show_frame;
        data += len;
        left -= len;
    }
    return left ? __LINE__ : 0;
}
/* After *any* validation failure discard the parser and the entire context. */
static inline void end_check(struct stream_check *s)
{
    if (s->parser)
        gst_vp9_parser_free(s->parser);
    *s = (struct stream_check){0};
}
#endif
