#!/usr/bin/python3
"""Static checks for dpkg-deb -R of the private optional VDEC driver."""
import hashlib
from pathlib import Path
import re
import subprocess
import sys


def require(value, label):
    if not value:
        raise ValueError(label)


root = Path(sys.argv[1]).resolve(strict=True)
name = "l540x-vdec-driver"
meta = root / "DEBIAN"
lib = root / "usr/lib/l540x-vdec"
bin_link = root / "usr/bin/l540x-firefox-vp9"
doc = root / "usr/share/doc" / name
objects = {"decoder", "l540-rdd-GL.so", "l540stream_drv_video.so"}
want = {lib / "live" / n for n in ("browser", "firefox", "workers", "runtime-inner",
                                   "jump.html", "status.py", "timing.py")}
want.update(lib / "out/live" / n for n in objects)
want.add(lib / "uos.sha256")
files = want | {meta/"control", meta/"md5sums", bin_link, lib/"files.sha256",
                doc/"README.md", doc/"copyright"}
dirs = set()
for path in files:
    dirs.update(path.parents)
for path in root.rglob("*"):
    if path.is_symlink():
        require(path == bin_link and str(path.readlink()) == "../lib/l540x-vdec/live/firefox",
                "unexpected link")
    elif path.is_dir():
        require(path in dirs, path)
        continue
    else:
        require(path.is_file() and path.stat().st_nlink == 1 and not path.stat().st_mode & 0o6022, path)
        data = path.read_bytes()
        require(not any(p in data for p in (b"/home/", b"/root/", b"BEGIN PRIVATE KEY")),
                "unexpected private path or key")
        if path.name in objects:
            require(data.startswith(b"\x7fELF\x02\x01") and data[18:20] == b"\xb7\x00", path)
            so = subprocess.check_output(["readelf", "-d", path])
            require(not any(x in so for x in (b"RPATH", b"RUNPATH", b"libxul", b"libQt")), path)
        else:
            require(not data.startswith(b"\x7fELF"), path)
            if path.suffix == ".py":
                compile(data, str(path), "exec")
            if path.name in ("browser", "firefox", "workers", "runtime-inner"):
                subprocess.run(["bash", "-n", path], check=True)
    require(path in files, path)
    files.remove(path)
require(not files, "missing package files")
control = (meta/"control").read_text().splitlines()
require("Package: "+name in control and "Architecture: arm64" in control, "control")
new_worker = "Version: 0.2.0-6" in control
if new_worker or "Version: 0.2.0-5" in control:
    launcher = (lib/"live/firefox").read_text()
    browser = (lib/"live/browser").read_text()
    require("video_clock=timer60" in launcher and "--native-vsync" in launcher
            and "video_clock=native" in launcher and 'case ${video_clock:-timer60}' in browser,
            "private Firefox timing policy and fallback")
    for pref in ('pref("widget.wayland.vsync.enabled",false);', 'pref("layout.frame_rate",60);',
                 'pref("media.video-queue.hw-accel-size",%d);' % (4 if new_worker else 6),
                 'pref("gfx.webrender.max-partial-present-rects",0);',
                 'pref("gfx.webrender.allow-partial-present-buffer-age",false);'):
        require(browser.count(pref)==1, pref)
    require(browser.count('pref("media.video-queue.hw-accel-size",')==1, "ambiguous queue policy")
if new_worker:
    require(launcher.count('pref("media.video-queue.hw-accel-size",4);')==1, "wrong queue self-test")
    require(b"PRESSURE epoch=" in (lib/"out/live/decoder").read_bytes(), "missing output guard")
for line in (lib/"files.sha256").read_text().splitlines():
    digest, rel = line.split()
    file = lib / rel
    require(file in want and hashlib.sha256(file.read_bytes()).hexdigest() == digest, rel)
    want.remove(file)
require(not want, "incomplete manifest")
for line in (lib/"uos.sha256").read_text().splitlines():
    require(re.fullmatch(r"[0-9a-f]{64}  [A-Za-z0-9_.]+\.so", line), "vendor file list")
subprocess.run(["md5sum", "--quiet", "-c", "DEBIAN/md5sums"], cwd=root, check=True)
print(name, "verified payload, objects and launcher")
