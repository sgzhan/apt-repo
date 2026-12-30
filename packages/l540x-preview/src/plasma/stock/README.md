# L540x 的 Debian 原版 KWin 与独立显示驱动

### 0.2.0-4 的窗口合成

继续使用 Debian 预编译的 KWin。只给本登录项的 KWin 增加一个私有配置搜索目录，用作后备默认值。默认关闭窗口背后的模糊与背景对比度效果，保留硬件合成、窗口动画、面板、原有缩放和刷新率。面板、菜单和半透明窗口的背景外观会有变化。用户自行设置的同名选项优先。不会编辑个人 kwinrc、KScreen 或系统配置。若要暂时使用原来的特效默认值，管理员可以在下一次登录前创建空文件 `/run/l540x-stock-effects`。移除自己创建的开关后再登录可恢复轻量默认值。

默认整屏重绘，保留符合条件的全屏直出。先前单独测试的 EGL_BUFFER_PRESERVED 配合经过核实的缓冲年龄，在面板特效开启时有改善，在轻量合成下反而更慢。仅供对照的 `/run/l540x-retain-panel` 开关要求当前 KWin 成功交换并取得跟踪中的 XR24 表面。只有 EGL 确实保留了内容才报告上一帧可用。首帧、未跟踪表面、失败或未完成的获取都要求整屏重绘。关闭 KHR 部分更新提示。`/run/l540x-full-repaint` 优先于保留开关。不应据此宣称桌面合成没有额外显存读写。

高帧率视频推荐配合独立的 0.2.0-5 视频驱动入口。更新显示和会话包前请保存工作并正常注销。可以同时将显示和会话包降到 0.2.0-3。视频驱动可以单独降到 0.2.0-4。

### 0.2.0-3 全屏送显试验

使用 Debian 原版 KWin。只有完全不透明、无遮挡且符合 KWin 直出条件的全屏表面才有机会直接交给显示控制器。新驱动只转换 2160×1440、行跨度 8704、单平面线性 AR24 缓冲，检查重新导出的显存对象及布局。软件鼠标、弹窗、桌面特效或不符合要求的缓冲可使 KWin 继续合成。物理内屏 150% 时逻辑尺寸为 1440×960。无需修改缩放或刷新率。

`l540x-plasma --status` 区分合成后的 XR24 与导入的 AR24。只有至少两个 AR24 样本都匹配活动帧缓冲和当前 GBM 对象且同一模式内完整校验通过，才报告 `direct_client_scanout_observed`。它针对一次会话的显示路径，不识别具体网站或视频，也不代表视频解码器直接输出到内屏。测试时要结合该时段的计数增量和播放器统计。

如需在下一次登录保留普通合成，管理员可先创建空文件 `/run/l540x-compose-only`。移除这一临时文件后下次登录恢复全屏直出尝试。不要在运行中的会话里重启 KWin。

0.2.x 使用 Debian 12 的 kwin-wayland 和 kwin-common，内屏由 KScreen 原有模式选择。驱动不会写 KScreen、修改登录默认值或强制切换分辨率。请用当前登录的实机数据验收。

实机上 Debian 的 /usr/bin/kwin_wayland 带有 cap_sys_resource，直接运行时 AT_SECURE=1 会忽略本会话的驱动路径。0.2.0-2 登录包在校验 Debian 包后，将该文件的原始字节写入私有运行目录，权限为 0500，不复制扩展属性，逐字节比对后作为普通用户启动。注销时临时目录随会话清理。系统文件和权限不变，libkwin 始终来自系统。登录自检会真实执行 --version 并检查驱动标记。运行目录必须允许执行。更新 KWin 后请重新登录以使用新版本。

## 显示路径

- [GBM](panel-gbm.c) 只在专用 KWin 的 2160×1440 扫描面拒绝不匹配的格式。原版 KWin 会继续尝试剩余候选。绝不把 ARGB 的配置偷换为 XR24。鼠标和客户端分配不全局改写。
- [EGL](panel-egl.h) 在当前绘制面交换前等待 GLES 完成。直接调用与 proc-address 取址都经过同一实现。只有等待后交换成功的新缓冲区才能通过布局检查。单平面、XR24、线性、起始偏移为零，行距 8704。
- [KMS 观察器](kms.c) 在成功注册 framebuffer 时关联 DRM 文件描述符、GEM 句柄及当前锁定期。释放 BO、删除 framebuffer 或重用编号会使旧关联失效。在翻页回调前抽样读取活动 CRTC。只统计活动 FB 与已登记缓冲区的关联，不读取显示像素，不推断视频源到屏幕的全程零拷贝。没有向内核另发模式切换或提交请求。
- 独立驱动只加载到此登录项的相关进程，系统 EGL、GBM、Qt、KWin 都不替换。显示路径需要现有的厂商 B250 和已核对的用户态组件，驱动不提供这些专有文件。

## 验证范围

[虚拟机报告](vm.json)来自 ARM64 QEMU 的独立 VKMS，使用原版 Debian KWin 和 QPainter，虚拟时序 2160×1440、90 Hz。登录、内核翻页和注销通过。虚拟机不具备 Maleoon。实机渲染测试不能接触 card0、输入设备、主桌面或用户总线。使用 Debian KWin 的标准虚拟输出时为 60 Hz。驱动的 GBM 交换测试单独指定 90 Hz 提交节奏，不代表显示器已经以该频率接收这些画面。

在上一层 README 的准备目录中使用新建的独立工作树。将本仓库 plasma 复制为 kit，并把上级 head.c、gbmshim.c、lab-log.h 复制到 src。用原先签名索引校验过的 apt、full、buildroot 和 Firefox 私有运行库。已有 KWin 源码和私有 KWin 编译结果均无需放入此目录。

```sh
mkdir -m700 -p out/server sandbox
bash kit/stock/build
bash kit/stock/test-surface
```

在 [ARM64 VM](../LOGIN.md) 的全新文件系统中，不复制旧的 kit 或私有 KWin。把上一步的 out/server/kms.so 复制到 vm/kms.so。以普通用户运行 `STOCK_KWIN=1 bash "$G/plasma/vm-seat" vm` 和 `python3 -IB "$G/plasma/vm-report.py" vm/qemu.XXXXXXXX/seat.log`。来宾启动前核对 Debian 包内的主程序和 libkwin，启动后检查实际映射以及 KWin 报告的刷新率。

## 预览包和升级验证

驱动包 `l540x-plasma-driver` 只在私有目录放置 ABI 1 的五个模块。登录包 `l540x-plasma-session` 依赖同代驱动，并使用 Debian 仓库的 kwin-wayland 和 kwin-common 5.27。允许同分支安全更新。登录前核对已安装包版本、本地软件包清单、实际动态链接路径和本机厂商文件。打包也核对签名索引对应的 KWin、Xwayland、Plasma 和 Qt GLES。只在升级后下一次新登录使用新模块。没有自动重启、登录管理器钩子、系统 LD_PRELOAD 或写入个人首选项的安装脚本。原来的 KScreen 首选项和独立用户目录沿用。

在上面的独立准备目录中，使用先前的 0.1.0-3 包作迁移基线。新版打包不读取旧包。临时签名使用一次性密钥，不能把测试密钥作为日常信任根。

```bash
bash kit/stock/package
d=out/l540x-plasma-driver_0.2.0-1_arm64.deb
s=out/l540x-plasma-session_0.2.0-1_arm64.deb
bash kit/stock/test-apt /path/to/l540x-plasma-session_0.1.0-3_arm64.deb "$s" "$d"
export RELEASE=$(mktemp -d out/verify.XXXXXXXX)
dpkg-deb -R "$s" "$RELEASE"
python3 -IB kit/stock/audit.py "$RELEASE"
dpkg-deb -x "$d" "$RELEASE"
PANEL_SCALE=2 LATE_GTK=1 bash kit/test-installed
```

- 旧版到 0.2.0-1 首次升级会引入一个新依赖，需要明确选择这次迁移。传统 `apt-get upgrade` 可能保留旧包。之后同代驱动可由常规 upgrade 独立更新。APT 能更新不等于已启用无人值守安装。
- [测试](test-apt)只向临时根执行 dpkg，读取宿主状态时只用 APT 模拟。先验证签名、下载回读、依赖计划和迁移，再在临时目录生成同 ABI 的模拟修订，验证只更新驱动。另测不相关包、过期索引和错误签名被拒绝，最后使用保存的 0.1.0-3 包恢复旧目录并核对摘要。
- [archive](archive)用独立的 `l540x-bookworm-preview` suite，`stable` 不包含这些预览包。仅在发布目录内生成，要求传入现有密钥的完整指纹 `SIGNER` 及临时 `GNUPGHOME`。签名有效期 14 天，需要在到期前刷新。默认未发布。[Deb822](l540x-preview.sources.example) 和 [优先级](l540x-preview.pref) 是模板。仅在确认预览源已发布、从独立渠道比对签名指纹后使用。预览源只接收上面两个包，不为 KWin 或 Firefox 提供升级。
- 保留旧安装包，回退时在别的会话先模拟安装指定旧版本及移除新驱动包，确认没有其他变更。不要在正在使用的桌面执行降级或删除任何会话文件。
