# GitHub Actions + GitHub Pages 个人 APT 仓库

本仓库使用 **GitHub Actions** 自动为 `amd64` 与 `arm64` 构建/打包以下 3 个软件的 `.deb` 包，生成符合现代 Debian/Ubuntu 规范的标准 GPG 签名 APT 仓库（`dists/stable/main`），并发布到 **GitHub Pages**：

| 软件包 | 上游项目 | 构建方式 | 支持架构 |
| --- | --- | --- | --- |
| `keyd` | [rvaiya/keyd](https://github.com/rvaiya/keyd) | 原生 C 源码编译（`ubuntu-24.04` / `ubuntu-24.04-arm`） | `amd64`, `arm64` |
| `linux-3-finger-drag` | [lmr97/linux-3-finger-drag](https://github.com/lmr97/linux-3-finger-drag) | 原生 Rust/Cargo 编译（`ubuntu-24.04` / `ubuntu-24.04-arm`） | `amd64`, `arm64` |
| `kitty` | [kovidgoyal/kitty](https://github.com/kovidgoyal/kitty) | 基于官方自包含 Release 包（`.txz`）封装 `.deb`，跨发行版无 Python/HarfBuzz ABI 冲突 | `amd64`, `arm64` |
| `ghostty` | [ghostty-org/ghostty](https://github.com/ghostty-org/ghostty) | 自动同步官方推荐社区源 [mkasberg/ghostty-ubuntu](https://github.com/mkasberg/ghostty-ubuntu) 的 Debian Trixie `.deb` | `amd64`, `arm64` |
| `eza` | [eza-community/eza](https://github.com/eza-community/eza) | 封装官方 Release 二进制 + man 手册 + bash/zsh/fish 补全 | `amd64`, `arm64` |
| `fzf` | [junegunn/fzf](https://github.com/junegunn/fzf) | 封装官方 Release 静态二进制 | `amd64`, `arm64` |
| `fastfetch` | [fastfetch-cli/fastfetch](https://github.com/fastfetch-cli/fastfetch) | 自动同步官方 Release `.deb` 包 | `amd64`, `arm64` |
| `doggo` / `fd` / `bat` / `ripgrep` / `zoxide` / `git-delta` / `yq` / `jq` / `duf` / `dust` / `lazydocker` / `lazygit` / `btop` | 各自官方 GitHub Releases | 统一由 `scripts/build-cli-extras.sh` 拉取最新静态版/官方 `.deb` 封装 | `amd64`, `arm64` |
| `my-env` | 本仓库 `packages/my-env/` | 打包 `/etc/my/{bashrc,tmux.conf,vimrc}` 与 `/etc/profile.d/zz_my.sh`，每次修改推送自动递增版本 | `all`（同时出现在 `amd64` / `arm64`） |
| `harden-systemd` | 本仓库 `packages/harden-systemd/` | 通用加固模板 `/usr/lib/systemd/system/harden@.service` | `all` |
| `nginx` | [nginx/nginx](https://github.com/nginx/nginx) | Debian 12 容器内静态链接 OpenSSL 3.5 (HTTP/3) + PCRE2 + zlib，内置自定义 `nginx.conf`/`proxy_params`/`harden@nginx` | `amd64`, `arm64` |
| `haproxy` | [haproxy/haproxy](https://github.com/haproxy/haproxy) | Debian 12 容器内静态链接 OpenSSL 3.5 + PCRE2 + zlib，内置 `harden@haproxy` | `amd64`, `arm64` |
| `xray` | [XTLS/Xray-core](https://github.com/XTLS/Xray-core) | 封装官方二进制 + `harden@xray.service.d/xray.conf` | `amd64`, `arm64` |
| `ddnsgo` | [jeessy2/ddns-go](https://github.com/jeessy2/ddns-go) | 封装官方二进制（`/usr/bin/ddnsgo`）+ `harden@ddnsgo.service.d/ddnsgo.conf` | `amd64`, `arm64` |
| `agh` | [AdGuardTeam/AdGuardHome](https://github.com/AdGuardTeam/AdGuardHome) | 封装官方二进制（`/usr/bin/agh`）+ `harden@agh.service.d/agh.conf` | `amd64`, `arm64` |
| `rtp2httpd` | [stackia/rtp2httpd](https://github.com/stackia/rtp2httpd) | 封装官方静态二进制 + `harden@rtp2httpd.service.d/rtp2httpd.conf` | `amd64`, `arm64` |

> **提示**：工作流使用了 GitHub 免费向**公开仓库（Public Repository）**提供的原生 ARM64 Runner（`ubuntu-24.04-arm`）。如果你的仓库设为私有（Private），GitHub 免费套餐不包含 `ubuntu-24.04-arm`，需要将仓库设为公开或改回交叉编译。

## 目录结构

```text
.
├── .github/workflows/publish-apt.yml        # 每周自动构建 / 手动触发 / 推送触发并部署 Pages
├── scripts/
│   ├── build-keyd.sh                        # 拉取并编译打包 keyd
│   ├── build-linux-3-finger-drag.sh         # 拉取并编译打包 linux-3-finger-drag
│   ├── build-kitty.sh                       # 拉取官方 release 并打包 kitty
│   ├── build-ghostty.sh                     # 拉取 ghostty-ubuntu 最新 Debian Trixie .deb
│   ├── build-eza.sh                         # 拉取并封装 eza（含 man 与 shell 补全）
│   ├── build-fzf.sh                         # 拉取并封装 fzf
│   ├── build-fastfetch.sh                   # 拉取官方 fastfetch .deb
│   ├── build-my-env.sh                      # 打包 packages/my-env/ 个人环境配置
├── packages/my-env/etc/                     # 个人环境配置源码（修改推送即自动发新版）
│   ├── build-repo.sh                        # 生成标准 APT 索引、GPG 签名与引导页
│   └── generate-gpg-key.sh                  # 本地生成专用 GPG 密钥对
├── .gitattributes                           # 强制 LF 换行
└── .gitignore                               # 忽略构建产物与私钥
```

---

## 快速上手（4 步完成部署）

### 第 1 步：生成 GPG 签名密钥

在 WSL / Git Bash / Linux / macOS 中运行：

```bash
bash scripts/generate-gpg-key.sh "My APT Repo" "you@example.com"
```

生成的 `apt-private.key` 已被 `.gitignore` 忽略，**切勿提交到 Git**。

### 第 2 步：在 GitHub 仓库配置 Secrets

仓库 **Settings → Secrets and variables → Actions → New repository secret**：

| Secret 名称 | 是否必填 | 说明 |
| --- | --- | --- |
| `GPG_PRIVATE_KEY` | **必填** | `apt-private.key` 完整内容 |
| `GPG_PASSPHRASE` | 可选 | 若密钥有密码则填写；默认无密码可不填 |
| `GPG_KEY_ID` | 可选 | 多密钥时指定 Key ID；默认自动取第一个私钥 |

### 第 3 步：启用 GitHub Pages

仓库 **Settings → Pages → Build and deployment → Source** 选择 **GitHub Actions**。

### 第 4 步：推送并触发自动构建

```bash
git init -b main
git add .
git commit -m "chore: setup apt repo for keyd, kitty, and linux-3-finger-drag"
git remote add origin https://github.com/<你的用户名>/<你的仓库名>.git
git push -u origin main
```

之后每周一 UTC 03:00 会自动同步上游最新版本重新构建，你也可以随时在 **Actions → Build & Publish APT Repository → Run workflow** 手动触发（并可指定任意软件的 Tag/分支）。

---

## 客户端安装与配置（Debian 12+ / Ubuntu 22.04+）

将 `<owner>` 和 `<repo>` 替换为你的 GitHub 用户名和仓库名：

```bash
# 1. 导入 GPG 公钥
curl -fsSL https://<owner>.github.io/<repo>/gpg.asc | sudo gpg --dearmor -o /usr/share/keyrings/<repo>.gpg

# 2. 添加 APT 源（自动匹配 amd64 / arm64）
echo "deb [arch=$(dpkg --print-architecture) signed-by=/usr/share/keyrings/<repo>.gpg] https://<owner>.github.io/<repo> stable main" | sudo tee /etc/apt/sources.list.d/<repo>.list

# 3. 更新并安装
sudo apt update
sudo apt install keyd kitty ghostty linux-3-finger-drag eza fzf fastfetch my-env
```

### 安装后启用服务

- **keyd**：
  ```bash
  # 编辑配置（例如将 CapsLock 映射为 Ctrl/Esc）
  sudo nano /etc/keyd/default.conf
  sudo systemctl enable --now keyd
  ```
- **linux-3-finger-drag**：
  ```bash
  # 将当前用户加入 input 组（需注销重新登录生效）
  sudo gpasswd -a "$USER" input

  # （可选）复制默认配置文件
  mkdir -p ~/.config/linux-3-finger-drag
  cp /usr/share/linux-3-finger-drag/3fd-config.json ~/.config/linux-3-finger-drag/

  # 启用用户级 systemd 服务
  systemctl --user enable --now three-finger-drag.service
  ```
- **kitty**：安装后直接运行 `kitty` 或从应用菜单启动即可。
