# L540x Wayland 会话包

[使用和回退](session/README.md) · [Firefox 运行库](session/firefox.md) · [上游源码下载](https://sgzhan.github.io/apt-repo/sources/l540x-wayland/1.0.3/) · [发行摘要](../../scripts/l540x-wayland.sha256)

**仅供已经部署 L540x 图形实验环境的 Debian 12 ARM64 设备使用。** 该包维护独立 LightDM 登录入口、Weston 10.0.1 的定制模块、启动器及 Firefox 专用 glibc。它没有内核、华为固件、GPU 用户态库、Weston 主程序或浏览器程序。缺少配套环境的机器请勿安装。

## 更新

如已配置本仓库，直接检查候选版本。若只希望从这个源升级 L540x 会话，可使用下方的专用配置，**不要与原仓库条目重复配置**。优先级样例会阻止同源其他软件被自动选中。若还依赖本仓库的其他包，请保留现有通用配置。

在原 Xfce 下打开终端，先以普通用户检查 `l540x-wayland --check`。本软件包针对账号数据库中 UID 1000 的本地用户，依赖 `~/.local/opt/l540x-vulkan/wayland-lab` 以及配套动态库。更新前保存工作。

```sh
sudo apt update
apt-cache policy l540x-wayland-session
apt-get -s install --only-upgrade l540x-wayland-session
sudo apt install --only-upgrade l540x-wayland-session
l540x-wayland --check
```

更新在下次登录时生效。另一个登录选项 Xfce 继续保留。发布工作流复用经过测试的版本，新的驱动版本需要重新构建、验证、提交并签名发布。未配置无人值守安装。

在仓库根目录可先用普通用户运行 `bash scripts/check-l540x-wayland.sh`。脚本在临时 APT 目录中校验线上签名、公钥主指纹和候选版本，重新下载并比较包内容。无需安装软件包，不读取或修改主机 APT 源。

### 首次添加专用源

在本目录打开终端。请先通过独立可信渠道核实仓库公钥主指纹。操作仅适用于尚未添加本源的场景。

```sh
(
  set -eu
  d=$(mktemp -d)
  trap 'rm -f "$d/key.asc" "$d/key.gpg"; rmdir "$d"' EXIT
  curl -q --proto '=https' -fsS https://sgzhan.github.io/apt-repo/gpg.asc -o "$d/key.asc"
  fpr=$(gpg --batch --with-colons --show-keys "$d/key.asc" | awk -F: '$1=="pub"{p=1} $1=="fpr" && p{print $10;p=0}')
  test "$fpr" = B00FC4A836EBAEF5A9D16C9DCE37BF056027BC01
  gpg --batch --dearmor -o "$d/key.gpg" "$d/key.asc"
  sudo install -d -m755 /etc/apt/keyrings
  sudo install -m644 "$d/key.gpg" /etc/apt/keyrings/l540x-wayland.gpg
  sudo install -m644 session/l540x-wayland.pref.example /etc/apt/preferences.d/l540x-wayland.pref
  sudo install -m644 session/l540x-wayland.sources.example /etc/apt/sources.list.d/l540x-wayland.sources
)
```

首次安装需已准备配套驱动和应用，使用 `sudo apt install l540x-wayland-session`。使用 `l540x-wayland --offscreen` 可在首次登录前运行隔离验证。

## 1.0.3 的变化与验证

- 从系统账号记录解析配套主目录。保留 UID、logind、硬件型号、内屏以及物理会话检查。
- 在 Debian 12 ARM64 设备上重新构建的五个模块与本地测试版 1.0.2 逐字节相同。已补充 Wayland 和协议版权文件。
- 在独立的 APT 状态目录和非特权 dpkg 根目录中，已验证从原 1.0.2 升到 1.0.3、再降到 1.0.2 及清理。测试覆盖非目标包的负优先级、修改后的签名拒绝、LightDM 会话枚举和拒绝远程接管。
- 在实机离屏环境的三次独立 Firefox 图形检查均报告 Wayland、WebRender 和 Maleoon 910 WebGL 1/2。混合运行 Firefox、Qt、GTK 时渲染 539 次，抽查 15,120 个色条像素，误差为零。该结果只涉及离屏合成。内屏 90 Hz、物理翻页、锁屏解锁和视频硬解仍需分别测试。
- 不改变旧桌面的用户配置。安装在系统范围增加 LightDM 选择器片段。新会话的 Firefox 使用临时资料，关闭后不保留登录状态。

## 构建与维护

在已配套的 Debian 12 ARM64 开发设备上以 UID 1000 构建。仓库的 `desktop`、`panel` 和 `wsi` 目录是生成模块、启动脚本所需的源文件子集。完整运行目录由设备预先提供。厂商库仅作为本地链接和运行依赖。使用 Debian 签名索引获取 `session/headers.lock` 的开发包和对应 `runtime.lock` 的 libc6 2.41-12+deb13u6 ARM64，放在 `session/packages/` 和 `session/runtime.deb`。保持系统的 libc 和软件源不变。

```sh
sha256sum -c inputs.sha256
export L540X_KIT="$HOME/.local/opt/l540x-vulkan/wayland-lab"
cd session
bash build
bash runtime
./launch --check
./launch --offscreen
bash package 1.0.3 dist
GPU_TEST=1 L540X_REPORTS=3 bash test-apt dist/l540x-wayland-session_1.0.3_arm64.deb
```

测试默认使用合成的低版本包。保留旧机包的维护者可设置 `L540X_PREVIOUS` 指向已知摘要的本地 1.0.2 文件。原包不应上传。需要延长图形负载检查时，以普通用户运行 `python3 -I test-sustained` 检查已安装版本。

发布前请逐项检查新包内容和路径，保留新版本文件名，禁止以相同版本替换不同内容。只在 `pool/` 放入已验证的目标发行包。更新 `inputs.sha256`、上游归档清单 `upstream.lock` 和仓库中的 `scripts/l540x-wayland.sha256`。源文件清单按相对路径以 C 排序，不能包括编译目录、测试日志或未授权分发的库。提交前检查 `git diff --cached`。现有工作流监听 `scripts/**`。

构建 Pages 时，脚本先按摘要检查目标包与源码，再把指定版本放进 ARM64 索引。上游归档来自 Debian 的签名 Sources 索引，校验长度及 SHA256。备用的 Debian Snapshot 文件标识只用于检索。独立源码包包含本地改动和 glibc、Weston、wayland-protocols 的对应上游源码。程序版权说明随包安装。使用系统安全更新无法代替对 Firefox 私有 glibc 的维护。
