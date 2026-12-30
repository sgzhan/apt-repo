/* SPDX-License-Identifier: MIT
 * Two builds: exact offline fixtures (default), or bounded streaming.
 * Only VLD Profile 0, linear NV12 and independently owned VA decode contexts.
 * No decoder-device I/O or vendor OpenMAX libraries in Firefox.
 */
#define _GNU_SOURCE
#include "wire.h"
#include "packet.h"
#ifdef L540_STREAM
#include "live/size.h"
#define VA_MIN_W MIN_WIDTH
#define VA_MIN_H MIN_HEIGHT
#else
#define VA_MIN_W 640
#define VA_MIN_H 360
#endif
#include <va/va.h>
#include <va/va_backend.h>
#include <va/va_drmcommon.h>
#include <drm_fourcc.h>
#include <linux/dma-buf.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/mman.h>

#define CTX VADriverContextP ctx
#define D ((struct driver *)ctx->pDriverData)
#define OK VA_STATUS_SUCCESS
#define BAD VA_STATUS_ERROR_INVALID_PARAMETER
#define SURFERR VA_STATUS_ERROR_INVALID_SURFACE
#define MEMERR VA_STATUS_ERROR_ALLOCATION_FAILED
#define BUFERR VA_STATUS_ERROR_INVALID_BUFFER
#define CHECK(e, why)                                                                              \
    do {                                                                                           \
        if (!(e)) {                                                                                \
            fprintf(stderr, "L540 VA %s:%d rejected (%s)\n", __func__, __LINE__, #e);              \
            return why;                                                                            \
        }                                                                                          \
    } while (0)
#include "va-state.h"
static const VAImageFormat nv12 = {
    .fourcc = VA_FOURCC_NV12, .byte_order = VA_LSB_FIRST, .bits_per_pixel = 12};
static int valid_size(unsigned w, unsigned h)
{
#ifdef L540_STREAM
    return stream_size(w, h);
#else
    return (w == 640 && h == 360) || (w == 3840 && h == 2160);
#endif
}
static struct surface *surface(CTX, VASurfaceID id)
{
    return id >= 1 && id <= MAX_SLOTS && D->surf[id - 1].w ? &D->surf[id - 1] : NULL;
}
static struct buffer *buffer(CTX, VABufferID id)
{
    return id >= 1 && id <= MAX_BUF && D->buf[id - 1].p ? &D->buf[id - 1] : NULL;
}
static int send_op(struct decode *ch, unsigned op, unsigned slot, unsigned size)
{
    struct request q = {MAGIC, op, slot, ch->seq, ch->w, ch->h, size};
    return transfer(ch->sock, &q, sizeof(q), 1);
}
#ifdef L540_STREAM
#include "live/pool.h"
#else
static atomic_int prepared_fd = -1;
static int frame_limit(void)
{
    const char *v = getenv("L540_VP9_FRAMES");
    return v && !strcmp(v, "576") ? 576 : 96;
}
#endif
static void reset(CTX, struct decode *ch)
{
    if (ch->sock >= 0) {
#ifdef L540_STREAM
        if (send_op(ch, RESTART, 0, 0) || !park(ch->sock))
            close(ch->sock);
#else
        int restart = getenv("L540_VP9_CHANNEL") && ch->seq && ch->seq < (unsigned)frame_limit();
        int rc = send_op(ch, restart ? RESTART : FINISH, 0, 0);
        int empty = -1;
        if (rc || !restart || !atomic_compare_exchange_strong(&prepared_fd, &empty, ch->sock)) {
            close(ch->sock);
        } else {
            fprintf(stderr, "L540 VA retired seq=%u\n", ch->seq);
        }
#endif
        ch->sock = -1;
    }
    ch->opened = 0;
    ch->group.count = ch->group.used = 0;
    ch->target = 0;
    for (unsigned i = 0; i < MAX_SLOTS; i++)
        if (D->surf[i].owner == ch) {
            if (D->surf[i].fd >= 0)
                close(D->surf[i].fd);
            D->surf[i].fd = -1;
            D->surf[i].owner = NULL;
        }
    for (unsigned i = 0; i < MAX_BUF; i++)
        if (D->buf[i].owner == ch)
            D->buf[i].owner = NULL;
}
static VAStatus d_vaTerminate(CTX)
{
    LOCK_OBJECTS;
    if (!D)
        return OK;
    for (unsigned i = 0; i < MAX_CTX; i++)
        reset(ctx, &D->streams[i]);
    for (int i = 0; i < MAX_BUF; i++)
        free(D->buf[i].p);
    free(D);
    ctx->pDriverData = NULL;
    return OK;
}
static VAStatus d_vaQueryConfigProfiles(CTX, VAProfile *p, int *n)
{
    CHECK(n, BAD);
    if (p)
        *p = VAProfileVP9Profile0;
    *n = 1;
    return OK;
}
static VAStatus d_vaQueryConfigEntrypoints(CTX, VAProfile p, VAEntrypoint *e, int *n)
{
    CHECK(n, BAD);
    *n = 0;
    if (p != VAProfileVP9Profile0)
        return VA_STATUS_ERROR_UNSUPPORTED_PROFILE;
    if (e)
        *e = VAEntrypointVLD;
    *n = 1;
    return OK;
}
static VAStatus d_vaGetConfigAttributes(CTX, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n)
{
    CHECK(p == VAProfileVP9Profile0, VA_STATUS_ERROR_UNSUPPORTED_PROFILE);
    CHECK(e == VAEntrypointVLD, VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT);
    CHECK(n >= 0 && (!n || a), BAD);
    for (int j = 0; j < n; j++) {
        switch (a[j].type) {
        case VAConfigAttribRTFormat:
            a[j].value = PLANAR;
            break;
        case VAConfigAttribMaxPictureWidth:
            a[j].value = 3840;
            break;
        case VAConfigAttribMaxPictureHeight:
            a[j].value = 2160;
            break;
        case VAConfigAttribDecSliceMode:
            a[j].value = VA_DEC_SLICE_MODE_NORMAL;
            break;
        default:
            a[j].value = VA_ATTRIB_NOT_SUPPORTED;
        }
    }
    return OK;
}
static VAStatus d_vaCreateConfig(CTX, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n,
                                 VAConfigID *id)
{
    CHECK(p == VAProfileVP9Profile0, VA_STATUS_ERROR_UNSUPPORTED_PROFILE);
    CHECK(e == VAEntrypointVLD, VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT);
    CHECK(id && n >= 0 && (!n || a), BAD);
    for (int i = 0; i < n; i++)
        CHECK(
            (a[i].type == VAConfigAttribRTFormat && a[i].value == PLANAR) ||
                (a[i].type == VAConfigAttribDecSliceMode && a[i].value == VA_DEC_SLICE_MODE_NORMAL),
            VA_STATUS_ERROR_ATTR_NOT_SUPPORTED);
    *id = CONFIG;
    return OK;
}
static VAStatus d_vaDestroyConfig(CTX, VAConfigID id)
{
    return id == CONFIG ? OK : VA_STATUS_ERROR_INVALID_CONFIG;
}
static VAStatus d_vaQueryConfigAttributes(CTX, VAConfigID id, VAProfile *p, VAEntrypoint *e,
                                          VAConfigAttrib *a, int *n)
{
    CHECK(id == CONFIG && p && e && n, BAD);
    *p = VAProfileVP9Profile0;
    *e = VAEntrypointVLD;
    *n = 1;
    if (a)
        *a = (VAConfigAttrib){.type = VAConfigAttribRTFormat, .value = PLANAR};
    return OK;
}
static VAStatus d_vaQuerySurfaceAttributes(CTX, VAConfigID cfg, VASurfaceAttrib *a, unsigned *n)
{
    CHECK(cfg == CONFIG && n, BAD);
    static const struct {
        VASurfaceAttribType type;
        int value;
    } attr[] = {{VASurfaceAttribPixelFormat, VA_FOURCC_NV12},
                {VASurfaceAttribMinWidth, VA_MIN_W},
                {VASurfaceAttribMinHeight, VA_MIN_H},
                {VASurfaceAttribMaxWidth, 3840},
                {VASurfaceAttribMaxHeight, 2160},
                {VASurfaceAttribMemoryType, VA_SURFACE_ATTRIB_MEM_TYPE_VA}};
    unsigned len = sizeof(attr) / sizeof(attr[0]);
    if (a && *n < len) {
        *n = len;
        return VA_STATUS_ERROR_MAX_NUM_EXCEEDED;
    }
    *n = len;
    if (a)
        for (unsigned j = 0; j < len; j++)
            a[j] = (VASurfaceAttrib){
                .type = attr[j].type,
                .flags = VA_SURFACE_ATTRIB_GETTABLE |
                         ((j == 0 || j == 5) ? VA_SURFACE_ATTRIB_SETTABLE : 0),
                .value = {.type = VAGenericValueTypeInteger, .value.i = attr[j].value}};
    return OK;
}
static VAStatus d_vaCreateSurfaces2(CTX, unsigned fmt, unsigned w, unsigned h, VASurfaceID *ids,
                                    unsigned n, VASurfaceAttrib *a, unsigned m)
{
    LOCK_OBJECTS;
    CHECK(fmt == PLANAR, VA_STATUS_ERROR_UNSUPPORTED_RT_FORMAT);
    CHECK(w >= VA_MIN_W && h >= VA_MIN_H && w <= 4096 && h <= 2304 && !(w % 2) && !(h % 2) && ids &&
              n <= MAX_SLOTS && (!m || a),
          BAD);
    // Bookworm's VAAPI hwframes pool leaves the type tag unset for its NV12
    // pixel format. Accept only that precise value, never an arbitrary pointer.
    for (unsigned i = 0; i < m; i++)
        CHECK((a[i].value.type == VAGenericValueTypeInteger ||
               (a[i].type == VASurfaceAttribPixelFormat && a[i].value.type == 0)) &&
                  ((a[i].type == VASurfaceAttribPixelFormat &&
                    a[i].value.value.i == VA_FOURCC_NV12) ||
                   (a[i].type == VASurfaceAttribMemoryType &&
                    a[i].value.value.i == VA_SURFACE_ATTRIB_MEM_TYPE_VA)),
              VA_STATUS_ERROR_ATTR_NOT_SUPPORTED);
    unsigned left = 0;
    for (int i = 0; i < MAX_SLOTS; i++)
        left += !D->surf[i].w;
    CHECK(n <= left, MEMERR);
    unsigned k = 0;
    for (unsigned i = 0; i < n; i++) {
        while (k < MAX_SLOTS && D->surf[k].w)
            k++;
        D->surf[k] = (struct surface){.w = w, .h = h, .fd = -1};
        ids[i] = ++k;
    }
    return OK;
}
static VAStatus d_vaCreateSurfaces(CTX, int w, int h, int fmt, int n, VASurfaceID *ids)
{
    return d_vaCreateSurfaces2(ctx, fmt, w, h, ids, n, NULL, 0);
}
static VAStatus d_vaDestroySurfaces(CTX, VASurfaceID *ids, int n)
{
    LOCK_OBJECTS;
    CHECK(ids && n >= 0 && n <= MAX_SLOTS, BAD);
    for (int j = 0; j < n; j++) {
        struct surface *s = surface(ctx, ids[j]);
        CHECK(s, SURFERR);
        if (s->fd >= 0) {
            if (s->owner && s->owner->sock >= 0)
                send_op(s->owner, RELEASE, ids[j] - 1, 0);
            close(s->fd);
        }
        *s = (struct surface){.fd = -1};
    }
    return OK;
}
/* Pre-authorized media channel, never a device fd. No function interposition
 * or changes to browser policies. Each decoder owns an independent worker. */
static int connect_decoder(unsigned lane)
{
    int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        fprintf(stderr, "L540 VA channel unavailable errno=%d\n", errno);
        return -1;
    }
    struct sockaddr_un target = address;
#ifdef L540_STREAM
    target.sun_path[sizeof("/run/l540-vp9/decode") - 1] = '0' + lane;
#endif
    if (connect(sock, (const struct sockaddr *)&target, sizeof(target)) || limits(sock)) {
        fprintf(stderr, "L540 VA worker unavailable errno=%d\n", errno);
        close(sock);
        return -1;
    }
    return sock;
}
__attribute__((constructor)) static void media_session(int argc, char **argv, char **envp)
{
#ifdef L540_STREAM
    if (!getuid() || !stream_mode("browser") || argc < 3 || !argv || !argv[0] ||
        strcmp(argv[argc - 1], "rdd") || !access("/dev/vcodec_vdec", F_OK) ||
        !access("/dev/dri/card0", F_OK) || access("/run/l540-vp9/decode0", F_OK))
        return;
#else
    if (!getuid() || !getenv("L540_OFFLINE_VP9") ||
        strcmp(getenv("L540_OFFLINE_VP9"), "synthetic") || !getenv("L540_VP9_CHANNEL") ||
        strcmp(getenv("L540_VP9_CHANNEL"), "fixture") || argc < 3 || !argv || !argv[0] ||
        strcmp(argv[argc - 1], "rdd") || access("/dev/vcodec_vdec", F_OK) == 0 ||
        access("/dev/dri/card0", F_OK) == 0 || access("/kit/film.html", R_OK) != 0)
        return;
#endif
    int child = 0;
    for (int i = 1; i < argc; i++)
        child |= !strcmp(argv[i], "-contentproc");
    if (child) {
        /* Firefox verifies the textures in the decoder process. Use Debian's
         * system EGL there; only WebRender needs the proprietary graphics stack. */
        if (getenv("L540_VP9_MESA")) {
            if (!dlopen("/usr/lib/l540-rdd-GL.so", RTLD_NOW | RTLD_LOCAL)) {
                fprintf(stderr, "L540 VA Mesa GL dispatch: %s\n", dlerror());
                return;
            }
            const char *libnames[] = {"libgbm.so.1", "libEGL.so.1", "libGLESv2.so.2", NULL};
            setenv("MESA_LOADER_DRIVER_OVERRIDE", "kms_swrast", 1);
            setenv("GALLIUM_DRIVER", "llvmpipe", 1);
            setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
            setenv("LP_NUM_THREADS", "2", 1);
            for (int n = 0; libnames[n]; n++) {
                char path[192];
                snprintf(path, sizeof(path), "/usr/lib/aarch64-linux-gnu/%s", libnames[n]);
                if (!dlopen(path, RTLD_NOW | RTLD_LOCAL)) {
                    fprintf(stderr, "L540 VA display loader error: %s\n", dlerror());
                    return;
                }
            }
            fprintf(stderr, "L540 VA RDD Mesa enabled\n");
        }
#ifdef L540_STREAM
        for (unsigned i = 0; i < LANES; i++)
            pool[i] = connect_decoder(i);
        registered = 1;
#else
        prepared_fd = connect_decoder(0);
        fprintf(stderr, "L540 VA private decoder channel=%s\n",
                prepared_fd >= 0 ? "ready" : "unavailable");
#endif
    }
}
__attribute__((destructor)) static void drop_session(void)
{
#ifdef L540_STREAM
    for (unsigned i = 0; i < LANES; i++)
        if (pool[i] >= 0)
            close(pool[i]);
#else
    if (prepared_fd >= 0)
        close(prepared_fd);
#endif
}
static VAStatus d_vaCreateContext(CTX, VAConfigID cfg, int w, int h, int flags, VASurfaceID *ids,
                                  int n, VAContextID *id)
{
    LOCK_OBJECTS;
    fprintf(stderr, "L540 VA CreateContext %dx%d targets=%d\n", w, h, n);
    CHECK(cfg == CONFIG && id && n >= 0 && n <= MAX_SLOTS && (!n || ids), BAD);
    CHECK(valid_size(w, h), VA_STATUS_ERROR_RESOLUTION_NOT_SUPPORTED);
    unsigned k;
    for (k = 0; k < MAX_CTX && D->streams[k].opened; k++) {}
    CHECK(k < MAX_CTX, VA_STATUS_ERROR_MAX_NUM_EXCEEDED);
    struct decode *ch = &D->streams[k];
    for (int i = 0; i < n; i++) {
        struct surface *s = surface(ctx, ids[i]);
        CHECK(s && !s->owner, SURFERR);
    }
#ifdef L540_STREAM
    CHECK((stream_mode("browser") && registered) || stream_mode("compare"),
          VA_STATUS_ERROR_OPERATION_FAILED);
    int sock = borrow();
    if (sock < 0 && stream_mode("compare"))
        sock = connect_decoder(0);
#else
    int sock = atomic_exchange(&prepared_fd, -1);
    if (sock < 0 && !getenv("L540_VP9_CHANNEL"))
        sock = connect_decoder(0);
#endif
    CHECK(sock >= 0, VA_STATUS_ERROR_OPERATION_FAILED);
    ch->sock = sock;
    ch->opened = 1;
    ch->seq = 0;
    ch->w = w;
    ch->h = h;
    for (int i = 0; i < n; i++)
        surface(ctx, ids[i])->owner = ch;
    *id = k + 1;
    return OK;
}
static VAStatus d_vaDestroyContext(CTX, VAContextID id)
{
    LOCK_OBJECTS;
    struct decode *ch = decoder(ctx, id);
    CHECK(ch, VA_STATUS_ERROR_INVALID_CONTEXT);
    reset(ctx, ch);
    return OK;
}

static VAStatus d_vaCreateBuffer(CTX, VAContextID id, VABufferType type, unsigned bytes, unsigned n,
                                 void *src, VABufferID *result)
{
    LOCK_OBJECTS;
    struct decode *ch = decoder(ctx, id);
    CHECK(result && n == 1 && bytes, BAD);
    if (type == VAImageBufferType)
        CHECK(bytes <= 4096 * 2304 * 3 / 2, BAD);
    else {
        CHECK(ch, VA_STATUS_ERROR_INVALID_CONTEXT);
        CHECK((type == VAPictureParameterBufferType &&
               bytes == sizeof(VADecPictureParameterBufferVP9)) ||
                  (type == VASliceParameterBufferType &&
                   bytes == sizeof(VASliceParameterBufferVP9)) ||
                  (type == VASliceDataBufferType && bytes <= MAX_BYTES),
              VA_STATUS_ERROR_UNSUPPORTED_BUFFERTYPE);
    }
    for (unsigned i = 0; i < MAX_BUF; i++)
        if (!D->buf[i].p) {
            void *p = calloc(1, bytes);
            CHECK(p, MEMERR);
            if (src)
                memcpy(p, src, bytes);
            D->buf[i] = (struct buffer){.type = type, .p = p, .n = bytes, .owner = ch};
            *result = i + 1;
            return OK;
        }
    return MEMERR;
}
static VAStatus d_vaDestroyBuffer(CTX, VABufferID id)
{
    LOCK_OBJECTS;
    struct buffer *b = buffer(ctx, id);
    CHECK(b, BUFERR);
    free(b->p);
    *b = (struct buffer){0};
    return OK;
}
static VAStatus d_vaMapBuffer(CTX, VABufferID id, void **p)
{
    LOCK_OBJECTS;
    struct buffer *b = buffer(ctx, id);
    CHECK(b && p, BUFERR);
    *p = b->p;
    return OK;
}
static VAStatus d_vaUnmapBuffer(CTX, VABufferID id)
{
    LOCK_OBJECTS;
    return buffer(ctx, id) ? OK : BUFERR;
}
static VAStatus d_vaBeginPicture(CTX, VAContextID id, VASurfaceID sid)
{
    LOCK_OBJECTS;
    struct decode *ch = decoder(ctx, id);
    CHECK(ch && !ch->target && ch->seq < (unsigned)frame_limit(), BAD);
    struct surface *s = surface(ctx, sid);
    CHECK(s && (!s->owner || s->owner == ch) && s->w >= ch->w && s->h >= ch->h, SURFERR);
    s->owner = ch;
    ch->target = sid;
    ch->packet = 0;
    ch->has_pic = ch->has_slice = 0;
    return OK;
}
static VAStatus d_vaRenderPicture(CTX, VAContextID id, VABufferID *list, int n)
{
    LOCK_OBJECTS;
    struct decode *ch = decoder(ctx, id);
    CHECK(ch && ch->target && list && n > 0 && n <= MAX_BUF, BAD);
    for (int i = 0; i < n; i++) {
        struct buffer *b = buffer(ctx, list[i]);
        CHECK(b && b->owner == ch, BUFERR);
        switch (b->type) {
        case VAPictureParameterBufferType: {
            const VADecPictureParameterBufferVP9 *p = b->p;
            CHECK(!ch->has_pic && p->frame_width == ch->w && p->frame_height == ch->h &&
                      p->profile == 0 && p->bit_depth == 8,
                  BAD);
            ch->visible = p->pic_fields.bits.show_frame;
            ch->has_pic = 1;
            break;
        }
        case VASliceParameterBufferType: {
            const VASliceParameterBufferVP9 *p = b->p;
            CHECK(!ch->has_slice && p->slice_data_flag == VA_SLICE_DATA_FLAG_ALL &&
                      !p->slice_data_offset,
                  BAD);
            ch->has_slice = 1;
            ch->bytes = p->slice_data_size;
            break;
        }
        case VASliceDataBufferType:
            CHECK(!ch->packet, BAD);
            ch->packet = list[i];
            break;
        default:
            return VA_STATUS_ERROR_UNSUPPORTED_BUFFERTYPE;
        }
    }
    return OK;
}
static VAStatus d_vaEndPicture(CTX, VAContextID id)
{
    LOCK_OBJECTS;
    struct decode *ch = decoder(ctx, id);
    CHECK(ch && ch->target && ch->has_pic && ch->has_slice, BAD);
    struct buffer *b = buffer(ctx, ch->packet);
    struct surface *s = surface(ctx, ch->target);
    CHECK(b && b->owner == ch && b->type == VASliceDataBufferType &&
              b->n == ch->bytes && s && s->owner == ch, BUFERR);
    const uint8_t *payload = b->p;
    uint32_t length = b->n;
#ifdef L540_STREAM
    /* A discontinuity can abandon an unshown predictor in a decoder which
     * stays open. A keyframe starts a new prediction chain unconditionally. */
    if (length && (payload[0] & 0xfc) == 0x80)
        ch->group.count = ch->group.used = 0;
#endif
    int ready = pack_vp9(&ch->group, ch->visible, &payload, &length);
    CHECK(ready >= 0, VA_STATUS_ERROR_DECODING_ERROR);
    if (s->fd >= 0) {
        if (!ready)
            CHECK(!send_op(ch, RELEASE, ch->target - 1, 0), VA_STATUS_ERROR_DECODING_ERROR);
        close(s->fd);
        s->fd = -1;
    }
    unsigned slot = ch->target - 1;
    if (!ready) {
#ifndef L540_STREAM
        fprintf(stderr, "L540 VA staged hidden before seq=%u slot=%u\n", ch->seq, slot);
#endif
        ch->target = 0;
        return OK;
    }
    CHECK(!send_op(ch, FRAME, slot, length) && !transfer(ch->sock, (void *)payload, length, 1),
          VA_STATUS_ERROR_DECODING_ERROR);
    struct response r = {0};
    int fd = get_frame(ch->sock, &r);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || st.st_size != 4096 * 2304 * 3 / 2 || r.magic != MAGIC ||
        r.slot != slot || r.sequence != ch->seq || r.width != ch->w || r.height != ch->h ||
        r.pitch != 4096 || r.rows != 2304 || r.allocation != st.st_size) {
        if (fd >= 0)
            close(fd);
        return VA_STATUS_ERROR_DECODING_ERROR;
    }
    s->r = r;
    s->fd = fd;
    ch->target = 0;
#ifndef L540_STREAM
    fprintf(stderr, "L540 VA complete seq=%u slot=%u\n", ch->seq, slot);
#endif
    ch->seq++;
    return OK;
}
static VAStatus d_vaSyncSurface(CTX, VASurfaceID id)
{
    LOCK_OBJECTS;
    struct surface *s = surface(ctx, id);
    return s && s->fd >= 0 ? OK : SURFERR;
}
static VAStatus d_vaSyncSurface2(CTX, VASurfaceID id, uint64_t ns)
{
    return d_vaSyncSurface(ctx, id);
}
static VAStatus d_vaQuerySurfaceStatus(CTX, VASurfaceID id, VASurfaceStatus *p)
{
    LOCK_OBJECTS;
    CHECK(surface(ctx, id) && p, SURFERR);
    struct decode *ch = surface(ctx, id)->owner;
    *p = ch && id == ch->target ? VASurfaceRendering : VASurfaceReady;
    return OK;
}
static VAStatus d_vaQueryImageFormats(CTX, VAImageFormat *fmt, int *n)
{
    CHECK(n, BAD);
    *n = 1;
    if (fmt)
        *fmt = nv12;
    return OK;
}
static VAStatus d_vaCreateImage(CTX, VAImageFormat *fmt, int w, int h, VAImage *image)
{
    LOCK_OBJECTS;
    CHECK(image && fmt && fmt->fourcc == VA_FOURCC_NV12 && w >= 1 && h >= 1 && !(w % 2) &&
              !(h % 2) && w <= 4096 && h <= 2304,
          BAD);
    unsigned n = w * h * 3 / 2;
    VABufferID id;
    VAStatus rc = d_vaCreateBuffer(ctx, 0, VAImageBufferType, n, 1, NULL, &id);
    if (rc)
        return rc;
    *image = (VAImage){.image_id = id,
                       .buf = id,
                       .width = w,
                       .height = h,
                       .format = nv12,
                       .data_size = n,
                       .num_planes = 2,
                       .pitches = {w, w},
                       .offsets = {0, w * h}};
    buffer(ctx, id)->image = *image;
    return OK;
}
static VAStatus d_vaDestroyImage(CTX, VAImageID id)
{
    LOCK_OBJECTS;
    struct buffer *b = buffer(ctx, id);
    CHECK(b && b->type == VAImageBufferType, VA_STATUS_ERROR_INVALID_IMAGE);
    return d_vaDestroyBuffer(ctx, id);
}
static VAStatus d_vaGetImage(CTX, VASurfaceID sid, int x, int y, unsigned w, unsigned h,
                             VAImageID id)
{
    LOCK_OBJECTS;
    const struct surface *s = surface(ctx, sid);
    struct buffer *b = buffer(ctx, id);
    CHECK(s && s->fd >= 0 && b && b->type == VAImageBufferType && x == 0 && y == 0 &&
              w >= s->r.width && h >= s->r.height && w <= b->image.width && h <= b->image.height,
          BAD);
#ifdef L540_STREAM
    CHECK(stream_mode("compare"), VA_STATUS_ERROR_UNIMPLEMENTED);
#else
    CHECK(!getenv("L540_VP9_CHANNEL"), VA_STATUS_ERROR_UNIMPLEMENTED);
#endif
    void *map = mmap(NULL, s->r.allocation, PROT_READ, MAP_SHARED, s->fd, 0);
    CHECK(map != MAP_FAILED, MEMERR);
    struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_READ | DMA_BUF_SYNC_START};
    int rc = ioctl(s->fd, DMA_BUF_IOCTL_SYNC, &sync);
    if (!rc) {
        for (unsigned k = 0; k < 2; k++)
            for (unsigned j = 0; j < s->r.height / (k + 1); j++)
                memcpy((uint8_t *)b->p + b->image.offsets[k] + j * b->image.pitches[k],
                       (uint8_t *)map + (j + k * s->r.rows) * s->r.pitch, s->r.width);
        sync.flags = DMA_BUF_SYNC_READ | DMA_BUF_SYNC_END;
        rc = ioctl(s->fd, DMA_BUF_IOCTL_SYNC, &sync);
    }
    munmap(map, s->r.allocation);
    fprintf(stderr, "L540 VA diagnostic readback sid=%u\n", sid);
    return rc ? VA_STATUS_ERROR_OPERATION_FAILED : OK;
}

static VAStatus d_vaExportSurfaceHandle(CTX, VASurfaceID id, uint32_t mem, uint32_t flags,
                                        void *ptr)
{
    LOCK_OBJECTS;
    struct surface *s = surface(ctx, id);
    CHECK(s && s->fd >= 0 && ptr, SURFERR);
    CHECK(mem == VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2 &&
              !(flags & VA_EXPORT_SURFACE_WRITE_ONLY) &&
              !(flags & ~(VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS |
                          VA_EXPORT_SURFACE_COMPOSED_LAYERS)),
          BAD);
    const int separate = !!(flags & VA_EXPORT_SURFACE_SEPARATE_LAYERS);
    CHECK(!separate || !(flags & VA_EXPORT_SURFACE_COMPOSED_LAYERS), BAD);
    VADRMPRIMESurfaceDescriptor *d = ptr;
    int fd = fcntl(s->fd, F_DUPFD_CLOEXEC, 3);
    CHECK(fd >= 0, MEMERR);
    memset(d, 0, sizeof(*d));
    d->fourcc = VA_FOURCC_NV12;
    d->width = s->r.width;
    d->height = s->r.height;
    d->num_objects = 1;
    d->objects[0].fd = fd;
    d->objects[0].size = s->r.allocation;
    d->objects[0].drm_format_modifier = DRM_FORMAT_MOD_LINEAR;
    d->num_layers = separate ? 2 : 1;
    for (unsigned k = 0; k < 2; k++) {
        unsigned l = separate ? k : 0, p = separate ? 0 : k;
        // B250 samples NV12's second plane as RG88. Advertising GR88
        // also imports, but swaps the chroma channels on this hardware.
        d->layers[l].drm_format =
            separate ? (k ? DRM_FORMAT_RG88 : DRM_FORMAT_R8) : DRM_FORMAT_NV12;
        d->layers[l].num_planes = separate ? 1 : 2;
        d->layers[l].offset[p] = k * s->r.pitch * s->r.rows;
        d->layers[l].pitch[p] = s->r.pitch;
    }
#ifndef L540_STREAM
    fprintf(stderr, "L540 VA export sid=%u layers=%d seq=%u\n", id, d->num_layers, s->r.sequence);
#endif
    return OK;
}
#include "vtable.h"
__attribute__((visibility("default"))) VAStatus __vaDriverInit_1_17(CTX)
{
#ifdef L540_STREAM
    if (!ctx || !ctx->vtable || !getuid() ||
        (!stream_mode("browser") && !stream_mode("compare")))
#else
    if (!ctx || !ctx->vtable || !getuid() || !getenv("L540_OFFLINE_VP9") ||
        strcmp(getenv("L540_OFFLINE_VP9"), "synthetic"))
#endif
        return VA_STATUS_ERROR_OPERATION_FAILED;
    ctx->pDriverData = calloc(1, sizeof(struct driver));
    if (!D)
        return MEMERR;
    for (unsigned i = 0; i < MAX_CTX; i++)
        D->streams[i].sock = -1;
    for (unsigned i = 0; i < MAX_SLOTS; i++)
        D->surf[i].fd = -1;
    ctx->version_major = VA_MAJOR_VERSION;
    ctx->version_minor = VA_MINOR_VERSION;
    ctx->max_profiles = 1;
    ctx->max_entrypoints = 1;
    ctx->max_attributes = 4;
    ctx->max_image_formats = 1;
    ctx->max_subpic_formats = 1;
    ctx->max_display_attributes = 1;
#ifdef L540_STREAM
    ctx->str_vendor = "L540x isolated OpenMAX VP9 Profile 0";
#else
    ctx->str_vendor = "L540x lab OpenMAX VP9 (synthetic only)";
#endif
    populate(ctx->vtable);
    fprintf(stderr, "L540 VA driver ready\n");
    return OK;
}
