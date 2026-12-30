#define _GNU_SOURCE
#include <gbm.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/stat.h>
static void *library;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void init(void) { library = dlopen("libGFX_hisi.so.0", RTLD_NOW | RTLD_LOCAL); }
#define real(f) ((__typeof__(f) *)dlsym(library, #f))
#include "lab-log.h"
#define note(...) lab_event("LabGBM", __VA_ARGS__)
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
struct dev {
    struct gbm_device *ptr;
    int fd;
#ifdef L540X_PANEL_GBM
    int caller_fd;  /* Borrowed identity only. Never close this descriptor. */
#endif
    struct dev *next;
};
static struct dev *list;
struct gbm_device *gbm_create_device(int fd)
{
    pthread_once(&once, init);
    if (!library)
        return NULL;
    struct gbm_device *d = real(gbm_create_device)(fd);
    if (!d)
        return NULL;
    struct dev *r = calloc(1, sizeof(*r));
    if (!r) {
        real(gbm_device_destroy)(d);
        return NULL;
    }
    /* B250 returns a duplicate per getter call. GBM consumers expect a borrowed fd. */
    r->fd = real(gbm_device_get_fd)(d);
    r->ptr = d;
#ifdef L540X_PANEL_GBM
    r->caller_fd = fd;
#endif
    if (r->fd < 0) {
        free(r);
        real(gbm_device_destroy)(d);
        return NULL;
    }
    fcntl(r->fd, F_SETFD, FD_CLOEXEC);
    note("create %d internal=%d device=%p", fd, r->fd, d);
    pthread_mutex_lock(&mu);
    r->next = list;
    list = r;
    pthread_mutex_unlock(&mu);
    return d;
}
void gbm_device_destroy(struct gbm_device *d)
{
    pthread_once(&once, init);
    pthread_mutex_lock(&mu);
    for (struct dev **p = &list; *p; p = &(*p)->next)
        if ((*p)->ptr == d) {
            struct dev *t = *p;
            *p = t->next;
            if (t->fd >= 0)
                close(t->fd);
            free(t);
            break;
        }
    pthread_mutex_unlock(&mu);
    real(gbm_device_destroy)(d);
}
int gbm_device_get_fd(struct gbm_device *d)
{
    pthread_once(&once, init);
    int fd = -1;
    pthread_mutex_lock(&mu);
    for (struct dev *p = list; p; p = p->next)
        if (p->ptr == d) {
            fd = p->fd;
            break;
        }
    pthread_mutex_unlock(&mu);
    return fd;
}
int gbm_bo_get_fd_for_plane(struct gbm_bo *b, int plane)
{
    pthread_once(&once, init);
    if (plane || real(gbm_bo_get_plane_count)(b) != 1) {
        errno = EINVAL;
        return -1;
    }
    int fd = real(gbm_bo_get_fd)(b);
    if (fd >= 0)
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (fd >= 0 && getenv("LAB_TRACE")) {
        struct stat st;
        if (!fstat(fd, &st))
            note("export inode %lu bytes=%lld", (unsigned long)st.st_ino, (long long)st.st_size);
    }
    return fd;
}
struct gbm_bo *gbm_bo_create(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t fmt,
                             uint32_t flags)
{
    pthread_once(&once, init);
    struct gbm_bo *b = real(gbm_bo_create)(d, w, h, fmt, flags);
    static unsigned count;
    if (__atomic_fetch_add(&count, 1, __ATOMIC_RELAXED) < 15)
        note("alloc %ux%u fmt=%x flags=%x bo=%p", w, h, fmt, flags, b);
    return b;
}
struct gbm_bo *gbm_bo_create_with_modifiers(struct gbm_device *d, uint32_t w, uint32_t h,
                                            uint32_t fmt, const uint64_t *mods, unsigned n)
{
    pthread_once(&once, init);
    if (n && !mods) {
        errno = EINVAL;
        return NULL;
    }
    int linear = 0;
    for (unsigned i = 0; i < n; i++)
        if (mods[i] == 0)
            linear = 1;
    struct gbm_bo *b =
        linear ? real(gbm_bo_create)(d, w, h, fmt, GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT)
               : real(gbm_bo_create_with_modifiers)(d, w, h, fmt, mods, n);
    if (linear && b &&
        (real(gbm_bo_get_modifier)(b) != 0 || real(gbm_bo_get_plane_count)(b) != 1)) {
        real(gbm_bo_destroy)(b);
        errno = EINVAL;
        return NULL;
    }
    static unsigned count;
    if (__atomic_fetch_add(&count, 1, __ATOMIC_RELAXED) < 12)
        note("mods %ux%u fmt=%x n=%u first=%lx next=%lx bo=%p mod=%lx", w, h, fmt, n,
             n ? (unsigned long)mods[0] : 0, n > 1 ? (unsigned long)mods[1] : 0, b,
             b ? (unsigned long)real(gbm_bo_get_modifier)(b) : 0);
    return b;
}
