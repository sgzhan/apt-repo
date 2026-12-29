#!/usr/bin/python3
"""A physical seat is available only to the owner of this fresh PAM login."""
from pathlib import Path
import os
import pwd
import re
import subprocess
import time


def require(condition, reason):
    if not condition:
        raise SystemExit("L540x session refused: " + reason)


def props(cmd, obj, fields):
    result = subprocess.check_output(
        ["loginctl", "--no-pager", cmd, obj, *["--property=" + f for f in fields]],
        text=True, timeout=3)
    return dict(line.split("=", 1) for line in result.splitlines() if "=" in line)


def check():
    e = os.environ
    session = e.get("XDG_SESSION_ID", "")
    vt = e.get("XDG_VTNR", "")
    require(os.geteuid() == os.getuid() == 1000 and e.get("HOME") == pwd.getpwuid(1000).pw_dir, "account")
    require(e.get("XDG_SESSION_TYPE") == "wayland" and e.get("XDG_SEAT") == "seat0"
            and re.fullmatch(r"/org/freedesktop/DisplayManager/Seat[0-9]+", e.get("XDG_SEAT_PATH", ""))
            and re.fullmatch(r"[1-9][0-9]?", vt) and re.fullmatch(r"[a-z]?[0-9]+", session)
            and not any(e.get(k) for k in ("SSH_CONNECTION", "SSH_TTY", "DISPLAY", "WAYLAND_DISPLAY")),
            "requires a local Wayland login")
    runtime = Path("/run/user/1000")
    require(e.get("XDG_RUNTIME_DIR") == str(runtime) and runtime.is_dir() and not runtime.is_symlink()
            and runtime.stat().st_uid == 1000 and runtime.stat().st_mode & 0o777 == 0o700, "runtime")
    required = dict(Id=session, Seat="seat0", User="1000", Class="user", Remote="no", Service="lightdm",
                    Type="wayland", VTNr=vt)
    for _ in range(40):
        state = props("show-session", "self", [*required, "Active"])
        require(all(state.get(k) == v for k, v in required.items()), "PAM session identity")
        if state.get("Active") == "yes" and props("show-seat", "seat0", ["ActiveSession"]).get("ActiveSession") == session:
            break
        time.sleep(.2)
    else:
        raise SystemExit("Local seat unavailable")
    require(Path("/sys/class/dmi/id/product_name").read_text().strip() == "HUAWEI QingYun L540x-A101",
            "model")
    drm = Path("/sys/class/drm")
    require((drm / "card0/device/driver").resolve(strict=True).name == "hisi-dpu-drm", "display driver")
    require((drm / "card0-DP-1/status").read_text().strip() == "connected", "panel")
    for node in drm.glob("card0-*/status"):
        if node.parent.name != "card0-DP-1":
            require(node.read_text().strip() == "disconnected", "unplug external monitor before login")


if __name__ == "__main__":
    check()
