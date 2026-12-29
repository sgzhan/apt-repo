#!/usr/bin/env python3
"""Use the verified upstream DRM backend, without a GBM scanout surface."""
from pathlib import Path
import hashlib
import sys

source, build, paired = map(Path, sys.argv[1:4])
lib = source/'libweston'
drm = lib/'backend-drm'
gl = lib/'renderer-gl'


def change(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError(f"Unexpected source for {old[:65]}")
    return text.replace(old, new)


def remove(text, start, end, replacement=""):
    i = text.index(start)
    j = text.index(end, i)
    return change(text, text[i:j], replacement)


def verified(path, digest):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != digest:
        raise ValueError("unexpected input " + str(path))
    return raw.decode()


def write(file, data):
    with (build/file).open("x", encoding="utf-8") as f:
        f.write(data)


# Do not use the X11 path's red/blue permutation. The two rows already have
# the correct component order in the DPU buffer.
for stage in ("vertex", "fragment"):
    data = (gl / f"{stage}.glsl").read_bytes()
    write(stage + "-shader.h", f"static const char {stage}_shader[] = " +
          "{" + ",".join(map(str, data)) + ",0};\n")

s = verified(gl/"gl-renderer.c", "b451ccfa6b01d3fedff20fe40637c947993d459280f4621665aba9d79c313e05")
key = "static void\ngl_renderer_repaint_output("
s = change(s, key, '#include "sink.h"\n\n' + key)
s = remove(s, "\tEGLBoolean ret;\n\tstatic int errored;\n\t/* areas we've damaged",
           "\tstruct weston_paint_node *pnode;")
s = remove(s, "\t/* Calculate the global GL matrix */", "\tgo->border_status = BORDER_STATUS_CLEAN;",
           "\tpaired_repaint(output, go, gr, output_damage);\n"
           "\tgo->end_render_sync = create_render_sync(gr);\n\tglFlush();\n")
s = remove(s, "\t/* We have to submit the render sync objects after swap buffers,",
           "\ttimeline_submit_render_sync(gr, output, go->begin_render_sync,")
s = change(s, "\tglReadPixels(x, y, width, height, gl_format,\n\t\t     GL_UNSIGNED_BYTE, pixels);\n\n\treturn 0;",
           "\t(void)gl_format;\n\treturn -1; /* No pixel capture in a login session. */")
s = change(s, "\tfor (i = 0; i < 2; i++)\n\t\tpixman_region32_fini(&go->buffer_damage[i]);",
           "\tpaired_destroy(output, gr);\n\tfor (i = 0; i < 2; i++)\n\t\tpixman_region32_fini(&go->buffer_damage[i]);")
write("login-gl.c", s)

s = verified(paired/"renderer.h", "2882d223ed48fae11bc3226d4f8c67a6b23a3b3099df6792576c7cb5c16244f3")
s = remove(s, " * Private single-output", " */", " * Single DPU output. GL borrows PRIME fds from the KMS backend.\n")
s = change(s, '#include "link.h"', '#include "drm-link.h"')
s = remove(s, "/* Diagnostics in frame_signal", "static void paired_destroy")
s = change(s, "dst.sink->rendered % 2", "dst.sink->slot")
s = change(s, "for (int p = 0; p < 2; p++) {", "for (int p = 0; !dst.sink->blank && p < 2; p++) {")
s = change(s, 'fprintf(stderr, "Output paired destroyed=%u\\n", dst.sink->rendered);',
           'weston_log("L540 targets released\\n");')
s = change(s, "ENSURE_PAIR(limit >= 4320);",
           """ENSURE_PAIR(limit >= 4320);
#ifndef L540_VM
    ENSURE_PAIR(glGetString(GL_RENDERER) &&
                !strcmp((const char *)glGetString(GL_RENDERER), "Maleoon 910"));
#endif""")
# The llvmpipe adapter is never part of the shipped renderer.
if len(sys.argv) == 5 and sys.argv[4] == "--vm":
    s = remove(s, "        const EGLint attrs[]", "        glBindTexture(")
    s = change(s, "        gr->image_target_texture_2d(GL_TEXTURE_2D, dst.image[i]);",
               "        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4320, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);")
    s = change(s, "static void paired_repaint(", '#include "vm-staging.h"\nstatic void paired_repaint(')
    s = change(s, "    dst.in_frame = 1;", "    vm_copy_to_vkms(dst.sink->fd[dst.sink->slot]);\n    dst.in_frame = 1;")
    s = remove(s, "    for (int i = 0; i < 2; i++)\n        ENSURE_PAIR(gr->destroy_image", "    ENSURE_PAIR(glGetError()")
write("sink.h", s)

s = (drm/"drm-internal.h").read_text()
s = change(s, "#ifdef BUILD_DRM_GBM\nint\ninit_egl", "#if 1 /* separate DPU renderer */\nint\ninit_egl")
s += "\nvoid l540_pageflip(struct drm_output *, uint32_t, unsigned, unsigned);\n"
s += "void l540_drain(struct drm_backend *);\n"
(drm/"drm-internal.h").write_text(s)
s = (drm/"drm.c").read_text()
s = change(s, "\tb->shutting_down = true;", "\tl540_drain(b);\n\tb->shutting_down = true;")
(drm/"drm.c").write_text(s)
s = (drm/"kms.c").read_text()
s = change(s, "\tdrm_output_update_complete(output, flags, sec, usec);",
           "\tl540_pageflip(output, frame, sec, usec);\n\tdrm_output_update_complete(output, flags, sec, usec);", 2)
(drm/"kms.c").write_text(s)
s = (drm/"fb.c").read_text()
s = change(s, "\tmemset(&map_arg, 0, sizeof map_arg);",
           "\tif (!b->use_pixman)\n\t\treturn fb;\n\n\tmemset(&map_arg, 0, sizeof map_arg);")
(drm/"fb.c").write_text(s)

# The nested helper intentionally refuses primary nodes. Build a different
# helper for this private Weston stack. It never sends a primary device, only
# the original render-node hint to the dedicated Xwayland socket.
s = verified(build/"render-node.c","630d0d816eb706be0d32c7779ee005983c38355014ffba6e5bea24723d4650a1")
s = change(s, "int wet_module_init(", '''#include "drm-link.h"
#include <systemd/sd-login.h>
static int trusted_target(struct weston_compositor *c)
{
    const struct paired_api *api = weston_plugin_api_get(c, PAIRED_OUTPUT, sizeof(*api));
    if (getuid() != 1000 || !api || !api->link ||
        api->link->fd[0] < 0 || api->link->fd[1] < 0 || getenv("DISPLAY"))
        return 0;
    struct stat st;
    if (stat("/dev/dri/card0", &st) != 0)
        return !access("/kit/offscreen.so", F_OK) && access("/dev/input", F_OK) &&
               access("/run/dbus/system_bus_socket", F_OK);
    if (!S_ISCHR(st.st_mode) || major(st.st_rdev) != 226 || minor(st.st_rdev) != 0 ||
        !getenv("XDG_SEAT") || strcmp(getenv("XDG_SEAT"), "seat0") ||
        !getenv("XDG_SESSION_ID") || !getenv("XDG_SEAT_PATH"))
        return 0;
    char *session = NULL;
    int ok = sd_pid_get_session(getpid(), &session) >= 0 && session &&
             !strcmp(session, getenv("XDG_SESSION_ID")) &&
             sd_session_is_active(session) > 0 && sd_session_is_remote(session) == 0;
    free(session);
    if (ok)
        weston_log("L540 active login Xwayland bridge verified\\n");
    return ok;
}
int wet_module_init(''')
s = change(s, '!getuid() || !access("/dev/dri/card0", F_OK)', '!trusted_target(c)')
write("login-node.c", s)

# Native timing may be available even when drmModeModeInfo.vrefresh is 0.
# Match the refresh computed from the kernel's actual mode. output.c then
# requires the full DP-1 timing, including sync intervals and polarity.
s = verified(drm/"modes.c", "203efad55415d6f23a509abbf123e18d94b376af4efb1a929ba1d8099278c0fb")
s = change(s, "refresh == drm_mode->mode_info.vrefresh",
           "(refresh == 90 && drm_mode->base.refresh == 90000)")
(drm/"modes.c").write_text(s)

# No root launcher or fallback to opening the physical seat directly.
s = (lib/"launcher-util.c").read_text()
s = change(s, "\t&launcher_weston_launch_iface,\n\t&launcher_direct_iface,",
           "#ifdef L540_VM\n\t&launcher_direct_iface,\n#endif")
(lib/"launcher-util.c").write_text(s)

# Do not use another display belonging to the same UID if PID lookup fails.
s = verified(lib/"launcher-logind.c", "b1b1fd94a1f5885c94985700d5e419f40d2e504aa92ebb85732aac2d5c2bef97")
s = remove(s, "\tr = sd_pid_get_session(getpid(), session);", "\n}\n\nstatic int\nlauncher_logind_connect",
           """    const char *expected = getenv("XDG_SESSION_ID");
    r = sd_pid_get_session(getpid(), session);
    if (r < 0)
        return r;
    if (!expected || strcmp(expected, *session)) {
        free(*session);
        *session = NULL;
        return -EPERM;
    }
    return 0;""")
(lib/"launcher-logind.c").write_text(s)

# The original shell reopens windows on client disconnect or input. This
# separate login shell accepts unlock exclusively from the login1 session.
s = verified(source/"desktop-shell/shell.c", "5349f8fe4deb0e44ed75d4eeef8869eef452596b409a92e5ad003d6e537c9ff0")
s = change(s, "if (pid == getpid())", "if (pid <= 1 || pid == getpid())")
s = change(s, "static void\nshell_destroy(struct wl_listener",
           '#include "xfce-focus.c"\n#include "lock.h"\n\nstatic void\nshell_destroy(struct wl_listener')
anchor = "\t/* Force state to unlocked so we don't try to fade */"
s = change(s, anchor, "\tseat_guard_fini();\n\tstudio_focus_fini();\n" + anchor)
anchor = "\tclock_gettime(CLOCK_MONOTONIC, &shell->startup_time);"
s = change(s, anchor, "\tif (studio_focus_init(shell) || seat_guard_init(shell))\n\t\treturn -1;\n" + anchor)
s = change(s, "\tif (shell->locked)\n\t\tresume_desktop(shell);",
           "\t/* Only authenticated logind Unlock may resume. */", 2)
s = remove(s, "static void\nunlock(struct desktop_shell *shell)",
           "static void\nshell_fade_done_for_output",
           "static void\nunlock(struct desktop_shell *shell)\n{\n\tif (!shell->locked)\n\t\tshell_fade(shell, FADE_IN);\n}\n\n")
s = change(s, "\t\t\tshell->locked = false;\n\t\t\tweston_surface_destroy", "\t\t\tweston_surface_destroy")
s = change(s, "\tweston_compositor_sleep(shell->compositor);\n\n\t/* Remove the keyboard focus",
           "\tweston_compositor_damage_all(shell->compositor);\n\n\t/* Remove the keyboard focus")
(source/"desktop-shell/shell.c").write_text(s)

# Offline GPU check. The private software timer does not simulate KMS events.
s = verified(lib/"backend-headless/headless.c","9d4f9f0f6090cb7ee1e48ef988e416e6c452c4215d29d5c6efb6f77a2b52ccab")
s = change(s,"static int\nheadless_output_repaint", '#include "offscreen.h"\nstatic int\nheadless_output_repaint')
s = change(s,"\tec->renderer->repaint_output(&output->base, damage);",
           """    test_sink.slot = test_sink.rendered & 1;
    ec->renderer->repaint_output(&output->base, damage);
    if (test_sink.rendered != test_sink.submitted + 1)
        _exit(92);
    ++test_sink.submitted;
    test_read();""")
s = change(s, "b->glri->output_destroy(&output->base);","b->glri->output_destroy(&output->base);\n\ttest_stop();")
s = change(s, ".width = output->base.current_mode->width,\n\t\t.height = output->base.current_mode->height,",
           ".width = 16,\n\t\t.height = 16,")
s = change(s, "if (b->glri->output_pbuffer_create(&output->base, &options) < 0)",
           "if (test_start(compositor) || b->glri->output_pbuffer_create(&output->base, &options) < 0)")
s = change(s, "output->mode.refresh = 60000;", "output->mode.refresh = 90000;")
s = change(s, "wl_event_source_timer_update(output->finish_frame_timer, 16);",
           "wl_event_source_timer_update(output->finish_frame_timer, 11);")
write("test-screen.c", s)
