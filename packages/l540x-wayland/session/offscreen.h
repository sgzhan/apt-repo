/* SPDX-License-Identifier: MIT
 * Offline smoke adapter. The renderer and all its EGL code are identical
 * to the login version. No primary node, input, X socket or system bus.
 */
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/dma-buf.h>
#include <unistd.h>
#include "drm-link.h"
static struct paired_output test_sink = { .fd = { -1, -1 } };
static const struct paired_api test_api = { .link = &test_sink };
static struct gbm_device *test_gbm;
static struct gbm_bo *test_bo[2];
static int test_fd = -1;

/* Check the GPU renderer's native top-down scanout layout without ever
 * looking at a user surface. These marker views exist only in the lab. */
static struct weston_layer markers;
static struct weston_surface *strips[8];
static unsigned checked[2], bad;

static int test_markers(struct weston_compositor *ec)
{
    weston_layer_init(&markers, ec);
    weston_layer_set_position(&markers, WESTON_LAYER_POSITION_TOP_UI);
    for (unsigned y = 0; y < 8; ++y) {
        struct weston_surface *s = strips[y] = weston_surface_create(ec);
        if (!s) return -1;
        struct weston_view *v = weston_view_create(s);
        if (!v) return -1;
        weston_surface_set_color(s, !!(y & 1), !!(y & 2), !!(y & 4), 1);
        pixman_region32_fini(&s->opaque);
        pixman_region32_init_rect(&s->opaque, 0, 0, 63, 1);
        weston_surface_set_size(s, 63, 1);
        weston_view_set_position(v, 2079, 1389 + y);
        s->is_mapped = v->is_mapped = true;
        weston_layer_entry_insert(&markers.view_list, &v->layer_link);
        weston_surface_damage(s);
    }
    return 0;
}

static void test_read(void)
{
    if (test_sink.submitted < 20 || test_sink.submitted % 17)
        return;
    unsigned slot = test_sink.slot;
    int fd = test_sink.fd[slot];
    const size_t len = 8640u * 1440u;
    const uint32_t rgb[] = {0, 0xff0000, 0x00ff00, 0xffff00,
                            0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};
    uint32_t *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    if (p == MAP_FAILED || ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) {
        weston_log("L540 lab read unavailable errno=%d\n", errno);
        _exit(93);
    }
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 63; ++x) {
            unsigned k = (1389 + y) * 2160 + 2079 + x;
            bad += (p[k] & 0xffffff) != rgb[y];
        }
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) || munmap(p, len))
        _exit(94);
    checked[slot] += 504;
}

static int test_start(struct weston_compositor *ec)
{
    if (getuid() != 1000 || access("/dev/dri/card0", F_OK) == 0 ||
        access("/dev/input", F_OK) == 0 || access("/tmp/.X11-unix", F_OK) == 0 ||
        access("/run/dbus/system_bus_socket", F_OK) == 0 || getenv("DISPLAY"))
        return -1;
    test_fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (test_fd < 0 || !(test_gbm = gbm_create_device(test_fd)))
        return -1;
    for (int i = 0; i < 2; ++i) {
        struct stat st;
        test_bo[i] = gbm_bo_create(test_gbm, 4320, 720, GBM_FORMAT_XRGB8888,
                                   GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);
        if (!test_bo[i]) return -1;
        weston_log("L540 new target pitch=%u mod=%llx offset=%u planes=%d\n",
                   gbm_bo_get_stride(test_bo[i]), (unsigned long long)gbm_bo_get_modifier(test_bo[i]),
                   gbm_bo_get_offset(test_bo[i], 0), gbm_bo_get_plane_count(test_bo[i]));
        /* A fresh empty linear allocation is only a storage provider here.
         * No GBM client ever writes or displays it with the allocator pitch.
         * EGL always receives the exact panel row-pair pitch, 17280. */
        if (gbm_bo_get_stride(test_bo[i]) < 17280 ||
            gbm_bo_get_modifier(test_bo[i]) || gbm_bo_get_offset(test_bo[i], 0) ||
            gbm_bo_get_plane_count(test_bo[i]) != 1)
            return -1;
        test_sink.fd[i] = gbm_bo_get_fd(test_bo[i]);
        if (test_sink.fd[i] < 0 || fstat(test_sink.fd[i], &st) || st.st_size < 17280 * 720)
            return -1;
        weston_log("L540 private target=%d bytes=%lld pitch=17280\n",i,(long long)st.st_size);
    }
    if (test_markers(ec)) return -1;
    return weston_plugin_api_register(ec, PAIRED_OUTPUT, &test_api, sizeof(test_api));
}
static void test_stop(void)
{
    for (int i = 0; i < 8; i++)
        weston_surface_destroy(strips[i]);
    weston_layer_fini(&markers);
    weston_log("L540 marker pixels slot0=%u slot1=%u mismatch=%u\n", checked[0], checked[1], bad);
    weston_log("L540 private renders=%llu\n", (unsigned long long)test_sink.submitted);
    for (int i = 0; i < 2; ++i) {
        close(test_sink.fd[i]);
        gbm_bo_destroy(test_bo[i]);
    }
    gbm_device_destroy(test_gbm);
    close(test_fd);
}
