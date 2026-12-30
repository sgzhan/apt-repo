// SPDX-License-Identifier: MIT
// KWin 5.27 imports newer GBM entry points than the B250 driver exports.
// Never exchange BO pointers with Mesa or silently drop requested usage flags.
#include <gbm.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

char *gbm_format_get_name(uint32_t fmt, struct gbm_format_name_desc *d)
{
    if (!d)
        return NULL;
    if (fmt == GBM_BO_FORMAT_XRGB8888)
        fmt = GBM_FORMAT_XRGB8888;
    else if (fmt == GBM_BO_FORMAT_ARGB8888)
        fmt = GBM_FORMAT_ARGB8888;
    fmt &= ~(UINT32_C(1) << 31);
    for (unsigned k = 0; k < 4; k++)
        d->name[k] = (char)((fmt >> (8 * k)) & 255);
    d->name[4] = 0;
    return d->name;
}

struct gbm_bo *gbm_bo_create_with_modifiers2(struct gbm_device *dev,
        uint32_t w, uint32_t h, uint32_t fmt, const uint64_t *mods,
        unsigned n, uint32_t flags)
{
    if (!dev || !w || !h || !mods || !n) {
        errno = EINVAL;
        return NULL;
    }
    for (unsigned i = 0; i < n; i++) {
        if (mods[i] != 0)
            continue;
        struct gbm_bo *bo = gbm_bo_create(dev, w, h, fmt, flags);
        if (!bo)
            return NULL;
        if (gbm_bo_get_modifier(bo) == 0 && gbm_bo_get_plane_count(bo) == 1 &&
            gbm_bo_get_format(bo) == fmt)
            return bo;
        gbm_bo_destroy(bo);
        break;
    }
    errno = ENOTSUP;
    return NULL;
}
