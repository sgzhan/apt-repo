/* SPDX-License-Identifier: MIT
 * Private single-output renderer for pinned libweston 10.
 * No DRM master; no displayed framebuffer; no EGL swaps or full image blits.
 */
#pragma once
#include "link.h"
#include <stdio.h>
#include <unistd.h>

static struct {
    struct weston_output *output;
    struct paired_output *sink;
    GLuint texture[2], fb[2];
    EGLImageKHR image[2];
    int in_frame;
} dst;

#define ENSURE_PAIR(ok)                                                                            \
    do {                                                                                           \
        if (!(ok)) {                                                                               \
            fprintf(stderr, "Output paired error line=%d\n", __LINE__);                            \
            _exit(97);                                                                             \
        }                                                                                          \
    } while (0)

static void bind_pair(struct weston_output *output, struct gl_renderer *gr)
{
    const struct paired_api *api =
        weston_plugin_api_get(output->compositor, PAIRED_OUTPUT, sizeof(*api));
    ENSURE_PAIR(api && api->link && !api->link->rendered && !dst.output && gr->create_image &&
                gr->destroy_image && gr->image_target_texture_2d);
    dst.output = output;
    dst.sink = api->link;
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    ENSURE_PAIR(limit >= 4320);
    glGenTextures(2, dst.texture);
    glGenFramebuffers(2, dst.fb);
    glActiveTexture(GL_TEXTURE0);
    for (unsigned i = 0; i < 2; i++) {
        const EGLint attrs[] = {EGL_WIDTH,
                                4320,
                                EGL_HEIGHT,
                                720,
                                EGL_LINUX_DRM_FOURCC_EXT,
                                DRM_FORMAT_XRGB8888,
                                EGL_DMA_BUF_PLANE0_FD_EXT,
                                dst.sink->fd[i],
                                EGL_DMA_BUF_PLANE0_OFFSET_EXT,
                                0,
                                EGL_DMA_BUF_PLANE0_PITCH_EXT,
                                17280,
                                EGL_NONE};
        dst.image[i] =
            gr->create_image(gr->egl_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
        ENSURE_PAIR(dst.image[i] != EGL_NO_IMAGE_KHR);
        glBindTexture(GL_TEXTURE_2D, dst.texture[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gr->image_target_texture_2d(GL_TEXTURE_2D, dst.image[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, dst.fb[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst.texture[i],
                               0);
        ENSURE_PAIR(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
                    glGetError() == GL_NO_ERROR);
        fprintf(stderr,
                "Output paired slot=%u size=4320x720 egl=17280 dpu=8640 format=XR24 fbo=complete\n",
                i);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

/* Even screen rows map to the left half, odd rows to the right.
 * For source pixel centre y = 2*j + parity + .5 the viewport coordinate
 * is (y + .5 - parity)/2 = j + .5. The EGL image uses a top-down layout.
 * Paint nodes, clip regions and texture coordinates stay in Weston units.
 */
static void paired_repaint(struct weston_output *output, struct gl_output_state *go,
                           struct gl_renderer *gr, pixman_region32_t *damage)
{
    ENSURE_PAIR(!shadow_exists(go) && !gr->fan_debug && output->current_mode->width == 2160 &&
                output->current_mode->height == 1440 && !dst.in_frame);
    if (!dst.output)
        bind_pair(output, gr);
    ENSURE_PAIR(dst.output == output && dst.sink->rendered == dst.sink->submitted);
    glBindFramebuffer(GL_FRAMEBUFFER, dst.fb[dst.sink->rendered % 2]);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int p = 0; p < 2; p++) {
        glViewport(2160 * p, 0, 2160, 720);
        go->output_matrix = output->matrix;
        weston_matrix_translate(&go->output_matrix, -1080.0, -720.0 + 0.5 - p, 0);
        weston_matrix_scale(&go->output_matrix, 2.0 / 2160, 2.0 / 1440, 1);
        repaint_views(output, &output->region);
    }
    glFinish();
    ENSURE_PAIR(glGetError() == GL_NO_ERROR);
    dst.in_frame = 1;
    wl_signal_emit(&output->frame_signal, damage);
    dst.in_frame = 0;
    dst.sink->rendered++;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ENSURE_PAIR(glGetError() == GL_NO_ERROR);
}

/* Diagnostics in frame_signal request two rows per tile and an isolated
 * 16x16 layout patch. Read each half of the patch in one call. */
static int paired_pixels(struct weston_output *output, GLenum format, void *pixels, uint32_t x,
                         uint32_t y, uint32_t width, uint32_t height)
{
    if (!dst.in_frame || dst.output != output || format != GL_RGBA || !pixels ||
        !(height == 2 || (width == 16 && height == 16)) || !width || width > 2160 ||
        x > 2160 - width || y > 1440 - height)
        return -1;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (height == 16) {
        uint32_t scratch[8][16];
        for (unsigned j = 0; j < 2; j++) {
            unsigned row = 1439 - y - j;
            glReadPixels(x + 2160 * (row & 1), row / 2 - 7, 16, 8, GL_RGBA, GL_UNSIGNED_BYTE,
                         scratch);
            if (glGetError() != GL_NO_ERROR)
                return -1;
            for (unsigned k = 0; k < 8; k++)
                memcpy((uint8_t *)pixels + 64 * (j + 2 * k), scratch[7 - k], 64);
        }
        return 0;
    }
    for (unsigned j = 0; j < height; j++) {
        unsigned row = 1439 - y - j;
        glReadPixels(x + 2160 * (row & 1), row / 2, width, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                     (uint8_t *)pixels + j * width * 4);
    }
    return glGetError() == GL_NO_ERROR ? 0 : -1;
}

static void paired_destroy(struct weston_output *output, struct gl_renderer *gr)
{
    if (!dst.output)
        return;
    ENSURE_PAIR(dst.output == output && !dst.in_frame && !use_output(output));
    glDeleteFramebuffers(2, dst.fb);
    glDeleteTextures(2, dst.texture);
    for (int i = 0; i < 2; i++)
        ENSURE_PAIR(gr->destroy_image(gr->egl_display, dst.image[i]));
    ENSURE_PAIR(glGetError() == GL_NO_ERROR);
    fprintf(stderr, "Output paired destroyed=%u\n", dst.sink->rendered);
    memset(&dst, 0, sizeof(dst));
}
