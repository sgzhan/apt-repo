#!/usr/bin/python3
"""Reuse the isolated applications, never the X11 output backend or host X session."""
import hashlib
import os
from pathlib import Path
import sys

here = Path(__file__).resolve().parent
os.chdir(here)
os.umask(0o077)
kit = Path(os.environ.get("L540X_KIT", here.parent)).resolve()
desktop = kit / "desktop"
pins = {
    "run": "85d752c7c87cf6854e5ee9cce08d7021e111cebda111bfdc8517fbcb8a9619cb",
    "xfce-session.sh": "013e0505da62337a9e498425d12a3ead282c54649bdfc7fd84cf943fb5396c36",
    "browser.py": "89b67a405072731331038afe0987543dabbe6904ae7105a066dff9cf9bf03c44",
    "xfce-panel.py": "7f957baca55c8f00a3a65cc42609da923ffd3c19a5603a30696432edd100c3c8",
    "xfce-exit.py": "a384405e5520e6b6e30dd5e49a257f4fdaf417c5cd4891d47d86bfb66af46e01",
}


def source(name):
    buf = (desktop / name).read_bytes()
    if hashlib.sha256(buf).hexdigest() != pins[name]:
        raise RuntimeError("Incompatible desktop kit: " + name)
    return buf.decode()


def edit(s, before, after):
    if s.count(before) != 1:
        raise RuntimeError(before)
    return s.replace(before, after)


def emit(name, s):
    file = here / "bin" / name
    if sys.argv[1:] == ["--check"]:
        if file.is_symlink() or file.read_bytes() != s.encode():
            raise RuntimeError("Generated file differs: " + name)
    elif not sys.argv[1:]:
        if os.geteuid() == 0:
            raise RuntimeError("Generate as a non-root user")
        file.write_bytes(s.encode())
    else:
        raise SystemExit(2)


r = source("run")
base = r[r.index("base=(bwrap "):r.index("width=1920 height=1280")]
emit("base.sh", base)
client = r[r.index("client=(--perms 0700"):r.index("\nexercise=$1")]
xf = source("xfce-session.sh")
client += "\n" + xf[xf.index("start_xfce()"):xf.index("# Check only metadata")].rstrip() + "\n"
for file in ("xfce-exit.py", "xfce-panel.py", "browser.py"):
    client = edit(client, '"$S/' + file + '"', '"$L/bin/' + file + '"')
# A matched loader, libc and companion DSOs in this client only. No changes
# to system libraries or their search order for the compositor or Xwayland.
client = edit(client, "        firefox|info)\n", """        firefox|info)
            local dso rt=$L/rt/usr/lib/aarch64-linux-gnu
            for dso in ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1 \\
                libanl.so.1 libutil.so.1 libresolv.so.2 libnss_{compat,dns,files,hesiod}.so.2 \\
                libnsl.so.1 libBrokenLocale.so.1 gconv;do
                [[ ! -L $rt/$dso && -e $rt/$dso ]]
                extra+=(--ro-bind "$rt/$dso" "/usr/lib/aarch64-linux-gnu/$dso")
            done
""")
emit("clients.sh", client)
emit("xfce-panel.py", edit(source("xfce-panel.py"), "返回原桌面", "注销 Wayland"))
msg = edit(source("xfce-exit.py"), "关闭独立桌面并返回原桌面？", "注销 Wayland 并返回登录界面？")
emit("xfce-exit.py", msg.replace("退出独立桌面", "注销 Wayland").replace("关闭独立桌面", "注销"))
browser = source("browser.py")
browser = edit(browser, "ff = runpy.run_path", '''need_libc = os.confstr("CS_GNU_LIBC_VERSION")
if need_libc != "glibc 2.41":
    raise RuntimeError("Firefox runtime mismatch")
if mode == "info":
    print("Private runtime", need_libc, flush=True)
ff = runpy.run_path''')
emit("browser.py", browser)
