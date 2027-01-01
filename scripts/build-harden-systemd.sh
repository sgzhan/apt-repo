#!/usr/bin/env bash
set -euo pipefail

# Package the shared hardened systemd template unit (`harden@.service`) as an
# Architecture: all .deb package (`harden-systemd`).

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_DIR="${ROOT_DIR}/packages/harden-systemd"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

if git -C "${ROOT_DIR}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    COMMIT_COUNT="$(git -C "${ROOT_DIR}" rev-list --count HEAD -- packages/harden-systemd 2>/dev/null || echo 1)"
    COMMIT_TS="$(git -C "${ROOT_DIR}" log -1 --format=%cd --date=format:%Y%m%d.%H%M%S -- packages/harden-systemd 2>/dev/null || date -u +%Y%m%d.%H%M%S)"
    [ "${COMMIT_COUNT}" -eq 0 ] && COMMIT_COUNT=1
    [ -z "${COMMIT_TS}" ] && COMMIT_TS="$(date -u +%Y%m%d.%H%M%S)"
    VERSION="1.0.${COMMIT_COUNT}+${COMMIT_TS}"
else
    VERSION="1.0.0+$(date -u +%Y%m%d.%H%M%S)"
fi

echo "==> Building harden-systemd ${VERSION} (all)"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/lib/systemd/system"
install -m 0644 \
    "${SRC_DIR}/usr/lib/systemd/system/harden@.service" \
    "${STAGE}/usr/lib/systemd/system/harden@.service"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: harden-systemd
Version: ${VERSION}
Section: admin
Priority: optional
Architecture: all
Installed-Size: ${INSTALLED_SIZE}
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/sgzhan/apt-repo
Description: Hardened systemd template unit (harden@.service)
 Provides /usr/lib/systemd/system/harden@.service with strict sandboxing,
 capability bounding, and automatic state/runtime/cache/log directories.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ] && [ -d /run/systemd/system ]; then
    systemctl daemon-reload || true
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/harden-systemd_${VERSION}_all.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
