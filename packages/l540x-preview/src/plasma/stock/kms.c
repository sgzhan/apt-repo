// SPDX-License-Identifier: MIT
// Private libdrm adapter for the L540x single-output session. Never submits
// a modeset or changes an event. Buffers are identified on one open DRM fd.
#define _GNU_SOURCE
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <pthread.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <inttypes.h>
#include <unistd.h>

#define NEXT(fn) ((__typeof__(fn) *)dlsym(RTLD_NEXT, #fn))
#define MAX_BUFFERS 64
static int enabled;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct front {
    int fd;
    uint32_t handle;
    const void *bo, *surface;
    uint64_t serial;
} front[MAX_BUFFERS];
static struct fb {
    int fd;
    uint32_t id, w, h, format, pitch, offset;
    uint64_t modifier, serial;
} frame[MAX_BUFFERS];
static uint64_t serial, events, registrations;
static uint32_t previous_crtc, previous_clock;
static unsigned burst;

__attribute__((constructor)) static void init(void)
{
    const char *v = getenv("L540X_PANEL_DRIVER");
    enabled = v && !strcmp(v, "1") && getuid() && getuid() == geteuid() && getgid() == getegid();
    if (enabled) {
        fprintf(stderr, "L540 driver sample=registered-fb-v1\n");
        // No propagation of the observer to KWin helpers.
        unsetenv("LD_PRELOAD");
    }
}

int l540_active(void)
{
    return enabled;
}

// UOS exposes ADDFB2_MODIFIERS with a 40-byte IN_FORMATS blob but no
// modifier entries. KWin 5.27 otherwise discards all formats. Match this
// descriptor exactly and follow its non-blob linear path for tested RGB.
static int empty_l540x_formats(const drmModePropertyBlobRes *blob)
{
    const uint32_t captured[] = {1,0,4,24,0,40,
        DRM_FORMAT_XRGB8888,DRM_FORMAT_XBGR8888,
        DRM_FORMAT_ARGB8888,DRM_FORMAT_ABGR8888};
    return blob && blob->data && blob->length==sizeof(captured) &&
           !memcmp(blob->data,captured,sizeof(captured));
}

bool drmModeFormatModifierBlobIterNext(const drmModePropertyBlobRes *blob,
                                      drmModeFormatModifierIterator *it)
{
    const char *v=getenv("KWIN_DRM_NO_DIRECT_SCANOUT");
    if (!enabled || !v || strcmp(v,"0") || !empty_l540x_formats(blob))
        return NEXT(drmModeFormatModifierBlobIterNext)(blob,it);
    if (!it || it->mod_idx || it->fmt_idx>=2)
        return false;
    it->fmt=it->fmt_idx++ ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
    it->mod=DRM_FORMAT_MOD_LINEAR;
    return true;
}

// One renderer can have more than one GBM surface at the same resolution.
// Track only native scanout allocations. Keep tokens under the same lock as
// front-buffer lifetimes, never across a call into the vendor driver.
static struct target {
    const void *surface, *display, *window;
    uint64_t ticket;
    int ready, complete;
} targets[MAX_BUFFERS];
static uint64_t next_ticket;

int l540_track(const void *surface)
{
    if (!enabled || !surface)
        return 0;
    int ok = 0;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        if (!targets[i].surface) {
            targets[i] = (struct target){.surface=surface};
            ok = 1;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

void l540_untrack(const void *surface)
{
    if (!surface || !enabled)
        return;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        if (targets[i].surface == surface)
            targets[i] = (struct target){0};
        if (front[i].surface == surface)
            front[i] = (struct front){0};
    }
    pthread_mutex_unlock(&lock);
}

// Passing NULL as the native window detaches a destroyed EGL surface.
// A recycled EGL handle must not complete a swap on a previous allocation.
void l540_window(const void *surface, const void *display, const void *window)
{
    if (!enabled || !display || !window)
        return;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        struct target *t = &targets[i];
        if (t->display == display && t->window == window)
            *t = (struct target){.surface=t->surface};
        if (surface && t->surface == surface)
            *t = (struct target){.surface=surface,.display=display,.window=window};
    }
    pthread_mutex_unlock(&lock);
}

// -1 for non-panel surfaces, 0 before acquisition, 1 after a validated
// acquisition. Never infer freshness from a GBM slot number or a raw age.
int l540_content(const void *display, const void *window)
{
    if (!enabled || !display || !window)
        return -1;
    int content=-1;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        const struct target *t = &targets[i];
        if (t->display == display && t->window == window) {
            content=t->complete && !t->ticket && !t->ready;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return content;
}

uint64_t l540_begin(const void *display, const void *window)
{
    uint64_t ticket = 0;
    if (!enabled || !display || !window)
        return 0;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        struct target *t = &targets[i];
        if (t->display == display && t->window == window) {
            if (!++next_ticket)
                ++next_ticket;
            ticket = t->ticket = next_ticket;
            t->ready = t->complete = 0;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return ticket;
}

void l540_finish(uint64_t ticket, int ok)
{
    if (!enabled || !ticket)
        return;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        struct target *t = &targets[i];
        if (t->ticket == ticket) {
            t->ready = ok;
            t->ticket = 0;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
}

// -1 is not a scanout surface. 0 is a missing or failed synchronized swap.
int l540_claim(const void *surface)
{
    int result = -1;
    if (!enabled || !surface)
        return result;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        struct target *t = &targets[i];
        if (t->surface == surface) {
            result = t->ready;
            t->ready = 0;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

// These are called only for a validated, locked XR24/linear front buffer.
// Don't retain the BO itself. Its address is an opaque lifetime token.
static void track_front(int fd, uint32_t handle, const void *bo, const void *surface)
{
    if (!enabled || fd < 0 || !handle || !bo)
        return;
    pthread_mutex_lock(&lock);
    struct front *free_slot = NULL;
    for (unsigned i=0; i<MAX_BUFFERS; i++) {
        if (front[i].bo == bo || (front[i].fd == fd && front[i].handle == handle))
            front[i] = (struct front){0};
        if (!front[i].bo && !free_slot)
            free_slot = &front[i];
    }
    if (free_slot) {
        *free_slot = (struct front){fd,handle,bo,surface,++serial};
        if (surface) {
            for (unsigned i=0; i<MAX_BUFFERS; i++)
                if (targets[i].surface==surface && targets[i].window &&
                    !targets[i].ticket && !targets[i].ready)
                    targets[i].complete=1;
        }
    }
    pthread_mutex_unlock(&lock);
}

void l540_lock_front(int fd, uint32_t handle, const void *bo, const void *surface)
{
    if (surface)
        track_front(fd,handle,bo,surface);
}

// An imported AR24 front has no compositor-owned GBM surface. A successful
// import alone is never proof that the primary plane is scanning it out.
void l540_imported(int fd, uint32_t handle, const void *bo)
{
    track_front(fd,handle,bo,NULL);
}

void l540_retire(const void *bo)
{
    if (!enabled || !bo)
        return;
    pthread_mutex_lock(&lock);
    for (unsigned i=0; i<MAX_BUFFERS; i++)
        if (front[i].bo == bo)
            front[i] = (struct front){0};
    pthread_mutex_unlock(&lock);
}

static void forget(int fd, uint32_t id)
{
    ++registrations;
    for (unsigned i=0; i<MAX_BUFFERS; i++)
        if (frame[i].fd == fd && frame[i].id == id)
            frame[i] = (struct fb){0};
}

static void record(int fd, uint32_t w, uint32_t h, uint32_t fmt, uint32_t handle,
                   uint32_t pitch, uint32_t offset, uint64_t mod, uint32_t id)
{
    if (!enabled || !id)
        return;
    pthread_mutex_lock(&lock);
    forget(fd, id);
    if (w == 2160 && h == 1440 && (fmt == DRM_FORMAT_XRGB8888 || fmt == DRM_FORMAT_ARGB8888)) {
        struct fb f = {fd,id,w,h,fmt,pitch,offset,mod,0};
        if (pitch == 8704 && !offset && mod == DRM_FORMAT_MOD_LINEAR) {
            for (unsigned i=0; i<MAX_BUFFERS; i++)
                if (front[i].bo && front[i].fd == fd && front[i].handle == handle &&
                    ((fmt == DRM_FORMAT_XRGB8888) == (front[i].surface != NULL)))
                    f.serial = front[i].serial;
        }
        for (unsigned i=0; i<MAX_BUFFERS; i++) {
            if (!frame[i].id) {
                frame[i] = f;
                break;
            }
        }
    }
    pthread_mutex_unlock(&lock);
}

int drmModeAddFB2(int fd, uint32_t w, uint32_t h, uint32_t fmt, const uint32_t handles[4],
                  const uint32_t pitch[4], const uint32_t offsets[4], uint32_t *id, uint32_t flags)
{
    int rc = NEXT(drmModeAddFB2)(fd,w,h,fmt,handles,pitch,offsets,id,flags);
    if (!rc)
        record(fd,w,h,fmt,handles[0],pitch[0],offsets[0],0,*id);
    return rc;
}

int drmModeAddFB2WithModifiers(int fd, uint32_t w, uint32_t h, uint32_t fmt,
                  const uint32_t handles[4], const uint32_t pitch[4], const uint32_t offsets[4],
                  const uint64_t mods[4], uint32_t *id, uint32_t flags)
{
    int rc = NEXT(drmModeAddFB2WithModifiers)(fd,w,h,fmt,handles,pitch,offsets,mods,id,flags);
    if (!rc)
        record(fd,w,h,fmt,handles[0],pitch[0],offsets[0],
               (flags & DRM_MODE_FB_MODIFIERS) && mods ? mods[0] : 0,*id);
    return rc;
}

int drmModeRmFB(int fd, uint32_t id)
{
    int rc = NEXT(drmModeRmFB)(fd,id);
    if (enabled && !rc) {
        pthread_mutex_lock(&lock);
        forget(fd,id);
        pthread_mutex_unlock(&lock);
    }
    return rc;
}

// Do not guess what KWin meant to present. Match the active CRTC buffer to
// an earlier successful framebuffer registration and a still-locked BO.
static void sample(int fd, unsigned seq, unsigned sec, unsigned us, unsigned crtc)
{
    pthread_mutex_lock(&lock);
    uint64_t n = ++events;
    uint64_t snapshot = registrations;
    if (crtc != previous_crtc || n == 1)
        burst = 12;
    previous_crtc = crtc;
    int read_mode = burst || (n % 90 < 2);
    if (burst)
        --burst;
    pthread_mutex_unlock(&lock);
    if (!read_mode)
        return;
    drmModeCrtc *c = drmModeGetCrtc(fd, crtc);
    struct fb f = {0};
    int live = 0;
    if (c && c->crtc_id == crtc && c->mode_valid && c->buffer_id) {
        pthread_mutex_lock(&lock);
        if (c->mode.clock != previous_clock)
            burst = 12;
        previous_clock = c->mode.clock;
        // Discard a racing sample instead of identifying a recycled FB id
        // as the object seen before drmModeGetCrtc returned.
        if (snapshot == registrations)
            for (unsigned i=0; i<MAX_BUFFERS; i++)
                if (frame[i].fd == fd && frame[i].id == c->buffer_id)
                    f = frame[i];
        for (unsigned i=0; i<MAX_BUFFERS; i++)
            if (f.serial && front[i].fd == fd && front[i].serial == f.serial)
                live = 1;
        pthread_mutex_unlock(&lock);
    }
    if (f.id && f.w == c->mode.hdisplay && f.h == c->mode.vdisplay) {
        fprintf(stderr, "L540 flip event=%" PRIu64 " seq=%u us=%" PRIu64
                " crtc=%u fb=%u active=%u size=%ux%u clock=%u totals=%ux%u pitch=%u"
                " fmt=%08x modifier=%" PRIx64 " planes=1 offset=%u same_gbm=%d\n",
                n,seq,(uint64_t)sec*1000000+us,crtc,f.id,c->buffer_id,f.w,f.h,c->mode.clock,
                c->mode.htotal,c->mode.vtotal,f.pitch,f.format,f.modifier,f.offset,live);
    } else {
        fprintf(stderr,"L540 flip unconfirmed event=%" PRIu64 " crtc=%u\n",n,crtc);
    }
    if (c)
        drmModeFreeCrtc(c);
}

static _Thread_local __typeof__(((drmEventContext *)0)->page_flip_handler2) original;
static void flip(int fd, unsigned seq, unsigned sec, unsigned us, unsigned crtc, void *data)
{
    int saved = errno;
    sample(fd,seq,sec,us,crtc);
    errno = saved;
    original(fd,seq,sec,us,crtc,data);
}

int drmHandleEvent(int fd, drmEventContext *ctx)
{
    __typeof__(drmHandleEvent) *next = NEXT(drmHandleEvent);
    if (!enabled || !ctx || ctx->version != 3 || !ctx->page_flip_handler2)
        return next(fd,ctx);
    // libdrm dispatches synchronously. Version 3 ends before sequence_handler.
    drmEventContext local = {.version=3, .vblank_handler=ctx->vblank_handler,
        .page_flip_handler=ctx->page_flip_handler, .page_flip_handler2=flip};
    __typeof__(original) saved = original;
    original = ctx->page_flip_handler2;
    int rc = next(fd,&local);
    original = saved;
    return rc;
}
