#!/usr/bin/env bash
set -euo pipefail

# Package China IP list (nftables) & China domain acceleration (AdGuard Home)
# updater scripts and optional systemd timers as an Architecture: all .deb
# package (`china-rules`).

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_DIR="${ROOT_DIR}/packages/china-rules"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

if [ -n "${CHINA_RULES_VERSION:-}" ]; then
    VERSION="${CHINA_RULES_VERSION#v}"
elif git -C "${ROOT_DIR}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    COMMIT_COUNT="$(git -C "${ROOT_DIR}" rev-list --count HEAD -- packages/china-rules 2>/dev/null || echo 1)"
    COMMIT_TS="$(git -C "${ROOT_DIR}" log -1 --format=%cd --date=format:%Y%m%d.%H%M%S -- packages/china-rules 2>/dev/null || date -u +%Y%m%d.%H%M%S)"
    [ "${COMMIT_COUNT}" -eq 0 ] && COMMIT_COUNT=1
    [ -z "${COMMIT_TS}" ] && COMMIT_TS="$(date -u +%Y%m%d.%H%M%S)"
    VERSION="1.0.${COMMIT_COUNT}+${COMMIT_TS}"
else
    VERSION="1.0.0+$(date -u +%Y%m%d.%H%M%S)"
fi

echo "==> Building china-rules ${VERSION} (all)"

STAGE="${WORK_DIR}/stage"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/bin" \
    "${STAGE}/etc/default" \
    "${STAGE}/usr/lib/systemd/system"

install -m 0755 "${SRC_DIR}/usr/bin/upgrade_china_iplist" "${STAGE}/usr/bin/upgrade_china_iplist"
install -m 0755 "${SRC_DIR}/usr/bin/upgrade_china_domains" "${STAGE}/usr/bin/upgrade_china_domains"
install -m 0644 "${SRC_DIR}/etc/default/upgrade_china_iplist" "${STAGE}/etc/default/upgrade_china_iplist"
install -m 0644 "${SRC_DIR}/etc/default/upgrade_china_domains" "${STAGE}/etc/default/upgrade_china_domains"

for unit in \
    upgrade-china-iplist.service \
    upgrade-china-iplist.timer \
    upgrade-china-domains.service \
    upgrade-china-domains.timer; do
    install -m 0644 \
        "${SRC_DIR}/usr/lib/systemd/system/${unit}" \
        "${STAGE}/usr/lib/systemd/system/${unit}"
done

# Strip any accidental CRLF line endings
find "${STAGE}/usr" "${STAGE}/etc" -type f -exec sed -i 's/\r$//' {} +

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: china-rules
Version: ${VERSION}
Section: net
Priority: optional
Architecture: all
Depends: curl
Suggests: nftables, agh
Installed-Size: ${INSTALLED_SIZE}
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/sgzhan/apt-repo
Description: China IP (nftables) and China domain (AdGuard Home) auto-updater tools
 Provides /usr/bin/upgrade_china_iplist and /usr/bin/upgrade_china_domains along
 with optional systemd timers and /etc/default/* override configs.
 .
 Does not overwrite /etc/nftables.conf, main_*.nft, or per-host AGH upstreams
 (/etc/agh/upstreams.list).
EOF

cat > "${STAGE}/DEBIAN/conffiles" <<'EOF'
/etc/default/upgrade_china_iplist
/etc/default/upgrade_china_domains
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ] && [ -d /run/systemd/system ]; then
    systemctl daemon-reload || true
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/china-rules_${VERSION}_all.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
