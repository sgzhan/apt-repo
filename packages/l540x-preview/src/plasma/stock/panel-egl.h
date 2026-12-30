// SPDX-License-Identifier: MIT
// This header is compiled only in the compositor's private libEGL.
extern int l540_active(void) __attribute__((weak));
#include <stdint.h>
#include <pthread.h>
#include <time.h>
extern int l540_content(const void *,const void *) __attribute__((weak));
extern void l540_window(const void *,const void *,const void *) __attribute__((weak));
extern uint64_t l540_begin(const void *,const void *) __attribute__((weak));
extern void l540_finish(uint64_t,int) __attribute__((weak));
static _Thread_local unsigned long panel_waits;
static _Thread_local unsigned long panel_swaps, panel_completed;

unsigned long l540_wait_count(void) { return panel_waits; }
unsigned long l540_swap_count(void) { return panel_swaps; }
unsigned long l540_complete_count(void) { return panel_completed; }

// KWin 5.27 checks EXT_buffer_age even for EGL_BUFFER_PRESERVED.
// Implement the age query only in the private compositor process. Never
// forward B250's incorrect KHR age for a discarded or untracked buffer.
static int panel_preserving(void)
{
    const char *on = getenv("L540X_PANEL_RETAIN");
    const char *age = getenv("KWIN_USE_BUFFER_AGE");
    const char *partial = getenv("KWIN_USE_PARTIAL_UPDATE");
    return l540_active && l540_active() && l540_content &&
           on && !strcmp(on,"1") && age && !strcmp(age,"1") &&
           partial && !strcmp(partial,"0");
}

static const char *panel_extensions(EGLDisplay d,const char *native)
{
    static char names[8192];
    static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
    static EGLDisplay first;
    if (strstr(native,"EGL_EXT_buffer_age") || strlen(native)+32>=sizeof(names))
        return native;
    pthread_mutex_lock(&guard);
    if (!first) {
        snprintf(names,sizeof(names),"%s EGL_EXT_buffer_age",native);
        first=d;
    }
    const char *result=first==d?names:native;
    pthread_mutex_unlock(&guard);
    return result;
}

EGLBoolean eglQuerySurface(EGLDisplay d,EGLSurface s,EGLint what,EGLint *value)
{
    PFNEGLQUERYSURFACEPROC query = (void *)dlsym(RTLD_NEXT,"eglQuerySurface");
    if (!query || query==eglQuerySurface)
        return EGL_FALSE;
    if (what!=EGL_BUFFER_AGE_EXT || !panel_preserving())
        return query(d,s,what,value);
    if (!value)
        return EGL_FALSE;
    *value=0;
    EGLint behavior=0;
    if (!query(d,s,EGL_SWAP_BEHAVIOR,&behavior))
        return EGL_FALSE;
    if (behavior==EGL_BUFFER_PRESERVED && l540_content(d,s)==1 &&
        eglGetCurrentDisplay()==d && eglGetCurrentSurface(EGL_DRAW)==s)
        *value=1;
    return EGL_TRUE;
}

static void retain_panel(EGLDisplay d,EGLConfig config,EGLSurface s)
{
    if (!panel_preserving() || l540_content(d,s)<0)
        return;
    EGLint flags=0,behavior=0;
    if (eglGetConfigAttrib(d,config,EGL_SURFACE_TYPE,&flags) &&
        (flags&EGL_SWAP_BEHAVIOR_PRESERVED_BIT) &&
        eglSurfaceAttrib(d,s,EGL_SWAP_BEHAVIOR,EGL_BUFFER_PRESERVED) &&
        eglQuerySurface(d,s,EGL_SWAP_BEHAVIOR,&behavior) && behavior==EGL_BUFFER_PRESERVED) {
        fprintf(stderr,"L540 driver preserved=1 scope=panel\n");
    } else {
        // Age remains zero if this EGLConfig cannot preserve its pixels.
        fprintf(stderr,"L540 driver preserved=0 scope=panel\n");
    }
}

static int64_t panel_now_us(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t))
        return 0;
    return t.tv_sec*1000000LL+t.tv_nsec/1000;
}

// Debian KWin's GBM backend creates its windows using the EXT entry point.
// Point aliases obtained via eglGetProcAddress at these same functions.
EGLSurface eglCreatePlatformWindowSurfaceEXT(EGLDisplay d, EGLConfig config,
                                             void *native, const EGLint *attrs)
{
    ready();
    PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC create =
        (void *)lookup("eglCreatePlatformWindowSurfaceEXT");
    if (!create || create == eglCreatePlatformWindowSurfaceEXT)
        return EGL_NO_SURFACE;
    EGLSurface s = create(d,config,native,attrs);
    if (s && l540_window) {
        l540_window(native,d,s);
        retain_panel(d,config,s);
    }
    return s;
}

EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s)
{
    PFNEGLDESTROYSURFACEPROC destroy = (void *)dlsym(RTLD_NEXT,"eglDestroySurface");
    if (!destroy || destroy == eglDestroySurface)
        return EGL_FALSE;
    EGLBoolean ok = destroy(d,s);
    if (ok && l540_window)
        l540_window(NULL,d,s);
    return ok;
}

EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s)
{
    PFNEGLSWAPBUFFERSPROC swap = (void *)dlsym(RTLD_NEXT,"eglSwapBuffers");
    if (!swap || swap == eglSwapBuffers)
        return EGL_FALSE;
    uint64_t ticket = l540_begin && l540_finish ? l540_begin(d,s) : 0;
    int wait = ticket && eglGetCurrentContext() != EGL_NO_CONTEXT &&
        eglGetCurrentDisplay() == d && eglGetCurrentSurface(EGL_DRAW) == s;
    int sample=wait && (panel_waits<3 || panel_waits%90<2);
    int64_t enter=sample?panel_now_us():0;
    if (wait) {
        // B250 supplies no EGL_ANDROID_native_fence_sync. Wait on the
        // current GLES queue before the GBM front buffer can be acquired.
        glFinish();
        if (!panel_waits++)
            fprintf(stderr,"L540 driver wait=glFinish before-swap\n");
    }
    int64_t finished=sample?panel_now_us():0;
    EGLBoolean ok = swap(d,s);
    if (sample && ok) {
        int64_t end=panel_now_us();
        if (enter && finished>=enter && end>=finished)
            fprintf(stderr,"L540 wait n=%lu gl_us=%lld swap_us=%lld\n",panel_waits,
                    (long long)(finished-enter),(long long)(end-finished));
    }
    if (ticket)
        l540_finish(ticket,ok && wait);
    if (ticket && ok) {
        ++panel_swaps;
        panel_completed = wait ? panel_swaps : 0;
    }
    return ok;
}
