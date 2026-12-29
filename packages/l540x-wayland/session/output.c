/* SPDX-License-Identifier: MIT
 * Loaded only by our Weston 10 DRM module. The original KMS state machine
 * owns test commits, plane updates, VT pause/resume and flip completion.
 */
#include "config.h"
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include "drm-internal.h"
#include "renderer-gl/gl-renderer.h"
#include "shared/weston-egl-ext.h"
#include "drm-link.h"

struct gl_renderer_interface *gl_renderer;
static const uint32_t formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888 };
static struct paired_output pair = { .fd = { -1, -1 } };
static const struct paired_api api = { .link = &pair };
static struct drm_output *owner;
static bool initialized;
static uint64_t flips;
static uint32_t last_frame;
static uint64_t last_us;
static uint64_t repeated, unmatched, last_sample;
static uint32_t previous_fb;
static int previous = -1;

static bool panel_timing(const drmModeModeInfo *m)
{
    return m->hdisplay == 2160 && m->vdisplay == 1440 && m->clock == 317376 &&
        m->htotal == 2320 && m->vtotal == 1520 &&
        m->hsync_start == 2208 && m->hsync_end == 2240 &&
        m->vsync_start == 1448 && m->vsync_end == 1454 &&
        (m->flags & (DRM_MODE_FLAG_NHSYNC | DRM_MODE_FLAG_NVSYNC)) ==
            (DRM_MODE_FLAG_NHSYNC | DRM_MODE_FLAG_NVSYNC) &&
        !(m->flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)) && m->vscan <= 1;
}

/* Weston may be terminated between a non-blocking atomic commit and its
 * completion. Process at most eight ready batches with a total poll budget
 * of 320 ms. No new repaint and no synthetic finish_frame on timeout. */
void l540_drain(struct drm_backend *b)
{
    struct pollfd p = { .fd = b->drm.fd, .events = POLLIN };
    for (int n = 0; n < 8 && owner &&
         (owner->page_flip_pending || owner->atomic_complete_pending); ++n) {
        int rc = poll(&p, 1, 40);
        if (rc < 0 && errno != EINTR)
            break;
        if (rc > 0 && (p.revents & POLLIN))
            on_drm_input(p.fd, WL_EVENT_READABLE, b);
        else if (rc > 0)
            break;
    }
    weston_log("L540 drain pending=%d\n",
               owner && (owner->page_flip_pending || owner->atomic_complete_pending));
}

int init_egl(struct drm_backend *b)
{
    struct gl_renderer_display_options d = {
        .egl_platform = EGL_PLATFORM_SURFACELESS_MESA,
        .egl_surface_type = EGL_PBUFFER_BIT,
        .drm_formats = formats, .drm_formats_count = ARRAY_LENGTH(formats)
    };
    b->cursors_are_broken = true; /* Render the cursor into the same target. */
    if (b->use_pixman || b->gbm_format != DRM_FORMAT_XRGB8888)
        return -1;
    gl_renderer = weston_load_module("gl-renderer.so", "gl_renderer_interface");
    if (!gl_renderer || gl_renderer->display_create(b->compositor, &d) < 0)
        return -1;
    return weston_plugin_api_register(b->compositor, PAIRED_OUTPUT, &api, sizeof(api));
}

void renderer_switch_binding(struct weston_keyboard *kbd, const struct timespec *t,
                             uint32_t key, void *data)
{
    /* All outputs must stay on the validated renderer. */
}

void drm_output_fini_egl(struct drm_output *o)
{
    if (owner != o)
        return;
    if (initialized)
        gl_renderer->output_destroy(&o->base);
    for (unsigned i = 0; i < 2; ++i) {
        if (pair.fd[i] >= 0)
            close(pair.fd[i]);
        pair.fd[i] = -1;
        drm_fb_unref(o->dumb[i]);
        o->dumb[i] = NULL;
    }
    weston_log("L540 end renders=%" PRIu64 " flips=%" PRIu64 "\n", pair.rendered, flips);
    weston_log("L540 feedback repeat=%" PRIu64 " mismatched=%" PRIu64 "\n", repeated, unmatched);
    owner = NULL;
    initialized = false;
}

int drm_output_init_egl(struct drm_output *o, struct drm_backend *b)
{
    const struct gl_renderer_pbuffer_options p = {
        .width = 16, .height = 16, .drm_formats = formats,
        .drm_formats_count = ARRAY_LENGTH(formats)
    };
    const drmModeModeInfo *m = &to_drm_mode(o->base.current_mode)->mode_info;
    const char *name = "DP-1";
#ifdef L540_VM
    name = "Virtual-1";
#endif
    if (owner || !o->base.name || strcmp(o->base.name, name) ||
        o->gbm_format != DRM_FORMAT_XRGB8888 || !panel_timing(m) ||
        o->base.transform != WL_OUTPUT_TRANSFORM_NORMAL ||
        o->base.scale != 1 || !o->crtc || !o->scanout_plane) {
        weston_log("L540 refusing unexpected output or timing\n");
        return -1;
    }
    owner = o;
    previous = -1;
    last_us = flips = pair.rendered = pair.submitted = 0;
    last_frame = pair.slot = previous_fb = 0;
    repeated = unmatched = last_sample = 0;
    weston_log("L540 output=%s crtc=%u mode=2160x1440 clock=%u totals=%ux%u atomic=%d\n",
               name, o->crtc->crtc_id, m->clock, m->htotal, m->vtotal, b->atomic_modeset);
    for (int i = 0; i < 2; ++i) {
        struct stat st;
        struct drm_fb *fb = drm_fb_create_dumb(b, 2160, 1440, DRM_FORMAT_XRGB8888);
        o->dumb[i] = fb;
        if (!fb || !fb->fb_id || fb->strides[0] != 8640 || fb->size < 8640 * 1440 ||
            drmPrimeHandleToFD(b->drm.fd, fb->handles[0], DRM_CLOEXEC | DRM_RDWR, &pair.fd[i]) ||
            fstat(pair.fd[i], &st) || st.st_size < 8640 * 1440)
            goto fail;
        weston_log("L540 target=%d fb=%u stride=%u bytes=%u inode=%" PRIu64 "\n",
                   i, fb->fb_id, fb->strides[0], fb->size, (uint64_t)st.st_ino);
    }
    if (gl_renderer->output_pbuffer_create(&o->base, &p) < 0)
        goto fail;
    initialized = true;
    return 0;
fail:
    weston_log("L540 output initialization failed errno=%d\n", errno);
    drm_output_fini_egl(o);
    return -1;
}

/* A failed atomic commit must never cause reuse of the live scanout. Only
 * the allocation reference can remain. The current and pending state each
 * own an additional reference until their respective completion paths. */
struct drm_fb *drm_output_render_gl(struct drm_output_state *state, pixman_region32_t *damage)
{
    struct drm_output *o = state->output;
    if (o != owner || !initialized)
        return NULL;
    for (int k = 1; k <= 2; ++k) {
        int i = (previous + k) % 2;
        struct drm_fb *fb = o->dumb[i];
        if (fb->refcnt != 1 || (o->scanout_plane->state_cur &&
                               o->scanout_plane->state_cur->fb == fb))
            continue;
        pair.slot = i;
        o->base.compositor->renderer->repaint_output(&o->base, damage);
        if (pair.rendered != pair.submitted + 1)
            break;
        ++pair.submitted;
        previous = i;
        return drm_fb_ref(fb);
    }
    weston_log("L540 no safe target, ending session\n");
    weston_compositor_exit_with_code(o->base.compositor, 1);
    return NULL;
}

/* Only real KMS completion handlers call this. No readback of display data.
 * GETCRTC returns the current id/timing, not pixels or a framebuffer handle. */
void l540_pageflip(struct drm_output *o, uint32_t frame, unsigned sec, unsigned usec)
{
    if (!o || owner != o || !initialized || !o->crtc || !o->scanout_plane->state_cur)
        return;
    struct drm_fb *fb = o->scanout_plane->state_cur->fb;
    if (!fb)
        return;
    uint64_t now = (uint64_t)sec * 1000000 + usec;
    ++flips;
    if (previous_fb == fb->fb_id)
        repeated++;
    previous_fb = fb->fb_id;
    /* Some DPU versions emit zero/stale timestamps. Always bound the
     * sampling rate, and get the scanout clock independently of pacing. */
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return;
    uint64_t ms = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (flips <= 4 || flips % 180 == 0 ||
        ms - last_sample >= (flips < 180 ? 250 : 5000)) {
        uint64_t seq = 0, ns = 0;
        int clock_ok = !drmCrtcGetSequence(fb->fd, o->crtc->crtc_id, &seq, &ns);
        last_sample = ms;
        drmModeCrtc *crtc = drmModeGetCrtc(fb->fd, o->crtc->crtc_id);
        bool valid = crtc && crtc->mode_valid && panel_timing(&crtc->mode) &&
                     crtc->buffer_id == fb->fb_id;
        weston_log("L540 flip=%" PRIu64 " seq=%u us=%" PRIu64 " fb=%u current=%u verified=%d delta_seq=%u delta_us=%" PRIu64 "\n",
                   flips, frame, now, fb->fb_id, crtc ? crtc->buffer_id : 0,
                   valid, last_us ? frame-last_frame : 0, last_us && now>last_us ? now-last_us : 0);
        if (!valid)
            unmatched++;
        weston_log("L540 scan=%" PRIu64 " seq=%" PRIu64 " ns=%" PRIu64 " ok=%d repeat=%" PRIu64
                   " mismatched=%" PRIu64 "\n", flips, seq, ns, clock_ok, repeated, unmatched);
        if (crtc)
            drmModeFreeCrtc(crtc);
        last_us = now;
        last_frame = frame;
    }
}
