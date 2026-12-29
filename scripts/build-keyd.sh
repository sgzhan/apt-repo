#!/usr/bin/env bash
set -euo pipefail

# Build a .deb package for rvaiya/keyd on the current architecture (amd64 or arm64).
# Optional env vars:
#   KEYD_REF  - Git tag/branch/commit to build (defaults to latest release tag, else master)
#   OUT_DIR   - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

REPO_URL="https://github.com/rvaiya/keyd.git"
REF="${KEYD_REF:-}"

if [ -z "${REF}" ]; then
    AUTH_HEADER=()
    [ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")
    REF="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/rvaiya/keyd/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1 || true)"
fi
if [ -z "${REF}" ]; then
    REF="master"
fi

echo "==> Cloning rvaiya/keyd (${REF}) for ${ARCH}"
git clone --depth 1 --branch "${REF}" "${REPO_URL}" "${WORK_DIR}/src"

pushd "${WORK_DIR}/src" > /dev/null
SHORT_SHA="$(git rev-parse --short HEAD)"
COMMIT_DATE="$(git show -s --format=%cd --date=format:%Y%m%d HEAD)"

if [[ "${REF}" =~ ^v?[0-9] ]]; then
    VERSION="${REF#v}"
else
    VERSION="0.0.0+git.${COMMIT_DATE}.${SHORT_SHA}"
fi
# Sanitize version for Debian policy
VERSION="$(echo "${VERSION}" | sed 's/[^A-Za-z0-9.+~:-]/./g')"

echo "==> Building keyd ${VERSION} (${ARCH})"
HOST_ARCH="$(dpkg --print-architecture)"
MAKE_ARGS=(-j"$(nproc)" PREFIX=/usr)
if [ "${ARCH}" != "${HOST_ARCH}" ]; then
    case "${ARCH}" in
        arm64) MAKE_ARGS+=(CC=aarch64-linux-gnu-gcc) ;;
        amd64) MAKE_ARGS+=(CC=x86_64-linux-gnu-gcc) ;;
        *) echo "ERROR: Unsupported cross-compile arch: ${ARCH}" >&2; exit 1 ;;
    esac
fi
make "${MAKE_ARGS[@]}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN"

# FORCE_SYSTEMD=1 ensures systemd unit and sysusers.d files are staged even in container runners
make PREFIX=/usr FORCE_SYSTEMD=1 DESTDIR="${STAGE}" install

# Ensure keyd config directory exists in the package
mkdir -p "${STAGE}/etc/keyd"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: keyd
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: libc6
Maintainer: APT Repo Maintainer <maintainer@example.com>
Homepage: https://github.com/rvaiya/keyd
Description: A key remapping daemon for Linux
 keyd provides a flexible system wide daemon which remaps keys using kernel
 level input primitives (evdev, uinput).
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e

if [ "$1" = "configure" ]; then
    if command -v systemd-sysusers >/dev/null 2>&1; then
        systemd-sysusers keyd.conf || true
    elif ! getent group keyd >/dev/null 2>&1; then
        groupadd -r keyd || true
    fi

    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet keyd.service; then
            systemctl restart keyd.service || true
        fi
    fi
fi
EOF

cat > "${STAGE}/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e

if [ "$1" = "remove" ] && [ -d /run/systemd/system ]; then
    systemctl stop keyd.service || true
    systemctl disable keyd.service || true
fi
EOF

chmod 0755 "${STAGE}/DEBIAN/postinst" "${STAGE}/DEBIAN/prerm"

DEB_FILE="${OUT_DIR}/keyd_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
popd > /dev/null

echo "==> Built ${DEB_FILE}"
