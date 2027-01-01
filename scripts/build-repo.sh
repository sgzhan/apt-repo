#!/usr/bin/env bash
set -euo pipefail

# Build a standard GPG-signed APT repository (dists/stable/main) for amd64 and arm64.

DEBS_DIR="${1:-build/debs}"
SITE_DIR="${2:-public}"

SUITE="${APT_SUITE:-stable}"
COMPONENT="${APT_COMPONENT:-main}"
ARCHS=("amd64" "arm64")

REPO_ORIGIN="${APT_ORIGIN:-${CI_PROJECT_NAMESPACE:-${GITHUB_REPOSITORY_OWNER:-local}}}"
REPO_LABEL="${APT_LABEL:-${CI_PROJECT_PATH:-${GITHUB_REPOSITORY:-apt-repo}}}"
REPO_SLUG="${CI_PROJECT_PATH:-${GITHUB_REPOSITORY:-your-username/your-repo}}"
REPO_NAME="${CI_PROJECT_NAME:-${REPO_SLUG##*/}}"
PAGES_URL="${APT_PAGES_URL:-${CI_PAGES_URL:-https://${REPO_ORIGIN}.gitlab.io/${REPO_NAME}}}"
PAGES_URL="${PAGES_URL%/}"

echo "==> Preparing APT repository in ${SITE_DIR}"
rm -rf "${SITE_DIR}"
mkdir -p "${SITE_DIR}/pool/${COMPONENT}"

# Copy .deb packages into pool/main/<first-letter>/<pkg>/ or pool/main/
shopt -s nullglob
DEB_FILES=("${DEBS_DIR}"/*.deb)
shopt -u nullglob

if [ ${#DEB_FILES[@]} -eq 0 ]; then
    echo "ERROR: No .deb files found in ${DEBS_DIR}" >&2
    exit 1
fi

for deb in "${DEB_FILES[@]}"; do
    cp -v "${deb}" "${SITE_DIR}/pool/${COMPONENT}/"
done

# Generate Packages and Packages.gz for each architecture
pushd "${SITE_DIR}" > /dev/null

for arch in "${ARCHS[@]}"; do
    bin_dir="dists/${SUITE}/${COMPONENT}/binary-${arch}"
    mkdir -p "${bin_dir}"

    echo "==> Indexing ${arch} packages"
    dpkg-scanpackages --arch "${arch}" --multiversion "pool/${COMPONENT}" > "${bin_dir}/Packages"
    gzip -k -9 -f "${bin_dir}/Packages"

    cat > "${bin_dir}/Release" <<EOF
Archive: ${SUITE}
Component: ${COMPONENT}
Origin: ${REPO_ORIGIN}
Label: ${REPO_LABEL}
Architecture: ${arch}
EOF
done

# Generate top-level Release file (write to temp file first to avoid self-hashing)
echo "==> Generating dists/${SUITE}/Release"
TMP_RELEASE="$(mktemp)"
apt-ftparchive \
    -o APT::FTPArchive::Release::Origin="${REPO_ORIGIN}" \
    -o APT::FTPArchive::Release::Label="${REPO_LABEL}" \
    -o APT::FTPArchive::Release::Suite="${SUITE}" \
    -o APT::FTPArchive::Release::Codename="${SUITE}" \
    -o APT::FTPArchive::Release::Architectures="${ARCHS[*]}" \
    -o APT::FTPArchive::Release::Components="${COMPONENT}" \
    -o APT::FTPArchive::Release::Description="APT Repository hosted on GitHub Pages (${REPO_SLUG})" \
    release "dists/${SUITE}" > "${TMP_RELEASE}"
mv "${TMP_RELEASE}" "dists/${SUITE}/Release"

# Sign Release with GPG
if [ -z "${GPG_PRIVATE_KEY:-}" ]; then
    echo "ERROR: GPG_PRIVATE_KEY environment variable is not set." >&2
    exit 1
fi

echo "==> Importing GPG private key"
GPG_HOME="$(mktemp -d)"
chmod 700 "${GPG_HOME}"
export GNUPGHOME="${GPG_HOME}"

# Support both raw key content (Variable) and file path (GitLab File variable)
if [ -f "${GPG_PRIVATE_KEY}" ]; then
    gpg --batch --import "${GPG_PRIVATE_KEY}"
else
    printf '%s\n' "${GPG_PRIVATE_KEY}" | gpg --batch --import
fi

KEY_ID="${GPG_KEY_ID:-$(gpg --list-secret-keys --with-colons | awk -F: '/^sec/{print $5; exit}')}"
if [ -z "${KEY_ID}" ]; then
    echo "ERROR: Could not determine GPG secret key ID." >&2
    exit 1
fi
echo "==> Signing Release with GPG key ${KEY_ID}"

GPG_SIGN_OPTS=(--batch --yes --default-key "${KEY_ID}" --digest-algo SHA256)
if [ -n "${GPG_PASSPHRASE:-}" ]; then
    GPG_SIGN_OPTS+=(--pinentry-mode loopback --passphrase "${GPG_PASSPHRASE}")
fi

gpg "${GPG_SIGN_OPTS[@]}" --clearsign \
    -o "dists/${SUITE}/InRelease" \
    "dists/${SUITE}/Release"

gpg "${GPG_SIGN_OPTS[@]}" -abs \
    -o "dists/${SUITE}/Release.gpg" \
    "dists/${SUITE}/Release"

# Export public key for APT clients
gpg --armor --export "${KEY_ID}" > gpg.asc

# Clean up temporary GNUPGHOME
rm -rf "${GPG_HOME}"

# Disable Jekyll processing on GitHub Pages
touch .nojekyll

# Generate a simple landing page with copy-paste setup instructions
cat > index.html <<EOF
<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="UTF-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1.0" />
  <title>${REPO_NAME} - APT Repository</title>
  <style>
    body { font-family: system-ui, -apple-system, sans-serif; max-width: 780px; margin: 40px auto; padding: 0 20px; line-height: 1.6; color: #24292f; }
    pre { background: #f6f8fa; padding: 16px; border-radius: 8px; overflow-x: auto; border: 1px solid #d0d7de; }
    code { font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; font-size: 0.92em; }
    h1 { border-bottom: 1px solid #d0d7de; padding-bottom: 0.3em; }
    .meta { color: #57606a; font-size: 0.95em; }
  </style>
</head>
<body>
  <h1>${REPO_NAME} APT Repository</h1>
  <p class="meta">支持架构：<code>amd64</code>, <code>arm64</code> ｜ 发行版通道：<code>${SUITE} ${COMPONENT}</code></p>

  <h2>快速配置（Debian 12+ / Ubuntu 22.04+）</h2>
  <pre><code># 1. 导入 GPG 公钥
curl -fsSL ${PAGES_URL}/gpg.asc | sudo gpg --dearmor -o /usr/share/keyrings/${REPO_NAME}.gpg

# 2. 添加 APT 源
echo "deb [arch=\$(dpkg --print-architecture) signed-by=/usr/share/keyrings/${REPO_NAME}.gpg] ${PAGES_URL} ${SUITE} ${COMPONENT}" | sudo tee /etc/apt/sources.list.d/${REPO_NAME}.list

# 3. 更新索引并安装软件包
sudo apt update
sudo apt install keyd kitty ghostty linux-3-finger-drag eza fzf fastfetch my-env</code></pre>

  <h2>包含的软件包</h2>
  <ul>
    <li><code>keyd</code> — Linux 内核级键盘重映射守护进程（<a href="https://github.com/rvaiya/keyd">rvaiya/keyd</a>）</li>
    <li><code>kitty</code> — GPU 加速终端模拟器（<a href="https://github.com/kovidgoyal/kitty">kovidgoyal/kitty</a>）</li>
    <li><code>ghostty</code> — 原生 GPU 加速终端模拟器（<a href="https://github.com/ghostty-org/ghostty">ghostty-org/ghostty</a>，Debian Trixie 构建）</li>
    <li><code>linux-3-finger-drag</code> — 类 macOS 触控板三指拖拽守护进程（<a href="https://github.com/lmr97/linux-3-finger-drag">lmr97/linux-3-finger-drag</a>）</li>
    <li><code>eza</code> / <code>fzf</code> / <code>fastfetch</code> / <code>fd</code> / <code>bat</code> / <code>ripgrep</code> / <code>zoxide</code> / <code>git-delta</code> — 现代终端 CLI 工具集</li>
    <li><code>doggo</code> / <code>yq</code> / <code>jq</code> / <code>duf</code> / <code>dust</code> / <code>lazydocker</code> / <code>lazygit</code> / <code>btop</code> — 运维与开发排障工具集</li>
    <li><code>my-env</code> — 个人 <code>/etc/my/{bashrc,tmux.conf,vimrc}</code> 与 <code>/etc/profile.d/zz_my.sh</code> 配置包（<code>all</code>）</li>
    <li><code>harden-systemd</code> — 通用加固 systemd 模板 <code>harden@.service</code>（<code>all</code>）</li>
    <li><code>nginx</code> — 自包含 mainline Nginx（静态链接 OpenSSL 3.5 HTTP/3 + PCRE2 + zlib，内置自定义配置与 <code>harden@nginx</code>）</li>
    <li><code>haproxy</code> — 自包含 HAProxy（静态链接 OpenSSL 3.5 + PCRE2 + zlib，内置 <code>harden@haproxy</code>）</li>
    <li><code>xray</code> / <code>ddnsgo</code> / <code>agh</code> / <code>rtp2httpd</code> — 内置 <code>harden@*.service.d</code> 加固配置与自动重启</li>
  </ul>

  <h2>仓库文件</h2>
  <ul>
    <li><a href="gpg.asc">gpg.asc</a>（GPG 公钥）</li>
    <li><a href="dists/${SUITE}/InRelease">dists/${SUITE}/InRelease</a>（已签名索引）</li>
    <li><a href="dists/${SUITE}/${COMPONENT}/binary-amd64/Packages">binary-amd64/Packages</a></li>
    <li><a href="dists/${SUITE}/${COMPONENT}/binary-arm64/Packages">binary-arm64/Packages</a></li>
  </ul>
</body>
</html>
EOF

popd > /dev/null
echo "==> APT repository generated successfully in ${SITE_DIR}"
