/* SPDX-License-Identifier: MIT
 * OpenMAX VP9 support inside the private video sandbox. */
#define _GNU_SOURCE
#include <OMX_Component.h>
#include <OMX_Core.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

_Static_assert(sizeof(OMX_U32) == 4 && sizeof(OMX_S32) == 4 && sizeof(OMX_TICKS) == 8 &&
                   sizeof(OMX_PARAM_COMPONENTROLETYPE) == 136,
               "IL ABI");
#define IL(v)                                                                                      \
    do {                                                                                           \
        memset(&(v), 0, sizeof(v));                                                                \
        (v).nSize = sizeof(v);                                                                     \
        (v).nVersion.s.nVersionMajor = 1;                                                          \
        (v).nVersion.s.nVersionMinor = 1;                                                          \
        (v).nVersion.s.nRevision = 2;                                                              \
    } while (0)
#define TRY(call)                                                                                  \
    do {                                                                                           \
        OMX_ERRORTYPE rc = (call);                                                                 \
        if (rc != OMX_ErrorNone) {                                                                 \
            fprintf(stderr, "line %d: %s error=0x%x\n", __LINE__, #call, rc);                      \
            return 2;                                                                              \
        }                                                                                          \
    } while (0)
static OMX_HANDLETYPE h;
#include <poll.h>
#include <time.h>
#include <errno.h>
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "failed line %d: %s\n", __LINE__, #cond);                              \
            return 3;                                                                              \
        }                                                                                          \
    } while (0)
enum { NBUF = 24, EMPTY = 101, FILL = 102 };
static int channel[2];
struct message {
    unsigned kind, a, b;
    OMX_BUFFERHEADERTYPE *buf;
};
static OMX_ERRORTYPE notify(struct message m)
{
    if (write(channel[1], &m, sizeof(m)) != (ssize_t)sizeof(m))
        _exit(75);
    return OMX_ErrorNone;
}
static OMX_ERRORTYPE event(OMX_HANDLETYPE handle, OMX_PTR app, OMX_EVENTTYPE t, OMX_U32 a,
                           OMX_U32 b, OMX_PTR p)
{
    (void)handle;
    (void)app;
    (void)p;
    return notify((struct message){t, a, b, NULL});
}
static OMX_ERRORTYPE empty(OMX_HANDLETYPE handle, OMX_PTR app, OMX_BUFFERHEADERTYPE *p)
{
    (void)handle;
    (void)app;
    return notify((struct message){EMPTY, 0, 0, p});
}
static OMX_ERRORTYPE fill(OMX_HANDLETYPE handle, OMX_PTR app, OMX_BUFFERHEADERTYPE *p)
{
    (void)handle;
    (void)app;
    return notify((struct message){FILL, 0, 0, p});
}
static OMX_CALLBACKTYPE callbacks = {event, empty, fill};
static int receive(struct message *m)
{
    struct pollfd p = {channel[0], POLLIN, 0};
    CHECK(poll(&p, 1, 3500) == 1 && p.revents == POLLIN &&
          read(channel[0], m, sizeof(*m)) == (ssize_t)sizeof(*m));
    if (m->kind != EMPTY && m->kind != FILL)
        fprintf(stderr, "event=%x a=%x b=%x\n", m->kind, m->a, m->b);
    CHECK(m->kind != OMX_EventError);
    return 0;
}
static int wait_command(OMX_COMMANDTYPE cmd, unsigned data)
{
    struct message m;
    for (;;) {
        if (receive(&m))
            return 3;
        if (m.kind == OMX_EventCmdComplete && m.a == (unsigned)cmd && m.b == data)
            return 0;
    }
}
static OMX_PARAM_PORTDEFINITIONTYPE def[2];
static int show_ports(void)
{
    for (unsigned k = 0; k < 2; k++) {
        OMX_PARAM_PORTDEFINITIONTYPE *d = &def[k];
        IL(*d);
        d->nPortIndex = k;
        TRY(OMX_GetParameter(h, OMX_IndexParamPortDefinition, d));
        if ((unsigned)d->eDir != k || d->eDomain != OMX_PortDomainVideo)
            return 3;
        OMX_VIDEO_PORTDEFINITIONTYPE *v = &d->format.video;
        fprintf(stderr,
                "port=%u count=%u min=%u bytes=%u %ux%u stride=%d slice=%u compression=%x color=%x "
                "enabled=%u\n",
                k, d->nBufferCountActual, d->nBufferCountMin, d->nBufferSize, v->nFrameWidth,
                v->nFrameHeight, v->nStride, v->nSliceHeight, v->eCompressionFormat,
                v->eColorFormat, d->bEnabled);
        for (unsigned i = 0; i < 12; i++) {
            OMX_VIDEO_PARAM_PORTFORMATTYPE f;
            IL(f);
            f.nPortIndex = k;
            f.nIndex = i;
            if (OMX_GetParameter(h, OMX_IndexParamVideoPortFormat, &f) != OMX_ErrorNone)
                break;
            fprintf(stderr, " option=%u compression=%x color=%x\n", i, f.eCompressionFormat,
                    f.eColorFormat);
        }
    }
    return 0;
}
static unsigned width, height;
static OMX_BUFFERHEADERTYPE *headers[2][NBUF];
static unsigned le32(const uint8_t *p)
{
    return p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}
#ifdef L540_STREAM
static int clear_output(const OMX_BUFFERHEADERTYPE *b);
#endif
static int allocate(unsigned port)
{
    unsigned n = def[port].nBufferCountActual, size = def[port].nBufferSize;
    CHECK(n >= 1 && n <= NBUF && size && (uint64_t)n * size <= 320 * 1024 * 1024);
    for (unsigned i = 0; i < n; i++) {
        TRY(OMX_AllocateBuffer(h, &headers[port][i], port, NULL, size));
#ifdef L540_STREAM
        if (port == 1)
            CHECK(!clear_output(headers[port][i]));
#endif
    }
    return 0;
}
static int queue_output(OMX_BUFFERHEADERTYPE *b)
{
    b->nOffset = 0;
    b->nFilledLen = 0;
    b->nFlags = 0;
    TRY(OMX_FillThisBuffer(h, b));
    return 0;
}
static int submit(OMX_BUFFERHEADERTYPE *b);
static int reconfigure(void)
{
    unsigned left = def[1].nBufferCountActual;
    TRY(OMX_SendCommand(h, OMX_CommandPortDisable, 1, NULL));
    while (left) {
        struct message m;
        if (receive(&m))
            return 8;
        if (m.kind == EMPTY) {
            if (submit(m.buf))
                return 8;
        } else if (m.kind == FILL) {
            unsigned i = 0;
            while (i < def[1].nBufferCountActual && headers[1][i] != m.buf)
                i++;
            CHECK(i < def[1].nBufferCountActual && m.buf && !m.buf->nFilledLen);
            TRY(OMX_FreeBuffer(h, 1, m.buf));
            headers[1][i] = NULL;
            left--;
        } else
            CHECK(m.kind != OMX_EventCmdComplete);
    }
    for (;;) {
        struct message m;
        if (receive(&m))
            return 8;
        if (m.kind == OMX_EventCmdComplete && m.a == OMX_CommandPortDisable && m.b == 1)
            break;
        CHECK(m.kind == EMPTY);
        if (submit(m.buf))
            return 8;
    }
    if (show_ports())
        return 4;
    CHECK(def[1].format.video.eColorFormat == OMX_COLOR_FormatYUV420SemiPlanar);
    TRY(OMX_SendCommand(h, OMX_CommandPortEnable, 1, NULL));
    if (allocate(1))
        return 4;
    for (;;) {
        struct message m;
        if (receive(&m))
            return 8;
        if (m.kind == OMX_EventCmdComplete && m.a == OMX_CommandPortEnable && m.b == 1)
            break;
        CHECK(m.kind == EMPTY);
        if (submit(m.buf))
            return 8;
    }
    for (unsigned i = 0; i < def[1].nBufferCountActual; i++)
        if (queue_output(headers[1][i]))
            return 6;
    return 0;
}
static int init_omx(void)
{
    CHECK(!pipe(channel));
    // Keep driver log output separate from our diagnostic messages.
    static unsigned log_configured;
    if (!log_configured) {
        setvbuf(stdout, NULL, _IOLBF, 0);
        log_configured = 1;
    }
    char component[] = "OMX.hisi.video.decoder.vp9";
    TRY(OMX_Init());
    TRY(OMX_GetHandle(&h, component, &h, &callbacks));
    fprintf(stderr, "component=%s\n", component);
    OMX_PARAM_COMPONENTROLETYPE role;
    IL(role);
    memcpy(role.cRole, "video_decoder.vp9", sizeof("video_decoder.vp9"));
    TRY(OMX_SetParameter(h, OMX_IndexParamStandardComponentRole, &role));
    if (show_ports())
        return 5;
    OMX_VIDEO_PORTDEFINITIONTYPE *v = &def[0].format.video;
    v->nFrameWidth = width;
    v->nFrameHeight = height;
    /* VA-API supplies pictures, not the playback clock. Request capacity
     * for VP9 up to 60 fps on both ports of the live decoder. Firefox still
     * schedules the frames from their media timestamps. The offline fixtures
     * were encoded at 24 fps and keep their original port configuration. */
#ifdef L540_STREAM
    const OMX_U32 rate = 60U << 16;
#else
    const OMX_U32 rate = 24U << 16;
#endif
    v->xFramerate = rate;
    TRY(OMX_SetParameter(h, OMX_IndexParamPortDefinition, &def[0]));
    if (show_ports())
        return 6;
    def[1].format.video.nStride = width;
    def[1].format.video.nSliceHeight = (height + 31) & ~31U;
    def[1].nBufferSize = width * ((height + 31) & ~31U) * 3 / 2;
    def[1].format.video.xFramerate = rate;
    TRY(OMX_SetParameter(h, OMX_IndexParamPortDefinition, &def[1]));
    if (show_ports())
        return 7;
    TRY(OMX_SendCommand(h, OMX_CommandStateSet, OMX_StateIdle, NULL));
    if (allocate(0) || allocate(1) || wait_command(OMX_CommandStateSet, OMX_StateIdle))
        return 5;
    TRY(OMX_SendCommand(h, OMX_CommandStateSet, OMX_StateExecuting, NULL));
    if (wait_command(OMX_CommandStateSet, OMX_StateExecuting))
        return 5;
    for (unsigned i = 0; i < def[1].nBufferCountActual; i++)
        if (queue_output(headers[1][i]))
            return 6;
    return 0;
}
static int stop_omx(void)
{
    TRY(OMX_SendCommand(h, OMX_CommandStateSet, OMX_StateIdle, NULL));
    if (wait_command(OMX_CommandStateSet, OMX_StateIdle))
        return 5;
    TRY(OMX_SendCommand(h, OMX_CommandStateSet, OMX_StateLoaded, NULL));
    for (unsigned k = 0; k < 2; k++)
        for (unsigned i = 0; i < def[k].nBufferCountActual; i++)
            TRY(OMX_FreeBuffer(h, k, headers[k][i]));
    if (wait_command(OMX_CommandStateSet, OMX_StateLoaded))
        return 5;
    TRY(OMX_FreeHandle(h));
    TRY(OMX_Deinit());
    close(channel[0]);
    close(channel[1]);
    return 0;
}
