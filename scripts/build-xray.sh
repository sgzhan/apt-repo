#!/usr/bin/env bash
set -euo pipefail

# Package official XTLS/Xray-core binary + harden@xray.service drop-in (amd64 or arm64).
# Optional env vars: XRAY_REF, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
UNIT_SRC="${ROOT_DIR}/packages/harden-units/xray/harden@xray.service.d/xray.conf"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) ASSET="Xray-linux-64.zip" ;;
    arm64) ASSET="Xray-linux-arm64-v8a.zip" ;;
    *) echo "ERROR: Unsupported architecture: ${ARCH}" >&2; exit 1 ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${XRAY_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/XTLS/Xray-core/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
VERSION="${TAG#v}"

DOWNLOAD_URL="https://github.com/XTLS/Xray-core/releases/download/${TAG}/${ASSET}"
echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${ASSET}" "${DOWNLOAD_URL}"
unzip -q "${WORK_DIR}/${ASSET}" xray -d "${WORK_DIR}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin" "${STAGE}/usr/lib/systemd/system/harden@xray.service.d"
install -m 0755 "${WORK_DIR}/xray" "${STAGE}/usr/bin/xray"
install -m 0644 "${UNIT_SRC}" "${STAGE}/usr/lib/systemd/system/harden@xray.service.d/xray.conf"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: xray
Version: ${VERSION}
Section: net
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/XTLS/Xray-core
Description: Xray-core proxy platform with harden@xray.service drop-in
 Packaged from official XTLS/Xray-core release binaries, configured to run
 under harden@xray.service with /etc/xray as config and asset directory.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    getent group nginx >/dev/null 2>&1 || groupadd -r nginx || true
    getent passwd nginx >/dev/null 2>&1 || useradd -r -g nginx -s /usr/sbin/nologin -d /nonexistent nginx || true
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet harden@xray.service; then
            systemctl restart harden@xray.service || true
        fi
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/xray_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
