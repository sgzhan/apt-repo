/* SPDX-License-Identifier: MIT
 * Supply the compositor's real render node to the Xwayland wl_drm v2
 * listener if the B250 server only advertises capabilities and formats.
 * No authentication event, descriptor substitution or primary device.
 */
#include <libweston/libweston.h>
#include <xf86drm.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#ifdef LAB_SEPARATE_SOCKET
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>

/* For a rootful Xwayland in a sibling PID namespace, peer PID is not
 * usable for routing. Check the server-side endpoint instead. Only the
 * Xfce namespace receives this socket. The existing UID and render node
 * checks below still apply. Other clients stay on the regular socket. */
static int xsession_client(struct wl_resource *r)
{
    static const char path[] = "/work/runtime/xsession";
    struct sockaddr_un addr = {0};
    socklen_t len = sizeof(addr);
    int fd = wl_client_get_fd(wl_resource_get_client(r));
    return fd >= 0 && !getsockname(fd, (struct sockaddr *)&addr, &len) &&
           addr.sun_family == AF_UNIX &&
           len == offsetof(struct sockaddr_un, sun_path) + sizeof(path) &&
           !memcmp(addr.sun_path, path, sizeof(path));
}
#endif

static const char node[] = "/dev/dri/renderD128";
static struct wl_listener ending, gone;
static struct wl_resource *target;
static struct wl_protocol_logger *logger;
static struct wl_event_source *timer;
static struct wl_event_loop *loop;
static int advertised;

static void forget(struct wl_listener *l, void *unused)
{
    if (timer)
        wl_event_source_remove(timer);
    timer = NULL;
    wl_list_remove(&l->link);
    target = NULL;
    advertised = 0;
}

static void send_device(void *unused)
{
    timer = NULL;
    if (!target || advertised)
        return;
    int fd = open(node, O_RDWR | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != 226 ||
        minor(st.st_rdev) != 128 || drmGetNodeTypeFromFd(fd) != DRM_NODE_RENDER)
        _exit(72);
    close(fd);
    /* device(string), event 0 in Xwayland 22.1.9 hw/xwayland/drm.xml */
    wl_resource_post_event(target, 0, node);
    fprintf(stderr, "XW node announced renderD128\n");
}
static void seen(void *data, enum wl_protocol_logger_type type,
                 const struct wl_protocol_logger_message *m)
{
    if (strcmp(wl_resource_get_class(m->resource), "wl_drm"))
        return;
#ifdef LAB_SEPARATE_SOCKET
    if (!xsession_client(m->resource))
        return;
#else
    /* In a multi-app lab only Xwayland gets this hint. Weston creates
     * its socketpair locally before launching the X server. Clients in
     * sibling PID namespaces have no PID here. Leave their wl_drm state
     * (including any authentication requests) entirely to libweston. */
    if (getenv("LAB_MULTI")) {
        pid_t peer;
        wl_client_get_credentials(wl_resource_get_client(m->resource), &peer, NULL, NULL);
        if (peer != getpid())
            return;
    }
#endif
    if (type == WL_PROTOCOL_LOGGER_REQUEST) {
        if (!strcmp(m->message->name, "authenticate"))
            _exit(73);
        return;
    }
    if (wl_resource_get_version(m->resource) != 2)
        _exit(74);
    if (!target) {
        uid_t uid;
        wl_client_get_credentials(wl_resource_get_client(m->resource), NULL, &uid, NULL);
        if (uid != getuid())
            _exit(75);
        target = m->resource;
        gone.notify = forget;
        wl_resource_add_destroy_listener(target, &gone);
    }
    if (m->resource != target)
        _exit(76);
    if (!strcmp(m->message->name, "device")) {
        if (advertised || m->arguments_count != 1 || !m->arguments[0].s ||
            strcmp(m->arguments[0].s, node))
            _exit(77);
        advertised = 1;
        return;
    }
    if (!strcmp(m->message->name, "capabilities") && !advertised && !timer) {
        timer = wl_event_loop_add_idle(loop, send_device, NULL);
        if (!timer)
            _exit(78);
    }
}
static void finish(struct wl_listener *l, void *unused)
{
    if (target)
        forget(&gone, NULL);
    wl_protocol_logger_destroy(logger);
    wl_list_remove(&l->link);
}
int wet_module_init(struct weston_compositor *c, int *argc, char *argv[])
{
    if (!getenv("LAB_XW_DEVICE") || !getuid() || !access("/dev/dri/card0", F_OK) ||
        !getenv("XDG_RUNTIME_DIR") || strcmp(getenv("XDG_RUNTIME_DIR"), "/work/runtime"))
        return -1;
#ifdef LAB_SEPARATE_SOCKET
    if (getenv("LAB_MULTI") || wl_display_add_socket(c->wl_display, "xsession"))
        return -1;
    fprintf(stderr, "XW dedicated socket xsession ready\n");
#endif
    loop = wl_display_get_event_loop(c->wl_display);
    logger = wl_display_add_protocol_logger(c->wl_display, seen, NULL);
    if (!logger)
        return -1;
    ending.notify = finish;
    wl_signal_add(&c->destroy_signal, &ending);
    return 0;
}
