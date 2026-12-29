# L540x · 独立 Wayland 会话中的 Firefox 启动

仅对这个会话中启动的预编译 Firefox 生效。系统 glibc、用户主目录下原有的浏览器资料和嵌套桌面不变。每次启动临时配置，保留 Firefox 内部沙箱，以及外层 bwrap、设备白名单和网络过滤。日常使用只有浏览器能联网。没有崩溃后自动重试。

## 复现与修正

在 Debian 12 ARM64 的隔离环境中，一次 about:support 首次启动以 SIGSEGV 退出。用同版本二进制和同类空白配置做独立短启动对照，第 24 次在约 62 毫秒内退出，用户配置目录仅 1 个文件。只在不挂载个人目录、无网络、无主显示节点的临时诊断进程中解析 ELF notes，不保存或发布 core。故障线程落在系统 libc.so.6 的 getenv + 0x94，文件偏移 0x3dbe4，SIGSEGV / SEGV_MAPERR。该库为 Debian 2.36-9+deb12u15，Build ID fe852595553a3b82f1f3cd44f8783d5919398d90。另有线程在执行 bind、read、poll。故障点已定位，尚未直接捕获并发修改环境变量的写入者。

[glibc 15607](https://sourceware.org/pipermail/glibc-bugs/2025-July/059702.html) 记录了 2.41 的并发访问修正。[Mozilla 1752703](https://bugzilla.mozilla.org/show_bug.cgi?id=1752703) 有类似栈。这里在 Firefox 的挂载命名空间内同时使用 Debian trixie ARM64 的动态加载器、glibc 配套库和字符转换模块。启动脚本检查运行库版本。严禁把这些文件覆盖到主机 /lib 或 /usr/lib。没有在全局设置 LD_PRELOAD，也没有给系统添加 trixie 源。

使用隔离 APT 状态目录校验 Debian trixie 和 trixie-security 的签名索引，下载 libc6:arm64 2.41-12+deb13u6 至 runtime.deb，SHA256 见 runtime.lock。上游为 [Debian glibc 源码](https://tracker.debian.org/pkg/glibc)。运行 ./runtime 提取，随后 ./launch --check。更新版本需要重新核对签名索引、摘要及兼容性。宿主机的 libc6 安全更新不覆盖该私有副本。

## 2026-12-29 的离屏验证

- 同一硬件、新运行库、120 次独立配置短启动均通过早期阶段。短测试只要求线程数超过 19，随后终止测试实例。未将短测试算作完整的浏览器启动。
- L540X_REPORTS=8 ./launch --offscreen 连续 8 次完成全套图形报告检查，均为 Wayland、WebRender、WebGL 1/2 HUAWEI -- Maleoon 910。随后单独打开本地页面，观察到 23 次 1024×1024 WebGL DMA-BUF 导入，Qt、GTK 和 XPresent 通过检查。经注销消息正常退出。本次输出为两个 4320×720 视图，最终布局 2160×1440，1163 次离屏合成。没有取得物理屏幕控制权。
- 这组数据不证明所有浏览器崩溃消失。Firefox 仍报告 DMABUF_SURFACE_EXPORT 受限。WebGL 导入不足以证明每个页面都能直接扫描输出，也不代表浏览器视频硬解。
