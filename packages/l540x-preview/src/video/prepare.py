#!/usr/bin/env python3
"""Build inputs only. No apt install, system library symlinks or root access."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import urllib.request

BASE = Path(__file__).resolve().parent
TAR = "ffmpeg_5.1.9.orig.tar.xz"
SOURCE_SHA = "d9b593bb2ba93d4b50f74177e0cdcd41747e708596367deed0c30348a71dd176"


def checked(f, expected):
    if f.is_symlink() or not f.is_file():
        raise SystemExit(f"Missing regular file: {f}")
    with f.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != expected:
            raise SystemExit(f"Unexpected contents: {f}")


def drivers():
    for row in (BASE / "uos.sha256").read_text().splitlines():
        checksum, name = row.split()
        checked(BASE / "vendor" / name, checksum)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--download", action="store_true")
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    os.umask(0o077)
    if os.geteuid() == 0 or platform.machine() != "aarch64":
        raise SystemExit("Use an unprivileged aarch64 build account")
    drivers()
    if args.check_only:
        return
    cache = BASE / "cache"
    if cache.is_symlink():
        raise SystemExit("Expected private cache directory")
    cache.mkdir(exist_ok=True)
    inputs = []
    entries = [s.split("\t") for s in (BASE / "media-packages.tsv").read_text().splitlines()]
    missing = [f"{n}:{arch}={v}" for n, v, arch, _, f in entries if not (cache / f).exists()]
    if args.download and missing:
        subprocess.run(["apt-get", "download", *missing], cwd=cache, check=True)
    for _, _, arch, digest, filename in entries:
        if arch not in ("arm64", "all"):
            raise SystemExit("Unexpected architecture")
        checked(cache / filename, digest)
        inputs.append(cache / filename)
    archive = cache / TAR
    if not archive.exists() and args.download:
        url = "https://deb.debian.org/debian/pool/main/f/ffmpeg/" + TAR
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            f = Path(tmp) / TAR
            with urllib.request.urlopen(url, timeout=90) as src, f.open("xb") as dest:
                shutil.copyfileobj(src, dest)
            checked(f, SOURCE_SHA)
            f.rename(archive)
    checked(archive, SOURCE_SHA)
    if (BASE / "tools").exists():
        raise SystemExit("Use a fresh directory. Existing tools preserved.")
    with tempfile.TemporaryDirectory(dir=BASE) as tmp:
        tools = Path(tmp) / "tools"
        for deb in inputs:
            subprocess.run(["dpkg-deb", "-x", deb, tools], check=True)
        tools.rename(BASE / "tools")
    print(f"Verified {len(inputs)} Debian packages and FFmpeg source")


if __name__ == "__main__":
    main()
