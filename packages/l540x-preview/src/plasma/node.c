// SPDX-License-Identifier: MIT
// Advertise a real, unprivileged render node only on KWin's own socketpair.
// On B250 the wl_drm v2 server can send formats and capabilities but no device.
// No DRM authentication, fd passing, system sockets or primary node involved.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <xf86drm.h>

struct hint {
    struct wl_resource *resource;
    struct wl_listener gone;
    struct wl_event_source *idle;
    int announced;
};
static struct hint *pending;

static void discard(struct wl_listener *l, void *data)
{
    (void)data;
    struct hint *h = wl_container_of(l, h, gone);
    if (h->idle)
        wl_event_source_remove(h->idle);
    wl_list_remove(&l->link);
    pending = NULL;
    free(h);
}

static void device(void *data)
{
    static const char path[] = "/dev/dri/renderD128";
    struct hint *h = data;
    h->idle = NULL;
    if (h->announced)
        return;
    int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return;
    struct stat st;
    int ok = !fstat(fd, &st) && S_ISCHR(st.st_mode) && major(st.st_rdev) == 226 &&
        minor(st.st_rdev) == 128 && drmGetNodeTypeFromFd(fd) == DRM_NODE_RENDER;
    close(fd);
    if (ok) {
        h->announced = 1;
        wl_resource_post_event(h->resource, 0, path); // wl_drm.device(string)
        fprintf(stderr, "L540x: local wl_drm render node announced\n");
    }
}

static void event(void *data, enum wl_protocol_logger_type type,
                  const struct wl_protocol_logger_message *msg)
{
    struct wl_resource *r = msg->resource;
    if (type != WL_PROTOCOL_LOGGER_EVENT || wl_resource_get_version(r) != 2 ||
        strcmp(wl_resource_get_class(r), "wl_drm"))
        return;
    uid_t uid;
    pid_t pid;
    wl_client_get_credentials(wl_resource_get_client(r), &pid, &uid, NULL);
    // A socketpair created by KWin before exec retains the compositor's credentials.
    if (uid != getuid() || pid != getpid())
        return;
    if (!pending) {
        pending = calloc(1, sizeof(*pending));
        if (!pending)
            return;
        pending->resource = r;
        pending->gone.notify = discard;
        wl_resource_add_destroy_listener(r, &pending->gone);
    }
    if (r != pending->resource)
        return;
    if (!strcmp(msg->message->name, "device"))
        pending->announced = 1;
    if (!strcmp(msg->message->name, "capabilities") && !pending->announced && !pending->idle)
        pending->idle = wl_event_loop_add_idle(data, device, pending);
}

struct wl_display *wl_display_create(void)
{
    struct wl_display *(*next)(void) = dlsym(RTLD_NEXT, "wl_display_create");
    struct wl_display *d = next ? next() : NULL;
    if (d && getuid() && getenv("L540_KWIN_NODE"))
        wl_display_add_protocol_logger(d, event, wl_display_get_event_loop(d));
    return d;
}
