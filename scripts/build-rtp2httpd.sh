#!/usr/bin/env bash
set -euo pipefail

# Package official stackia/rtp2httpd static binary + harden@rtp2httpd.service drop-in.
# Optional env vars: RTP2HTTPD_REF, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
UNIT_SRC="${ROOT_DIR}/packages/harden-units/rtp2httpd/harden@rtp2httpd.service.d/rtp2httpd.conf"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) BIN_ARCH="x86_64" ;;
    arm64) BIN_ARCH="aarch64" ;;
    *) echo "ERROR: Unsupported architecture: ${ARCH}" >&2; exit 1 ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${RTP2HTTPD_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/stackia/rtp2httpd/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
VERSION="${TAG#v}"
ASSET="rtp2httpd-${VERSION}-${BIN_ARCH}"
DOWNLOAD_URL="https://github.com/stackia/rtp2httpd/releases/download/${TAG}/${ASSET}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/rtp2httpd" "${DOWNLOAD_URL}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin" "${STAGE}/usr/lib/systemd/system/harden@rtp2httpd.service.d"
install -m 0755 "${WORK_DIR}/rtp2httpd" "${STAGE}/usr/bin/rtp2httpd"
install -m 0644 "${UNIT_SRC}" "${STAGE}/usr/lib/systemd/system/harden@rtp2httpd.service.d/rtp2httpd.conf"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: rtp2httpd
Version: ${VERSION}
Section: net
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/stackia/rtp2httpd
Description: Multicast RTP/RTSP/HLS to HTTP unicast proxy with harden@rtp2httpd.service
 Packaged from official stackia/rtp2httpd static release binaries, configured
 to run under harden@rtp2httpd.service.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    getent group nginx >/dev/null 2>&1 || groupadd -r nginx || true
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet harden@rtp2httpd.service; then
            systemctl restart harden@rtp2httpd.service || true
        fi
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/rtp2httpd_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
