#!/usr/bin/env bash
set -euo pipefail

# Build a .deb package for lmr97/linux-3-finger-drag on the current architecture (amd64 or arm64).
# Optional env vars:
#   L3FD_REF  - Git tag/branch/commit to build (defaults to latest release tag, else default branch)
#   OUT_DIR   - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

REPO_URL="https://github.com/lmr97/linux-3-finger-drag.git"
REF="${L3FD_REF:-}"

if [ -z "${REF}" ]; then
    AUTH_HEADER=()
    [ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")
    REF="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/lmr97/linux-3-finger-drag/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1 || true)"
fi

echo "==> Cloning lmr97/linux-3-finger-drag (${REF:-default branch}) for ${ARCH}"
if [ -n "${REF}" ]; then
    git clone --depth 1 --branch "${REF}" "${REPO_URL}" "${WORK_DIR}/src"
else
    git clone --depth 1 "${REPO_URL}" "${WORK_DIR}/src"
fi

pushd "${WORK_DIR}/src" > /dev/null
SHORT_SHA="$(git rev-parse --short HEAD)"
COMMIT_DATE="$(git show -s --format=%cd --date=format:%Y%m%d HEAD)"
CARGO_VER="$(awk -F'"' '/^version[[:space:]]*=/ {print $2; exit}' Cargo.toml || true)"

if [[ "${REF}" =~ ^v?[0-9] ]]; then
    VERSION="${REF#v}"
elif [ -n "${CARGO_VER}" ]; then
    VERSION="${CARGO_VER}+git.${COMMIT_DATE}.${SHORT_SHA}"
else
    VERSION="0.0.0+git.${COMMIT_DATE}.${SHORT_SHA}"
fi
VERSION="$(echo "${VERSION}" | sed 's/[^A-Za-z0-9.+~:-]/./g')"

echo "==> Building linux-3-finger-drag ${VERSION} (${ARCH})"
HOST_ARCH="$(dpkg --print-architecture)"
if [ "${ARCH}" != "${HOST_ARCH}" ]; then
    case "${ARCH}" in
        arm64)
            RUST_TARGET="aarch64-unknown-linux-gnu"
            rustup target add "${RUST_TARGET}"
            CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=aarch64-linux-gnu-gcc \
                cargo build --release --target "${RUST_TARGET}"
            BIN_PATH="target/${RUST_TARGET}/release/linux-3-finger-drag"
            ;;
        *)
            echo "ERROR: Unsupported cross-compile arch: ${ARCH}" >&2
            exit 1
            ;;
    esac
else
    cargo build --release
    BIN_PATH="target/release/linux-3-finger-drag"
fi

STAGE="${WORK_DIR}/stage"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/bin" \
    "${STAGE}/usr/lib/udev/rules.d" \
    "${STAGE}/usr/lib/modules-load.d" \
    "${STAGE}/usr/lib/systemd/user" \
    "${STAGE}/usr/share/linux-3-finger-drag"

install -m 0755 "${BIN_PATH}" "${STAGE}/usr/bin/linux-3-finger-drag"

# udev rules for /dev/uinput
if [ -f 60-uinput.rules ]; then
    install -m 0644 60-uinput.rules "${STAGE}/usr/lib/udev/rules.d/60-uinput.rules"
else
    cat > "${STAGE}/usr/lib/udev/rules.d/60-uinput.rules" <<'EOF'
KERNEL=="uinput", GROUP="input", MODE="0660", OPTIONS+="static_node=uinput"
EOF
fi

# Autoload uinput kernel module on boot
printf 'uinput\n' > "${STAGE}/usr/lib/modules-load.d/linux-3-finger-drag.conf"

# Systemd user service (ensure ExecStart points to /usr/bin/linux-3-finger-drag)
if [ -f three-finger-drag.service ]; then
    sed 's|^ExecStart=.*|ExecStart=/usr/bin/linux-3-finger-drag|' \
        three-finger-drag.service > "${STAGE}/usr/lib/systemd/user/three-finger-drag.service"
    chmod 0644 "${STAGE}/usr/lib/systemd/user/three-finger-drag.service"
else
    cat > "${STAGE}/usr/lib/systemd/user/three-finger-drag.service" <<'EOF'
[Unit]
Description=Linux 3-Finger Drag Daemon
After=graphical-session.target

[Service]
ExecStart=/usr/bin/linux-3-finger-drag
Restart=on-failure
RestartSec=3

[Install]
WantedBy=default.target
EOF
fi

# Sample config file
if [ -f 3fd-config.json ]; then
    install -m 0644 3fd-config.json "${STAGE}/usr/share/linux-3-finger-drag/3fd-config.json"
fi

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: linux-3-finger-drag
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: libc6
Maintainer: APT Repo Maintainer <maintainer@example.com>
Homepage: https://github.com/lmr97/linux-3-finger-drag
Description: macOS-style three-finger drag for Linux touchpads
 Rust-based evdev/uinput daemon enabling smooth three-finger touchpad dragging
 on Linux (works on both X11 and Wayland).
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e

if [ "$1" = "configure" ]; then
    if command -v udevadm >/dev/null 2>&1; then
        udevadm control --reload-rules || true
        udevadm trigger --name-match=uinput || true
    fi
    modprobe uinput 2>/dev/null || true

    echo ""
    echo "[linux-3-finger-drag] Installed!"
    echo "  1. Add your user to the 'input' group (then re-login):"
    echo "       sudo gpasswd -a \$USER input"
    echo "  2. (Optional) Copy default config:"
    echo "       mkdir -p ~/.config/linux-3-finger-drag"
    echo "       cp /usr/share/linux-3-finger-drag/3fd-config.json ~/.config/linux-3-finger-drag/"
    echo "  3. Enable and start the user service:"
    echo "       systemctl --user enable --now three-finger-drag.service"
    echo ""
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/linux-3-finger-drag_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
popd > /dev/null

echo "==> Built ${DEB_FILE}"
