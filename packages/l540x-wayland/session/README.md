# L540x 独立 Wayland 登录会话

适用于已完成私有驱动环境配置的华为擎云 L540x-A101。目标平台为 Debian 12 ARM64、原厂 5.10.97 内核和 Maleoon 910 B250。版本 1.0.3 只面向已有实验环境的机器。**空白系统请勿直接安装。** 当前版本仍在测试内屏输出。

## 安装前

- 只支持原厂 hisi-dpu-drm、内屏 DP-1 和本地登录用户 UID 1000。账户主目录需在 /home 下，由系统账户数据库给出。脚本会核对 UID、主目录、活动的 logind 会话和面板，拒绝从 SSH 或已有图形会话接管显示。
- 需要预先配好的 `~/.local/opt/l540x-vulkan/`。其中包含适配版本的 wayland-lab、dma-lab、Weston 10.0.1、预编译 Firefox ESR、图形及应用运行环境。单独安装这个包无法创建该目录。没有捆绑华为的驱动、固件或浏览器程序。
- 包安装独立的 LightDM 入口、显示和渲染模块、桌面启动工具及 Firefox 专用运行库。登录选择器片段针对该机现有的高分屏主题。不会替换内核、系统 glibc、Xorg 或 Xfce，也不会主动重启显示管理器。请在原 Xfce 中更新，避免混用新旧程序。

## 使用

1. 以配套账户运行 `l540x-wayland --check`。可用 `l540x-wayland --offscreen` 验证隔离图形环境。两条命令都不接管物理内屏。未通过检查请继续用原来的 Xfce。
2. 断开 HDMI，回到原 Xfce，保存并正常注销。在 LightDM 会话菜单选 **L540x Wayland（硬件加速）** 登录。进入后先确认输入和屏幕正常。首次测试锁屏时请留在设备旁边。
3. 通过顶栏的注销按钮退出，再选 **Xfce 会话** 可返回原桌面。登录界面可能会记住上次选择。若启动失败，请直接选回 Xfce。仅在合成器仍响应而面板失效时使用 Ctrl+Alt+Backspace 紧急退出，未保存内容会丢失。
4. 使用 `l540x-wayland --status` 读取最后一次实机登录的显示诊断。日志位于 `~/.local/state/l540x-wayland/login/`。离屏结果在相邻的 test 目录中分开保存。

## 数据与显示范围

Firefox 使用临时配置，关闭后不保留登录状态、历史和插件。使用会话的 Documents 和 Downloads 保存文件，位置为 `~/.local/opt/l540x-vulkan/wayland-lab/desktop/workspace/`。仅 Firefox 允许联网。原有的个人主目录、桌面音频和系统应用没有自动接入。

合成器使用 logind、libinput 和 KMS。面板和文件管理器运行在会话内部的 Xwayland，Firefox、Qt 和 GTK 工具走 Wayland。两个 DRM 对象通过 PRIME 交给 EGL，以 4320×720 的视图写入 2160×1440 的最终显示缓冲区，提交前等待 GPU 完成。物理输出路径没有 CPU 整屏回读。窗口仍要合成，不能据此断言每个应用都能直接扫描输出或驱动内部没有复制。

目标时序为 317376 kHz、2320×1520，总计 90 Hz。`scan_hz` 按 CRTC 时钟计数，`sampled_completions_per_s` 是采样期间的实际翻页完成速率。桌面静止时后者会下降。离屏结果、虚拟机时序、浏览器帧数都不能证明内屏达到 90 Hz。未验证浏览器视频硬解。

## 回退与维护

在原 Xfce 中执行 `sudo apt purge l540x-wayland-session` 可以移除会话包。已有用户目录保留。恢复原桌面无需卸载。更新以新版本单独发布，重新登录生效。Firefox 使用单独维护的 [glibc 运行环境](firefox.md)，系统 glibc 的更新不覆盖它。

参见[源码与构建说明](https://github.com/sgzhan/apt-repo/tree/main/packages/l540x-wayland)和[对应版本的上游源码](https://sgzhan.github.io/apt-repo/sources/l540x-wayland/1.0.3/)。
