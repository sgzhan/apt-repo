#!/usr/bin/env bash
set -euo pipefail

# Build a standard GPG-signed APT repository (dists/stable/main) for amd64 and arm64.

SCRIPTS=$(dirname "$(realpath "$0")")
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
[[ -n "$SITE_DIR" && ! -e "$SITE_DIR" && ! -L "$SITE_DIR" ]] || { echo "Use a fresh site directory" >&2;exit 2; }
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

# Stage only the approved ARM64 payload. No signing environment in the child.
env -i PATH=/usr/bin:/bin LANG=C.UTF-8 L540X_SOURCE_CACHE="${L540X_SOURCE_CACHE:-}" \
    python3 -IB "$(dirname "$0")/stage-l540x-wayland.py" "$SITE_DIR" "$COMPONENT"

# Generate Packages and Packages.gz for each architecture
pushd "${SITE_DIR}" > /dev/null

for arch in "${ARCHS[@]}"; do
    bin_dir="dists/${SUITE}/${COMPONENT}/binary-${arch}"
    mkdir -p "${bin_dir}"

    echo "==> Indexing ${arch} packages"
    dpkg-scanpackages --arch "${arch}" --multiversion "pool/${COMPONENT}" > "${bin_dir}/Packages"
    if [[ "$arch" == arm64 ]]; then
        [[ $(grep -cx 'Package: l540x-wayland-session' "${bin_dir}/Packages") == 1 ]]
    elif grep -qx 'Package: l540x-wayland-session' "${bin_dir}/Packages"; then
        echo "ARM64-only package leaked into $arch index" >&2
        exit 1
    fi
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

# The preview has its own pool and suite. Validate all inputs without signing secrets.
env -i PATH=/usr/bin:/bin LANG=C.UTF-8 python3 -IB "$SCRIPTS/check-l540x-preview.py" "$PWD"

# Sign Release with GPG
if [ -z "${GPG_PRIVATE_KEY:-}" ]; then
    echo "ERROR: GPG_PRIVATE_KEY environment variable is not set." >&2
    exit 1
fi

echo "==> Importing GPG private key"
GPG_HOME="$(mktemp -d)"
chmod 700 "${GPG_HOME}"
export GNUPGHOME="${GPG_HOME}"
cleanup_signer() {
    gpgconf --homedir "$GPG_HOME" --kill gpg-agent 2>/dev/null || :
    [[ -n $GPG_HOME && -O $GPG_HOME && ! -L $GPG_HOME && ${GPG_HOME##*/} == tmp.?????????? ]] &&
        rm -rf -- "$GPG_HOME"
}
trap cleanup_signer EXIT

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

# Do not put the passphrase on the process command line.
unset GPG_PRIVATE_KEY
stable_sign() {
    local opts=(--batch --yes --default-key "$KEY_ID" --digest-algo SHA256)
    if [[ -n ${GPG_PASSPHRASE:-} ]]; then
        printf '%s\n' "$GPG_PASSPHRASE" |
            env -u GPG_PASSPHRASE gpg "${opts[@]}" --pinentry-mode loopback --passphrase-fd 0 "$@"
    else
        gpg "${opts[@]}" "$@"
    fi
}
stable_sign --clearsign -o "dists/$SUITE/InRelease" "dists/$SUITE/Release"
stable_sign -abs -o "dists/$SUITE/Release.gpg" "dists/$SUITE/Release"

# Export public key for APT clients
gpg --armor --export "${KEY_ID}" > gpg.asc

# Only one primary signing identity, the one also used for stable.
SIGNER=$(gpg --batch --with-colons --list-secret-keys "$KEY_ID" |
    awk -F: '$1=="sec"{primary=1} $1=="fpr" && primary{print $10; primary=0}')
[[ $SIGNER =~ ^[A-Fa-f0-9]{40}$ ]]
export SIGNER
PREVIEW="$SCRIPTS/../packages/l540x-preview"
(cd "$PREVIEW"; sha256sum --strict --quiet -c "$SCRIPTS/l540x-preview.sha256")
bash "$PREVIEW/src/plasma/stock/archive" "$PWD" \
    "$PREVIEW"/pool/l540x-plasma-driver_*_arm64.deb \
    "$PREVIEW"/pool/l540x-plasma-session_*_arm64.deb \
    "$PREVIEW"/pool/l540x-vdec-driver_*_arm64.deb
unset GPG_PASSPHRASE

cleanup_signer
trap - EXIT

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
sudo apt install keyd kitty linux-3-finger-drag</code></pre>

  <h2>包含的软件包</h2>
  <ul>
    <li><code>keyd</code> — Linux 内核级键盘重映射守护进程（<a href="https://github.com/rvaiya/keyd">rvaiya/keyd</a>）</li>
    <li><code>kitty</code> — GPU 加速终端模拟器（<a href="https://github.com/kovidgoyal/kitty">kovidgoyal/kitty</a>）</li>
    <li><code>linux-3-finger-drag</code> — 类 macOS 触控板三指拖拽守护进程（<a href="https://github.com/lmr97/linux-3-finger-drag">lmr97/linux-3-finger-drag</a>）</li>
    <li><code>l540x-wayland-session</code> — 华为擎云 L540x 的独立 Wayland 会话，仅限已适配的 Debian 12 ARM64 设备。<a href="https://github.com/${REPO_SLUG}/tree/main/packages/l540x-wayland">安装条件与源码</a></li>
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
