/* SPDX-License-Identifier: MIT
 * The VKMS test guest's llvmpipe lacks EGL_EXT_image_dma_buf_import.
 * Only a VM build is allowed to use this CPU copy. No fallback on a laptop.
 */
#ifndef L540_VM
#error This file belongs to the virtual renderer only
#endif
#include <sys/mman.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>

static void vm_copy_to_vkms(int fd)
{
    const size_t len = 8640 * 1440;
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_WRITE | DMA_BUF_SYNC_START };
    uint32_t *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ENSURE_PAIR(p != MAP_FAILED);
    ENSURE_PAIR(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 4320, 720, GL_RGBA, GL_UNSIGNED_BYTE, p);
    ENSURE_PAIR(glGetError() == GL_NO_ERROR);
    uint32_t sig = 2166136261u;
    for (size_t i = 0; i < len / 4; i++) {
        uint32_t v = p[i];
        p[i] = (v & 0xff00ff00u) | ((v & 255u) << 16) | ((v >> 16) & 255u);
        if (!(i & 31))
            sig = (sig ^ p[i]) * 16777619u;
    }
    sync.flags = DMA_BUF_SYNC_WRITE | DMA_BUF_SYNC_END;
    ENSURE_PAIR(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
    ENSURE_PAIR(!munmap(p, len));
    if (dst.sink->rendered < 12)
        weston_log("L540 VM-only CPU staging slot=%u sample=%08x\n", dst.sink->slot, sig);
}
