#!/usr/bin/env python3
"""One prebuilt Firefox, a disposable profile and no connection to the user's session."""
import http.server
import json
import threading
import os
from pathlib import Path
import runpy
import signal
import socket
import subprocess as sp
import sys
import time

mode, kind = sys.argv[1:]
ff = runpy.run_path("/kit/firefox-media.py")
need = ff["need"]
need(mode in ("firefox", "info") and kind in ("window", "verify", "desktop", "web", "loop"), "unsupported request")
need(os.getuid() == 1000 and Path.cwd() == Path("/work") and "DISPLAY" not in os.environ
     and "XAUTHORITY" not in os.environ and not Path("/dev/dri/card0").exists(), "client isolation")
need(not any("DISABLE" in key and "SANDBOX" in key for key in os.environ), "sandbox flags")
for family in (socket.AF_INET, socket.AF_INET6):
    if kind in ("web", "loop"):
        with socket.socket(family, socket.SOCK_STREAM):
            continue
    try:
        socket.socket(family, socket.SOCK_STREAM).close()
    except PermissionError:
        continue
    raise RuntimeError("network available")
outer = ff["status"](Path("/proc/self/status"))
need(outer["NoNewPrivs"] == 1 and outer["Seccomp"] == 2, "outer filter")
online_test = Path("/kit/site.py").is_file()
if mode == "info" or online_test:
    need((mode == "info" and kind == "verify") or
         (online_test and mode == "firefox" and kind == "web"), "diagnostics outside private display")
    sp.run(["gdbus", "call", "--session", "--dest", "org.a11y.Bus", "--object-path",
            "/org/a11y/bus", "--method", "org.a11y.Bus.GetAddress"], stdout=sp.DEVNULL, check=True)

env = dict(os.environ, MOZ_ENABLE_WAYLAND="1", LAB_FIREFOX="1", MOZ_CRASHREPORTER_DISABLE="1",
           LD_PRELOAD="libffi.so.8",
           LD_LIBRARY_PATH="/kit/out/chgbm:/kit/out/ffgles:/kit/out/client:"
                           + os.environ["V"] + ":" + os.environ["D"] + ":/kit/browser/usr/lib/aarch64-linux-gnu")
if kind in ("verify", "loop"):
    env["MOZ_LOG"] = "Dmabuf:4"
# Keep GTK shadow extents out of the intermediate F11 surface. Weston 10 can
# otherwise retain a 26-pixel offset when the final buffer loses its margins.
# This configuration lives only inside this browser's temporary home.
style = Path("/work/.config/gtk-3.0")
style.mkdir(mode=0o700, parents=True, exist_ok=True)
(style/"gtk.css").write_text("decoration, decoration:backdrop { box-shadow: none; margin: 0; "
                             "padding: 0; border-width: 0; }\n")
Path("ff").mkdir(mode=0o700)
prefs = ff["PREFS"]
if kind in ("web", "loop"):
    # Normal Firefox network preferences. No test proxy, no changes to
    # process isolation. This profile and all its settings live in tmpfs.
    prefs = "\n".join(line for line in prefs.splitlines()
                      if not line.startswith(('user_pref("network.proxy.', 'user_pref("network.trr.'))) + "\n"
if kind in ("desktop", "web", "loop"):
    prefs += 'user_pref("browser.download.folderList",2);\nuser_pref("browser.download.dir","/work/Downloads");\n'
    prefs += 'user_pref("layout.frame_rate",90);\n'
# B250 can leave the lower tiles from the previous tab on a partial present.
# Request complete WebRender presents, retaining GPU composition.
prefs += 'user_pref("gfx.webrender.max-partial-present-rects",0);\n'
prefs += 'user_pref("gfx.webrender.allow-partial-present-buffer-age",false);\n'
if Path("/kit/ime.py").is_file():
    prefs += 'user_pref("intl.locale.requested","zh-CN");\n'
Path("ff/user.js").write_text(prefs)
url = "about:support" if mode == "info" else "file:///kit/scene.html"
if kind == "web":
    url = "https://www.debian.org/" if online_test else url + "?web"
if kind == "loop":
    need(len(Path("/proc/net/route").read_text().splitlines()) == 1, "test route")
    page = Path("/kit/scene.html").read_bytes()

    class TestPage(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            if self.path != "/startup":
                self.send_error(404)
                return
            print("Local browser request", flush=True)
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(page)))
            self.end_headers()
            self.wfile.write(page)

    listener = http.server.ThreadingHTTPServer(("127.0.0.1", 0), TestPage)
    threading.Thread(target=listener.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{listener.server_port}/startup"
cmd = ["/kit/browser/usr/lib/firefox-esr/firefox-esr", "-no-remote", "-profile", "/work/ff",
       "--width", "1050", "--height", "790", url]
p = sp.Popen(cmd, env=env, stdin=sp.DEVNULL, stdout=sys.stderr)
signal.signal(signal.SIGTERM, lambda *_: p.terminate())
try:
    if online_test:
        for i in range(28):
            need(p.poll() is None, f"Firefox exited during HTTPS check, status {p.returncode}")
            time.sleep(.65)
            page = sp.check_output(["python3", "-I", "/kit/site.py"], text=True, timeout=6)
            if page.strip() == "HTTPS Debian document ready":
                print(page.strip(), flush=True)
                break
        else:
            raise TimeoutError("HTTPS page not verified")
        for i in range(3):
            time.sleep(.45)
            rows = [g for proc in ff["threads"](p.pid) if proc["role"] == "web" for g in proc["groups"]]
            need(rows and all(g["nnp"] == 1 and g["mode"] == 2 and g["filters"] > outer["Seccomp_filters"]
                             and g["count"] > 0 for g in rows), "web process filters")
        print("HTTPS process checks passed", flush=True)
    if mode == "info" or online_test:
        time.sleep(3)
        for i in range(6):
            need(p.poll() is None, f"Firefox exited before graphics report, status {p.returncode}")
            check = ["/kit/site.py", "--zh"] if online_test and Path("/kit/ime.py").exists() else ["/kit/access.py"]
            result = sp.check_output(["python3", "-I", *check], text=True, timeout=10)
            if "WebGL 2 Driver Renderer" in result:
                print(result.strip(), flush=True)
                break
            time.sleep(.65)
        else:
            raise TimeoutError("Firefox graphics")
    elif kind in ("verify", "loop"):
        while p.poll() is None:
            snap = ff["threads"](p.pid)
            threads = set()
            for path in Path("/proc").glob("[0-9]*/task/*/comm"):
                try:
                    s = path.read_text().strip()
                    if s.startswith(("WebRender", "WRWorker", "Renderer", "Compositor", "CanvasRender")):
                        threads.add(s)
                except (FileNotFoundError, ProcessLookupError):
                    pass
            print(json.dumps(dict(outer=outer, processes=snap, threads=sorted(threads))), flush=True)
            time.sleep(.65)
        raise RuntimeError(f"Firefox exited during observation, status {p.returncode}")
    else:
        rc = p.wait()
        sys.exit(128-rc if rc < 0 else rc)
finally:
    if p.poll() is None:
        p.terminate()
        p.wait(5)
