#!/usr/bin/env bash
set -euo pipefail

# Package personal /etc/my/* and /etc/profile.d/zz_my.sh configuration files into
# an Architecture: all .deb package (`my-env`).
#
# Versioning:
#   Automatically derived from git commit count & last commit timestamp touching
#   packages/my-env/ (e.g. 1.0.<count>+<YYYYMMDD>.<HHMMSS>), so every push that
#   modifies packages/my-env/ produces a strictly higher Debian version for
#   `apt upgrade`, while unrelated weekly rebuilds keep the version stable.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_DIR="${ROOT_DIR}/packages/my-env"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

if [ ! -d "${SRC_DIR}/etc" ]; then
    echo "ERROR: ${SRC_DIR}/etc not found" >&2
    exit 1
fi

if [ -n "${MY_ENV_VERSION:-}" ]; then
    VERSION="${MY_ENV_VERSION#v}"
elif git -C "${ROOT_DIR}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    COMMIT_COUNT="$(git -C "${ROOT_DIR}" rev-list --count HEAD -- packages/my-env 2>/dev/null || echo 1)"
    COMMIT_TS="$(git -C "${ROOT_DIR}" log -1 --format=%cd --date=format:%Y%m%d.%H%M%S -- packages/my-env 2>/dev/null || date -u +%Y%m%d.%H%M%S)"
    [ "${COMMIT_COUNT}" -eq 0 ] && COMMIT_COUNT=1
    [ -z "${COMMIT_TS}" ] && COMMIT_TS="$(date -u +%Y%m%d.%H%M%S)"
    VERSION="1.0.${COMMIT_COUNT}+${COMMIT_TS}"
else
    VERSION="1.0.0+$(date -u +%Y%m%d.%H%M%S)"
fi

echo "==> Building my-env ${VERSION} (all)"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN"
cp -a "${SRC_DIR}/etc" "${STAGE}/etc"

# Normalize permissions: directories 0755, config files 0644
find "${STAGE}/etc" -type d -exec chmod 0755 {} +
find "${STAGE}/etc" -type f -exec chmod 0644 {} +

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: my-env
Version: ${VERSION}
Section: misc
Priority: optional
Architecture: all
Installed-Size: ${INSTALLED_SIZE}
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://github.com/sgzhan/apt-repo
Description: Personal shell, tmux, and vim configuration (/etc/my & /etc/profile.d/zz_my.sh)
 Installs /etc/my/{bashrc,tmux.conf,vimrc} and /etc/profile.d/zz_my.sh.
 Managed via Git so updates roll out cleanly through apt upgrade.
EOF

DEB_FILE="${OUT_DIR}/my-env_${VERSION}_all.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
