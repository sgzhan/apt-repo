#!/usr/bin/env python3
"""Configure only the temporary Xfce panel inside the separate Xwayland."""
import os
from pathlib import Path
from xml.etree import ElementTree as ET


def launchers(video):
    apps = [
        ("文件管理器", "org.xfce.thunar", "/usr/bin/thunar /work/Documents"),
        ("Firefox · Wayland", "/kit/firefox.png", "/kit/Firefox"),
        ("文本编辑器 · Wayland", "/kit/icons/TextEditor.png", "/kit/TextEditor"),
        ("终端 · Wayland", "/kit/icons/Console.png", "/kit/Console"),
        ("计算器 · Wayland", "/kit/icons/Calculator.png", "/kit/Calculator"),
        ("Qt Quick · Wayland", "/kit/usr/share/weston/icon_window.png", "/kit/QtQuick"),
        ("GTK 4 · Wayland", "/kit/usr/share/weston/icon_flower.png", "/kit/GTK4"),
    ]
    if video:
        apps.append(("本地视频 · MP4", "/kit/movie.png", "/kit/LocalVideo"))
    apps.extend([
        ("Vulkan · X11", "/kit/cube.png", "/vk/usr/bin/vkcube --width 520 --height 390"),
        ("OpenGL · X11", "/kit/gears.png", "/kit/glxgears -geometry 520x390"),
    ])
    apps.append(("返回原桌面", "system-log-out", "/usr/bin/python3 -IB /kit/xfce-exit.py"))
    return apps


def configure(base, video):
    path = base / "xfconf/xfce-perchannel-xml/xfce4-panel.xml"
    conf = ET.parse(path)
    ids = conf.find("./property[@name='panels']/property/property[@name='plugin-ids']")
    plugins = conf.find("./property[@name='plugins']")
    if [v.get("value") for v in ids] != ["1", "2", "3", "4"]:
        raise RuntimeError("unexpected panel")
    for pos, (title, icon, command) in enumerate(launchers(video), 1):
        index = str(pos + 9)
        directory = base / "panel" / ("launcher-" + index)
        directory.mkdir(mode=0o700, parents=True)
        entry = directory / ("studio-" + index + ".desktop")
        with entry.open("x", encoding="utf-8") as f:
            f.write("[Desktop Entry]\nVersion=1.0\nType=Application\nTerminal=false\n"
                    f"Name={title}\nIcon={icon}\nExec={command}\nStartupNotify=false\n")
        location = len(ids) if command.endswith("xfce-exit.py") else pos
        ids.insert(location, ET.Element("value", type="int", value=index))
        plugin = ET.SubElement(plugins, "property", name="plugin-"+index, type="string", value="launcher")
        items = ET.SubElement(plugin, "property", name="items", type="array")
        ET.SubElement(items, "value", type="string", value=entry.name)
    conf.write(path, encoding="UTF-8", xml_declaration=True)


if __name__ == "__main__":
    if not (os.getuid() == 1000 and Path.home() == Path.cwd() == Path("/work")
            and os.getenv("DISPLAY") == ":71" and os.getenv("XDG_CONFIG_HOME") == "/work/config"
            and Path("/work/runtime/launch").is_fifo() and Path("/work/runtime/lab").is_socket()
            and not Path("/tmp/.X11-unix/X0").exists() and not Path("/run/user").exists()):
        raise SystemExit("private Xfce only")
    configure(Path("/work/config/xfce4"), Path("/kit/LocalVideo").is_file())
