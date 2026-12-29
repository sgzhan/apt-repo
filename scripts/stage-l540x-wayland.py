#!/usr/bin/python3
"""Stage a tested, versioned ARM64 binary and its matching source download."""
from pathlib import Path
import hashlib
import html
import os
import re
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1] / "packages" / "l540x-wayland"
name = "l540x-wayland-session"


def check(condition, why):
    if not condition:
        raise SystemExit("L540x: " + why)


def digest(f):
    return hashlib.sha256(f.read_bytes()).hexdigest()


def get_source(dest, row, cache):
    checksum, length, archive_id, filename, url = row.split()
    check(re.fullmatch("[a-zA-Z0-9_+.-]+", filename) and filename.startswith(
        ("glibc_", "wayland-protocols_", "weston_")), "bad source filename")
    check(re.fullmatch("[a-f0-9]{64}", checksum) and re.fullmatch("[a-f0-9]{40}", archive_id),
          "bad source identity")
    check(url.startswith(("https://deb.debian.org/debian/pool/main/",
                          "https://deb.debian.org/debian-security/pool/updates/main/")),
          "bad Debian mirror")
    length = int(length)
    check(0 < length < 32 * 1024**2, "unexpected source size")
    f = dest / filename
    check(not f.exists(), "duplicate source")
    if cache:
        shutil.copyfile(cache / filename, f)
    else:
        # The snapshot identifier is a lookup path. Integrity always uses SHA-256.
        for link in (url, "https://snapshot.debian.org/file/" + archive_id):
            result = subprocess.run(["curl", "-q", "--fail", "--show-error", "--silent",
                                     "--proto", "=https", "--retry", "2", "--connect-timeout",
                                     "10", "--max-time", "90", "--max-filesize", str(length),
                                     "--output", str(f), link], check=False)
            if result.returncode == 0:
                break
        else:
            raise SystemExit("Cannot retrieve " + filename)
    check(f.stat().st_size == length and digest(f) == checksum, "wrong source " + filename)
    f.chmod(0o644)


def stage(site, component="main", cache=None):
    lock = Path(__file__).with_name("l540x-wayland.sha256")
    line = lock.read_text().strip()
    found = re.fullmatch(r"([a-f0-9]{64})  pool/(l540x-wayland-session_([0-9]+\.[0-9]+\.[0-9]+)_arm64\.deb)", line)
    check(found, "invalid release lock")
    checksum, filename, version = found.groups()
    local = root / "pool" / filename
    check(local.is_file() and local.resolve() == local and digest(local) == checksum, "wrong package")
    check(re.fullmatch("[A-Za-z0-9_-]+", component), "bad component name")
    pool = site / "pool" / component
    check(pool.is_dir() and not list(pool.glob(name + "_*.deb")), "missing pool or duplicate package")
    subprocess.run([sys.executable, "-IB", root / "session/inspect-deb.py", local], check=True)
    # Only inspect data. Do not execute the package or any of its binaries on a runner.
    src = site / "sources/l540x-wayland" / version
    src.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="l540x-src-") as tmp:
        tree = Path(tmp) / (name + "-" + version)
        tree.mkdir()
        shutil.copyfile(lock, tree / "release.sha256")
        for p in ("README.md", "upstream.lock", "inputs.sha256"):
            shutil.copyfile(root / p, tree / p)
        inputs = (tree / "inputs.sha256").read_text().splitlines()
        check(len(inputs) >= 35, "incomplete application source manifest")
        for row in inputs:
            sha, rel = row.split()
            check(re.fullmatch(r"(session|desktop|panel/paired|wsi)/[a-zA-Z0-9._+-]+", rel),
                  "unexpected source path")
            original = root / rel
            check(original.resolve() == original and original.is_file() and digest(original) == sha,
                  "changed source " + rel)
            target = tree / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(original, target)
            if rel in {"session/build", "session/launch", "session/runtime", "session/inspect-deb.py",
                       "session/package", "session/status", "session/l540x-wayland",
                       "session/test-apt", "session/test-sustained"}:
                target.chmod(0o755)
        upstream = tree / "upstream"
        upstream.mkdir()
        rows = (tree / "upstream.lock").read_text().splitlines()
        check(len(rows) == 10, "incomplete upstream manifest")
        for row in rows:
            get_source(upstream, row, cache)
        # Deterministic content, with no local user IDs, tree paths or file timestamps.
        archive = src / (name + "_" + version + "_sources.tar")
        subprocess.run(["tar", "--sort=name", "--owner=0", "--group=0", "--numeric-owner",
                        "--mode=u+rwX,go+rX,go-w", "--mtime=@0", "--format=gnu",
                        "-cf", archive, "-C", tmp, tree.name], check=True)
    new = pool / filename
    shutil.copyfile(local, new)
    check(digest(new) == checksum, "copy mismatch")
    (src / "SHA256SUMS").write_text(digest(archive) + "  " + archive.name + "\n" +
                                    checksum + "  " + filename + "\n")
    (src / "index.html").write_text(
        '<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>L540x Wayland ' + version +
        '</title><h1>L540x Wayland ' + version + '</h1><p>仅适用于已部署配套环境的 Debian 12 ARM64 设备。</p>'
        '<p><a href="' + html.escape(archive.name) + '">下载会话与上游源码</a> · '
        '<a href="SHA256SUMS">SHA256SUMS</a> · <a href="../../../pool/' + component + '/' +
        html.escape(filename) + '">ARM64 安装包</a></p></html>\n')
    for f in (new, archive, src / "SHA256SUMS", src / "index.html"):
        f.chmod(0o644)
    print("L540x staged:", filename, checksum, "source:", digest(archive))


if __name__ == "__main__":
    check(len(sys.argv) == 3, "expected site directory and component")
    os.umask(0o022)
    cache = os.environ.get("L540X_SOURCE_CACHE")
    stage(Path(sys.argv[1]).resolve(strict=True), sys.argv[2], Path(cache) if cache else None)
