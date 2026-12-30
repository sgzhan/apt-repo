#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdio.h>
#include <fcntl.h>
#include <gbm.h>
#include <dlfcn.h>
#include <string.h>
#include <unistd.h>
static struct gbm_device *gb;
static EGLDisplay gd;
static __eglMustCastToProperFunctionPointerType (*lookup)(const char *);
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <stdlib.h>
static _Thread_local EGLImageKHR last_wl;
/* Weston 10 probes wl_drm before linux-dmabuf. Never pass a standard
 * linux-dmabuf wl_buffer to the vendor-specific resource parser. */
static EGLBoolean query_wl(EGLDisplay d, struct wl_resource *buffer, EGLint name, EGLint *value)
{
    void *(*dmabuf)(struct wl_resource *) = dlsym(RTLD_DEFAULT, "linux_dmabuf_buffer_get");
    if (dmabuf && dmabuf(buffer))
        return EGL_FALSE;
    PFNEGLQUERYWAYLANDBUFFERWLPROC q = (void *)lookup("eglQueryWaylandBufferWL");
    return q ? q(d, buffer, name, value) : EGL_FALSE;
}
static EGLImageKHR create_img(EGLDisplay d, EGLContext ctx, EGLenum target, EGLClientBuffer buf,
                              const EGLint *a)
{
    PFNEGLCREATEIMAGEKHRPROC raw = (void *)lookup("eglCreateImageKHR");
    EGLImageKHR img = raw(d, ctx, target, buf, a);
    EGLint fmt = 0;
    if (target == EGL_WAYLAND_BUFFER_WL) {
        PFNEGLQUERYWAYLANDBUFFERWL q = (void *)lookup("eglQueryWaylandBufferWL");
        if (q)
            q(d, (void *)buf, EGL_TEXTURE_FORMAT, &fmt);
    }
    last_wl = (target == EGL_WAYLAND_BUFFER_WL && fmt == EGL_TEXTURE_RGB) ? img : EGL_NO_IMAGE_KHR;
    if (getenv("LAB_TRACE"))
        fprintf(stderr, "LAB image target=%x success=%d fmt=%x\n", target, !!img, fmt);
    return img;
}
static void target_img(GLenum target, GLeglImageOES image)
{
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC raw = (void *)lookup("glEGLImageTargetTexture2DOES");
    raw(target, image);
    if (target == GL_TEXTURE_2D) {
        /* Only legacy B250 XRGB imports reverse red and blue. ARGB and standard
         * dma-buf imports must reset the swizzle when the texture is reused. */
        int swap = image && image == last_wl;
        glTexParameteri(target, GL_TEXTURE_SWIZZLE_R, swap ? GL_BLUE : GL_RED);
        glTexParameteri(target, GL_TEXTURE_SWIZZLE_B, swap ? GL_RED : GL_BLUE);
    }
    last_wl = EGL_NO_IMAGE_KHR;
}
static void ready(void)
{
    if (!lookup)
        lookup = dlsym(RTLD_NEXT, "eglGetProcAddress");
}
static EGLDisplay byplatform(EGLenum plat, void *dev, const EGLint *att)
{
    ready();
    PFNEGLGETPLATFORMDISPLAYEXTPROC fp = (void *)lookup("eglGetPlatformDisplayEXT");
    if (!fp)
        return EGL_NO_DISPLAY;
    fprintf(stderr, "Lab EGL platform %#x device %p\n", plat, dev);
    if (plat == EGL_PLATFORM_SURFACELESS_MESA && !dev) {
        if (!gb) {
            int fd = open("/dev/dri/renderD128", O_CLOEXEC | O_RDWR);
            if (fd < 0)
                return EGL_NO_DISPLAY;
            gb = gbm_create_device(fd);
            if (!gb) {
                close(fd);
                return EGL_NO_DISPLAY;
            }
        }
        if (!gd)
            gd = fp(EGL_PLATFORM_GBM_KHR, gb, NULL);
        return gd;
    }
    return fp(plat, dev, att);
}
EGLDisplay eglGetDisplay(EGLNativeDisplayType d)
{
    if (!d)
        return byplatform(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    PFNEGLGETDISPLAYPROC next = dlsym(RTLD_NEXT, "eglGetDisplay");
    return next(d);
}
static EGLBoolean linear(EGLDisplay d, EGLint fmt, EGLint max, EGLuint64KHR *mods,
                         EGLBoolean *external, EGLint *n)
{
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC f = (void *)lookup("eglQueryDmaBufModifiersEXT");
    if (getenv("LAB_LINEAR") && (fmt == GBM_FORMAT_XRGB8888 || fmt == GBM_FORMAT_ARGB8888 ||
                                 fmt == GBM_FORMAT_ABGR8888 || fmt == GBM_FORMAT_XBGR8888)) {
        if (!n || max < 0 || (max > 0 && !mods))
            return EGL_FALSE;
        *n = 1;
        if (max) {
            mods[0] = 0;
            if (external)
                external[0] = EGL_FALSE;
        }
        return EGL_TRUE;
    }
    return f ? f(d, fmt, max, mods, external, n) : EGL_FALSE;
}
#ifdef L540X_PANEL_EGL
#include "panel-egl.h"
#endif
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *n)
{
    ready();
#ifdef L540X_PANEL_EGL
    if (l540_active && l540_active()) {
        if (!strcmp(n, "eglQuerySurface") && panel_preserving())
            return (void *)eglQuerySurface;
        if (!strcmp(n, "eglQueryString") && panel_preserving())
            return (void *)eglQueryString;
        if (!strcmp(n, "eglSwapBuffers"))
            return (void *)eglSwapBuffers;
        if (!strcmp(n, "eglCreatePlatformWindowSurfaceEXT"))
            return (void *)eglCreatePlatformWindowSurfaceEXT;
        if (!strcmp(n, "eglDestroySurface"))
            return (void *)eglDestroySurface;
    }
#endif
    if (!strcmp(n, "eglGetPlatformDisplayEXT"))
        return (void *)byplatform;
    if (!strcmp(n, "eglQueryDmaBufModifiersEXT"))
        return (void *)linear;
    if (!strcmp(n, "eglQueryWaylandBufferWL"))
        return (void *)query_wl;
    if (!strcmp(n, "eglCreateImageKHR"))
        return (void *)create_img;
    if (!strcmp(n, "glEGLImageTargetTexture2DOES"))
        return (void *)target_img;
    return lookup(n);
}
#include <pthread.h>
static char ext[4096];
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void add_ext(void)
{
    PFNEGLQUERYSTRINGPROC fn = dlsym(RTLD_NEXT, "eglQueryString");
    const char *v = fn(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (v && strlen(v) < sizeof(ext) - 64)
        snprintf(ext, sizeof(ext), "%s EGL_MESA_platform_surfaceless", v);
}
const char *eglQueryString(EGLDisplay d, EGLint n)
{
    PFNEGLQUERYSTRINGPROC fn = dlsym(RTLD_NEXT, "eglQueryString");
    if (!d && n == EGL_EXTENSIONS) {
        pthread_once(&once, add_ext);
        if (*ext)
            return ext;
    }
    const char *result = fn(d,n);
#ifdef L540X_PANEL_EGL
    if (d && n==EGL_EXTENSIONS && result && panel_preserving())
        return panel_extensions(d,result);
#endif
    return result;
}
