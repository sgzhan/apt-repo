#!/usr/bin/python3
"""Use installed liblightdm's own resolver, without talking to a seat."""
import ctypes as c
from pathlib import Path
import configparser
import os

if os.geteuid() != 1000:
    raise SystemExit("Run as the enrolled user")
lib = c.CDLL("liblightdm-gobject-1.so.0")


class Item(c.Structure):
    pass


Item._fields_ = [("value", c.c_void_p), ("next", c.POINTER(Item)), ("prev", c.POINTER(Item))]
lib.lightdm_get_sessions.restype = c.POINTER(Item)
node = lib.lightdm_get_sessions()
found = {}
while node:
    fields = []
    for attr in ("key", "session_type", "name"):
        get = getattr(lib, "lightdm_session_get_" + attr)
        get.restype = c.c_char_p
        get.argtypes = [c.c_void_p]
        fields.append((get(node.contents.value) or b"").decode())
    key, kind, title = fields
    if key in ("xfce", "lightdm-xsession", "l540x-wayland"):
        print(key, kind, title)
        if key in found:
            raise SystemExit("Duplicate session")
        found[key] = kind
    node = node.contents.next
if found != dict(xfce="x", **{"lightdm-xsession": "x", "l540x-wayland": "wayland"}):
    raise SystemExit("Session list mismatch")

conf = configparser.ConfigParser(interpolation=None, strict=False)
for root in ("/usr/share", "/etc/xdg", "/etc"):
    directory = Path(root) / "lightdm"
    conf.read(sorted((directory / "lightdm-gtk-greeter.conf.d").glob("*.conf")))
    conf.read(directory / "lightdm-gtk-greeter.conf")
choices = conf.get("greeter", "indicators").split(";")
if choices != ["~spacer", "~clock", "~spacer", "~session", "~power"]:
    raise SystemExit("Unexpected greeter indicator layout")
print("GTK greeter configuration lists exactly one session selector")
