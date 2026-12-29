/* SPDX-License-Identifier: MIT
 * Included in this session's private Weston shell. Authentication belongs to
 * LightDM. Neither a Wayland client nor a change of VT can resume a locked seat.
 */
#pragma once
#include <systemd/sd-bus.h>
#include "drm-link.h"

static struct {
    sd_bus *bus;
    struct wl_event_source *source;
    const struct paired_api *api;
    char *owner;
    char *path;
} seat_guard;

static void seat_guard_fini(void)
{
    if (seat_guard.source)
        wl_event_source_remove(seat_guard.source);
    sd_bus_flush_close_unref(seat_guard.bus);
    free(seat_guard.owner);
    free(seat_guard.path);
    memset(&seat_guard, 0, sizeof seat_guard);
}

static void hide_workspaces(struct desktop_shell *shell)
{
    seat_guard.api->link->blank = true;
    if (!shell->locked)
        lock(shell);
    weston_compositor_damage_all(shell->compositor);
}

static int greeter_reply(sd_bus_message *msg, void *data, sd_bus_error *err)
{
    if (sd_bus_message_is_method_error(msg, NULL))
        weston_log("L540 greeter declined lock, staying blank\n");
    return 0;
}

static void show_greeter(struct desktop_shell *shell)
{
    const char *path = getenv("XDG_SEAT_PATH");
    hide_workspaces(shell);
    if (path && sd_bus_call_method_async(seat_guard.bus, NULL, "org.freedesktop.DisplayManager",
                                        path, "org.freedesktop.DisplayManager.Seat", "Lock",
                                        greeter_reply, NULL, "") >= 0 && sd_bus_flush(seat_guard.bus) >= 0)
        weston_log("L540 requested LightDM lock\n");
    else
        weston_log("L540 LightDM lock failed, staying blank\n");
}

static void lock_key(struct weston_keyboard *kbd, const struct timespec *t, uint32_t key, void *data)
{
    show_greeter(data);
}

static int seat_signal(sd_bus_message *msg, void *data, sd_bus_error *err)
{
    struct desktop_shell *shell = data;
    const char *sender = sd_bus_message_get_sender(msg);
    if (!sender || strcmp(sender, seat_guard.owner) ||
        !sd_bus_message_get_path(msg) || strcmp(sd_bus_message_get_path(msg), seat_guard.path) ||
        sd_bus_message_is_empty(msg) <= 0)
        return 0;
    if (sd_bus_message_is_signal(msg, "org.freedesktop.login1.Session", "Lock")) {
        if (!seat_guard.api->link->blank)
            show_greeter(shell);
    } else if (sd_bus_message_is_signal(msg, "org.freedesktop.login1.Session", "Unlock") &&
               seat_guard.api->link->blank) {
        seat_guard.api->link->blank = false;
        if (shell->locked)
            resume_desktop(shell);
        weston_compositor_damage_all(shell->compositor);
        weston_log("L540 logind unlock\n");
    }
    return 0;
}

static int seat_bus_ready(int fd, uint32_t mask, void *data)
{
    struct desktop_shell *shell = data;
    int r;
    do {
        r = sd_bus_process(seat_guard.bus, NULL);
    } while (r > 0);
    if (r < 0 || (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))) {
        weston_log("L540 login bus lost\n");
        hide_workspaces(shell);
        weston_compositor_exit_with_code(shell->compositor, 1);
    }
    return 0;
}

static int seat_guard_init(struct desktop_shell *shell)
{
    struct weston_compositor *ec = shell->compositor;
    sd_bus_message *reply = NULL;
    const char *session = getenv("XDG_SESSION_ID");
    const char *owner, *obj;
    seat_guard.api = weston_plugin_api_get(ec, PAIRED_OUTPUT, sizeof(struct paired_api));
    if (!seat_guard.api)
        return -1;
    /* The unprivileged test adapter has no seat, bus, input or primary node. */
    if (access("/kit/offscreen.so", F_OK) == 0 && access("/dev/dri/card0", F_OK) != 0 &&
        access("/run/dbus/system_bus_socket", F_OK) != 0)
        return 0;
    if (!session || !getenv("XDG_SEAT_PATH") || sd_bus_open_system(&seat_guard.bus) < 0)
        goto fail;
    if (sd_bus_call_method(seat_guard.bus, "org.freedesktop.login1", "/org/freedesktop/login1",
                           "org.freedesktop.login1.Manager", "GetSession", NULL,
                           &reply, "s", session) < 0 ||
        sd_bus_message_read(reply, "o", &obj) <= 0 ||
        !(owner = sd_bus_message_get_sender(reply)) || *owner != ':' ||
        !(seat_guard.owner = strdup(owner)) || !(seat_guard.path = strdup(obj)))
        goto fail;
    reply = sd_bus_message_unref(reply);
    const char *signals[] = { "Lock", "Unlock" };
    for (unsigned i = 0; i < 2; i++)
        if (sd_bus_match_signal(seat_guard.bus, NULL, seat_guard.owner, seat_guard.path,
                                "org.freedesktop.login1.Session", signals[i], seat_signal, shell) < 0)
            goto fail;
    seat_guard.source = wl_event_loop_add_fd(wl_display_get_event_loop(ec->wl_display),
                                             sd_bus_get_fd(seat_guard.bus), WL_EVENT_READABLE,
                                             seat_bus_ready, shell);
    if (!seat_guard.source ||
        !weston_compositor_add_key_binding(ec, KEY_L, MODIFIER_SUPER, lock_key, shell))
        goto fail;
    wl_event_source_check(seat_guard.source);
    weston_log("L540 LightDM seat guard ready\n");
    return 0;
fail:
    sd_bus_message_unref(reply);
    seat_guard_fini();
    return -1;
}
