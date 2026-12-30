// SPDX-License-Identifier: MIT
// Session-local B250 GBM driver. No change to importable client formats.
#define L540X_PANEL_GBM
#include "gbmshim.c"
#include <string.h>

extern int l540_active(void) __attribute__((weak));
extern int l540_track(const void *) __attribute__((weak));
extern void l540_untrack(const void *) __attribute__((weak));
extern int l540_claim(const void *) __attribute__((weak));
extern void l540_lock_front(int, uint32_t, const void *, const void *) __attribute__((weak));
extern void l540_imported(int, uint32_t, const void *) __attribute__((weak));
extern void l540_retire(const void *) __attribute__((weak));
extern unsigned long l540_wait_count(void) __attribute__((weak));
extern unsigned long l540_swap_count(void) __attribute__((weak));

static int panel(void)
{
    return l540_active && l540_active();
}

static int caller_fd(struct gbm_device *d)
{
    int fd = -1;
    pthread_mutex_lock(&mu);
    for (struct dev *p=list; p; p=p->next)
        if (p->ptr==d) {
            fd=p->caller_fd;
            break;
        }
    pthread_mutex_unlock(&mu);
    return fd;
}

static int native(uint32_t w, uint32_t h) { return w == 2160 && h == 1440; }


// KWin imports a Wayland scanout candidate with FD_MODIFIER even for
// DRM_FORMAT_MOD_LINEAR. B250 rejects an explicit zero modifier but
// supports the single-FD representation. Limit this translation to the
// output and exact layout verified by the two-device import test.
static int direct_panel(void)
{
    const char *v=getenv("KWIN_DRM_NO_DIRECT_SCANOUT");
    return panel() && v && !strcmp(v,"0");
}

struct gbm_bo *gbm_bo_import(struct gbm_device *d, uint32_t type, void *data, uint32_t usage)
{
    pthread_once(&once,init);
    if (!library || !real(gbm_bo_import))
        return NULL;
    if (!direct_panel() || usage!=GBM_BO_USE_SCANOUT)
        return real(gbm_bo_import)(d,type,data,usage);
    // Decline unknown layouts. KWin can always composite instead.
    int fd=caller_fd(d);
    const struct gbm_import_fd_modifier_data *m=data;
    struct stat orig, check;
    if (!l540_imported || !l540_retire || fd<0 || type!=GBM_BO_IMPORT_FD_MODIFIER ||
        !m || !native(m->width,m->height) || m->num_fds!=1 ||
        m->format!=GBM_FORMAT_ARGB8888 || m->modifier!=0 || m->offsets[0] ||
        m->strides[0]!=8704 || m->fds[0]<0 || fstat(m->fds[0],&orig) ||
        orig.st_size<(off_t)8704*1440) {
        errno=ENOTSUP;
        return NULL;
    }
    struct gbm_import_fd_data linear={
        .fd=m->fds[0],.width=m->width,.height=m->height,
        .stride=m->strides[0],.format=m->format
    };
    struct gbm_bo *bo=real(gbm_bo_import)(d,GBM_BO_IMPORT_FD,&linear,usage);
    if (!bo)
        return NULL;
    int clone=real(gbm_bo_get_fd)(bo);
    int same=clone>=0 && !fstat(clone,&check) &&
             orig.st_dev==check.st_dev && orig.st_ino==check.st_ino;
    if (clone>=0)
        close(clone);
    if (!same || real(gbm_bo_get_plane_count)(bo)!=1 ||
        real(gbm_bo_get_format)(bo)!=m->format || real(gbm_bo_get_modifier)(bo)!=0 ||
        real(gbm_bo_get_width)(bo)!=m->width || real(gbm_bo_get_height)(bo)!=m->height ||
        real(gbm_bo_get_offset)(bo,0) || real(gbm_bo_get_stride_for_plane)(bo,0)!=8704)
        goto fail;
    uint32_t handle=real(gbm_bo_get_handle_for_plane)(bo,0).u32;
    if (!handle || handle!=real(gbm_bo_get_handle)(bo).u32)
        goto fail;
    l540_imported(fd,handle,bo);
    return bo;
fail:
    real(gbm_bo_destroy)(bo);
    errno=ENOTSUP;
    return NULL;
}

void gbm_bo_destroy(struct gbm_bo *bo)
{
    pthread_once(&once,init);
    if (!library)
        return;
    if (panel() && l540_retire)
        l540_retire(bo);
    real(gbm_bo_destroy)(bo);
}

struct gbm_surface *gbm_surface_create(struct gbm_device *d, uint32_t w, uint32_t h,
                                       uint32_t fmt, uint32_t flags)
{
    pthread_once(&once, init);
    if (!library)
        return NULL;
    // KWin already retries the next EGL/plane pair when GBM rejects a format.
    // Do not turn an ARGB EGLConfig into an XRGB surface behind its back.
    int scanout=panel() && native(w,h) && (flags & GBM_BO_USE_SCANOUT);
    if (scanout && fmt!=GBM_FORMAT_XRGB8888 && fmt!=GBM_BO_FORMAT_XRGB8888) {
        errno=ENOTSUP;
        return NULL;
    }
    struct gbm_surface *s=real(gbm_surface_create)(d,w,h,fmt,flags);
    if (s && scanout && (!l540_track || !l540_untrack || !l540_claim ||
        !l540_lock_front || !l540_retire || !l540_track(s))) {
        real(gbm_surface_destroy)(s);
        errno=ENOSPC;
        return NULL;
    }
    return s;
}

void gbm_surface_destroy(struct gbm_surface *s)
{
    pthread_once(&once, init);
    if (!library)
        return;
    if (panel() && l540_untrack)
        l540_untrack(s);
    real(gbm_surface_destroy)(s);
}

struct gbm_surface *gbm_surface_create_with_modifiers(struct gbm_device *d, uint32_t w,
                 uint32_t h, uint32_t fmt, const uint64_t *mods, unsigned n)
{
    pthread_once(&once, init);
    if (!library)
        return NULL;
    if (panel() && native(w,h)) {
        // Preserve the stock KWin fallback to its flagged scanout path.
        // No modifier is removed or silently substituted here.
        errno=ENOSYS;
        return NULL;
    }
    return real(gbm_surface_create_with_modifiers)(d,w,h,fmt,mods,n);
}

static _Thread_local int reported_front;

struct gbm_bo *gbm_surface_lock_front_buffer(struct gbm_surface *s)
{
    pthread_once(&once, init);
    if (!library)
        return NULL;
    int ready=panel() && l540_claim ? l540_claim(s) : -1;
    if (!ready) {
        errno=EAGAIN;
        return NULL;
    }
    struct gbm_bo *b=real(gbm_surface_lock_front_buffer)(s);
    if (!b || ready<0)
        return b;
    uint32_t handle=real(gbm_bo_get_handle)(b).u32;
    int fd=caller_fd(real(gbm_bo_get_device)(b));
    unsigned long current=l540_swap_count ? l540_swap_count() : 0;
    if (fd<0 || !handle || !l540_lock_front ||
        !native(real(gbm_bo_get_width)(b),real(gbm_bo_get_height)(b)) ||
        real(gbm_bo_get_format)(b)!=GBM_FORMAT_XRGB8888 ||
        real(gbm_bo_get_plane_count)(b)!=1 || real(gbm_bo_get_stride_for_plane)(b,0)!=8704 ||
        real(gbm_bo_get_modifier)(b)!=0 || real(gbm_bo_get_offset)(b,0)!=0) {
        fprintf(stderr,"L540 driver rejected front fd_ok=%d handle_ok=%d waits=%lu swaps=%lu\n",
                fd>=0, !!handle, l540_wait_count ? l540_wait_count() : 0,current);
        real(gbm_surface_release_buffer)(s,b);
        errno=ENOTSUP;
        return NULL;
    }
    if (!reported_front)
        fprintf(stderr,"L540 driver front=XR24 pitch=8704 linear=1 planes=1\n");
    reported_front=1;
    l540_lock_front(fd,handle,b,s);
    return b;
}

void gbm_surface_release_buffer(struct gbm_surface *s, struct gbm_bo *b)
{
    pthread_once(&once, init);
    if (!library)
        return;
    if (panel() && l540_retire)
        l540_retire(b);
    real(gbm_surface_release_buffer)(s,b);
}
