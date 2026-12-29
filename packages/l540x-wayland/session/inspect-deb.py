#!/usr/bin/python3
"""Inspect a release as data. Never run maintainer scripts or load binaries."""
from pathlib import Path
import argparse
import hashlib
import io
import subprocess
import tarfile
import re

base = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("package", type=Path)
parser.add_argument("--runtime", type=Path, help="directory containing verified extracted libc6")
args = parser.parse_args()
file = args.package.resolve(strict=True)
name = "l540x-wayland-session"
version = subprocess.check_output(["dpkg-deb", "-f", file, "Version"], text=True).strip()
if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(\+git[0-9]+)?", version) or file.name != f"{name}_{version}_arm64.deb":
    raise SystemExit("Unexpected release filename")
conf = "etc/lightdm/lightdm-gtk-greeter.conf.d/99-z-l540x-wayland.conf"
local = {
    conf: base / Path(conf).name,
    "usr/bin/l540x-wayland": base / "l540x-wayland",
    "usr/share/wayland-sessions/l540x-wayland.desktop": base / "l540x-wayland.desktop",
}
prefix = "usr/lib/l540x-wayland/"
doc = "usr/share/doc/" + name + "/"
for f in "launch status server seat.py test.sh prepare.py build generate.py headers.lock runtime.lock output.c lock.h offscreen.h drm-link.h".split():
    local[prefix + f] = base / f
for f in "README.md firefox.md".split():
    local[doc + f] = base / f
generated = {"bin/" + f for f in ("login-drm.so login-gl.so login-shell.so login-node.so offscreen.so "
              "display.sha256 runtime.sha256 clients.sh base.sh browser.py xfce-panel.py xfce-exit.py").split()}


def unpack(option):
    raw = subprocess.check_output(["dpkg-deb", option, file])
    out = {}
    with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
        for m in tar:
            path = m.name.removeprefix("./")
            if path.startswith("/") or ".." in path.split("/") or m.uid or m.gid or m.mode & 0o7022 or path in out:
                raise ValueError("ownership or path " + path)
            if m.isdir():
                if (m.mode & 0o777) != 0o755:
                    raise ValueError("bad directory " + path)
                continue
            if not m.isfile():
                raise ValueError("not a file " + path)
            out[path] = tar.extractfile(m).read()
    return out


c = unpack("--ctrl-tarfile")
if set(c) != {"control", "md5sums", "conffiles"} or c["conffiles"].strip() != ("/"+conf).encode():
    raise SystemExit("Unexpected dpkg controls")
control = c["control"].decode().splitlines()
for row in ("Package: " + name, "Version: " + version, "Architecture: arm64"):
    if row not in control:
        raise ValueError(row)
if any(x.startswith(("Conflicts:", "Breaks:", "Replaces:", "Provides:", "Pre-Depends:", "Recommends:")) for x in control):
    raise SystemExit("Unexpected package relationship")
data = unpack("--fsys-tarfile")
available = set(local) | {prefix + x for x in generated} | {doc + "copyright", doc + "copyright.glibc", doc + "copyright.wayland-protocols", doc + "copyright.wayland"}
if not available <= data.keys():
    raise ValueError("Missing " + str(available - data.keys()))
for f in local:
    if data[f] != local[f].read_bytes():
        raise ValueError("release input differs: " + f)
for path in data.keys() - available:
    if not path.startswith(prefix + "rt/usr/lib/aarch64-linux-gnu/"):
        raise ValueError("unexpected payload: " + path)
    if args.runtime and data[path] != (args.runtime/path.removeprefix(prefix + "rt/")).read_bytes():
        raise ValueError("runtime input differs: " + path)
covered = set()
for key in ("display", "runtime"):
    for row in data[prefix+"bin/"+key+".sha256"].decode().splitlines():
        digest, rel = row.split("  ", 1)
        if hashlib.sha256(data[prefix + rel]).hexdigest() != digest:
            raise ValueError(rel)
        covered.add(prefix + rel)
if not (data.keys()-available) <= covered:
    raise ValueError("unchecked private libraries")
print("Checked", len(data), "files, 0 maintainer scripts,", hashlib.sha256(file.read_bytes()).hexdigest())
