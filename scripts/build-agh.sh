#!/usr/bin/env bash
set -euo pipefail

# Package official AdGuardHome binary (installed as /usr/bin/agh) + harden@agh.service drop-in.
# Optional env vars: AGH_REF, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
UNIT_SRC="${ROOT_DIR}/packages/harden-units/agh/harden@agh.service.d/agh.conf"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) AGH_ARCH="amd64" ;;
    arm64) AGH_ARCH="arm64" ;;
    *) echo "ERROR: Unsupported architecture: ${ARCH}" >&2; exit 1 ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${AGH_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/AdGuardTeam/AdGuardHome/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
VERSION="${TAG#v}"
TARBALL="AdGuardHome_linux_${AGH_ARCH}.tar.gz"
DOWNLOAD_URL="https://github.com/AdGuardTeam/AdGuardHome/releases/download/${TAG}/${TARBALL}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${TARBALL}" "${DOWNLOAD_URL}"
tar -xzf "${WORK_DIR}/${TARBALL}" -C "${WORK_DIR}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin" "${STAGE}/usr/lib/systemd/system/harden@agh.service.d"
install -m 0755 "${WORK_DIR}/AdGuardHome/AdGuardHome" "${STAGE}/usr/bin/agh"
install -m 0644 "${UNIT_SRC}" "${STAGE}/usr/lib/systemd/system/harden@agh.service.d/agh.conf"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: agh
Version: ${VERSION}
Section: net
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/AdGuardTeam/AdGuardHome
Description: AdGuard Home DNS blocker with harden@agh.service drop-in
 Packaged from official AdGuardTeam/AdGuardHome release binaries as /usr/bin/agh,
 configured to run under harden@agh.service.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ] && [ -d /run/systemd/system ]; then
    systemctl daemon-reload || true
    if systemctl is-active --quiet harden@agh.service; then
        systemctl restart harden@agh.service || true
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/agh_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
