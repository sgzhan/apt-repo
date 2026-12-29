#!/usr/bin/env python3
"""Ask before closing our temporary desktop. There are no login actions."""
import os
from pathlib import Path
import stat

if not (os.getuid() == 1000 and Path.home() == Path("/work")
        and os.getenv("DISPLAY") in (":71", ":71.0") and os.getenv("GDK_BACKEND") == "x11"
        and Path("/tmp/.X11-unix/X71").is_socket() and not Path("/tmp/.X11-unix/X0").exists()
        and not Path("/run/user").exists() and Path("/work/runtime/launch").is_fifo()):
    raise SystemExit("private Xfce only")

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import Gtk

dialog = Gtk.MessageDialog(message_type=Gtk.MessageType.QUESTION,
                           buttons=Gtk.ButtonsType.NONE, text="关闭独立桌面并返回原桌面？")
dialog.set_title("退出独立桌面")
dialog.format_secondary_text("请先保存文档并等待下载完成。临时浏览器会话和未保存的内容将丢失。")
dialog.set_position(Gtk.WindowPosition.CENTER)
dialog.add_button("取消", Gtk.ResponseType.CANCEL)
dialog.add_button("关闭独立桌面", Gtk.ResponseType.ACCEPT)
dialog.set_default_response(Gtk.ResponseType.CANCEL)
choice = dialog.run()
dialog.destroy()
if choice == Gtk.ResponseType.ACCEPT:
    fd = os.open("/work/runtime/launch", os.O_WRONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        if stat.S_ISFIFO(os.fstat(fd).st_mode):
            os.write(fd, b"z")
    finally:
        os.close(fd)
