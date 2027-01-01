#!/usr/bin/env bash
set -euo pipefail

# Package official jeessy2/ddns-go binary (installed as /usr/bin/ddnsgo) + harden@ddnsgo.service drop-in.
# Optional env vars: DDNSGO_REF, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
UNIT_SRC="${ROOT_DIR}/packages/harden-units/ddnsgo/harden@ddnsgo.service.d/ddnsgo.conf"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) GO_ARCH="x86_64" ;;
    arm64) GO_ARCH="arm64" ;;
    *) echo "ERROR: Unsupported architecture: ${ARCH}" >&2; exit 1 ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${DDNSGO_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/jeessy2/ddns-go/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
VERSION="${TAG#v}"
TARBALL="ddns-go_${VERSION}_linux_${GO_ARCH}.tar.gz"
DOWNLOAD_URL="https://github.com/jeessy2/ddns-go/releases/download/${TAG}/${TARBALL}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${TARBALL}" "${DOWNLOAD_URL}"
tar -xzf "${WORK_DIR}/${TARBALL}" -C "${WORK_DIR}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin" "${STAGE}/usr/lib/systemd/system/harden@ddnsgo.service.d"
install -m 0755 "${WORK_DIR}/ddns-go" "${STAGE}/usr/bin/ddnsgo"
install -m 0644 "${UNIT_SRC}" "${STAGE}/usr/lib/systemd/system/harden@ddnsgo.service.d/ddnsgo.conf"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: ddnsgo
Version: ${VERSION}
Section: net
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/jeessy2/ddns-go
Description: Simple and easy to use DDNS daemon with harden@ddnsgo.service drop-in
 Packaged from official jeessy2/ddns-go release binaries as /usr/bin/ddnsgo,
 configured to run under harden@ddnsgo.service.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    getent group nginx >/dev/null 2>&1 || groupadd -r nginx || true
    getent passwd nginx >/dev/null 2>&1 || useradd -r -g nginx -s /usr/sbin/nologin -d /nonexistent nginx || true
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet harden@ddnsgo.service; then
            systemctl restart harden@ddnsgo.service || true
        fi
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/ddnsgo_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
