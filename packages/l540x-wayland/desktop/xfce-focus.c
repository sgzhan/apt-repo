/* SPDX-License-Identifier: MIT
 * Included only in the nested desktop-shell build. The supervisor identifies
 * a running application by its one-byte launcher request. Never look up a
 * window by a user-controlled title, app_id or a namespaced PID.
 */
#include <fcntl.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

static const char focus_ids[] = "fetqcgv";
static int focus_fd = -1;
static struct wl_event_source *focus_event;

static bool
studio_owns_view(struct weston_view *view, char id)
{
    struct wl_resource *r = view->surface->resource;
    struct sockaddr_un addr = {0};
    socklen_t size = sizeof(addr);
    char name[] = "/work/runtime/xf-app-0";
    int fd;

    if (!r || !get_shell_surface(view->surface) ||
        view->surface != weston_surface_get_main_surface(view->surface))
        return false;
    name[sizeof(name) - 2] = id;
    fd = wl_client_get_fd(wl_resource_get_client(r));
    return fd >= 0 && !getsockname(fd, (struct sockaddr *)&addr, &size) &&
        addr.sun_family == AF_UNIX &&
        size == offsetof(struct sockaddr_un, sun_path) + sizeof(name) &&
        !memcmp(name, addr.sun_path, sizeof(name));
}

static int
studio_focus_request(int fd, uint32_t mask, void *data)
{
    struct desktop_shell *shell = data;
    struct weston_view *v;
    struct weston_seat *seat;
    struct weston_keyboard *kbd;
    char ids[64];
    ssize_t n = read(fd, ids, sizeof(ids));

    if (n < 1 || !(mask & WL_EVENT_READABLE) || shell->locked)
        return 0;
    char id = ids[n-1];
    if (id == 'z') {
        weston_compositor_exit(shell->compositor);
        return 0;
    }
    if (!id || !strchr(focus_ids, id))
        return 0;
    struct weston_layer *layers[] = {
        &shell->fullscreen_layer,
        &get_current_workspace(shell)->layer,
        &shell->minimized_layer
    };
    wl_list_for_each(seat, &shell->compositor->seat_list, link) {
        kbd = weston_seat_get_keyboard(seat);
        if (!kbd || kbd->grab != &kbd->default_grab)
            continue;
        for (size_t i = 0; i < sizeof(layers)/sizeof(layers[0]); ++i) {
            wl_list_for_each(v, &layers[i]->view_list.link, layer_link.link) {
                if (!studio_owns_view(v, id))
                    continue;
                /* Use the normal shell path for input, modal children, layer
                 * changes, fullscreen and previously minimized surfaces. */
                activate(shell, v, seat, WESTON_ACTIVATE_FLAG_CONFIGURE);
                if (getenv("STUDIO_MEASURE"))
                    weston_log("Studio restored panel client %c\n", id);
                return 0;
            }
        }
    }
    return 0;
}

static void
studio_focus_fini(void)
{
    if (focus_event)
        wl_event_source_remove(focus_event);
    focus_event = NULL;
    if (focus_fd >= 0)
        close(focus_fd);
    focus_fd = -1;
}

static int
studio_focus_init(struct desktop_shell *shell)
{
    struct wl_display *display = shell->compositor->wl_display;
    struct stat st;
    char name[] = "xf-app-0";

    if (!getuid() || !getenv("XDG_RUNTIME_DIR") ||
        strcmp(getenv("XDG_RUNTIME_DIR"), "/work/runtime"))
        return -1;
    for (size_t i = 0; focus_ids[i]; ++i) {
        name[sizeof(name) - 2] = focus_ids[i];
        if (wl_display_add_socket(display, name))
            return -1;
    }
    focus_fd = open("/work/runtime/raise", O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (focus_fd >= 0 && !fstat(focus_fd, &st) && S_ISFIFO(st.st_mode) &&
        st.st_uid == getuid() && !(st.st_mode & 0077))
        focus_event = wl_event_loop_add_fd(wl_display_get_event_loop(display),
            focus_fd, WL_EVENT_READABLE, studio_focus_request, shell);
    if (!focus_event) {
        studio_focus_fini();
        return -1;
    }
    return 0;
}
