#!/usr/bin/env bash
set -euo pipefail

# Build a .deb package for kovidgoyal/kitty (amd64 or arm64).
# Uses kitty's official self-contained release binary archive (.txz) so the
# resulting .deb works across Debian 12/13 and Ubuntu 22.04/24.04/26.04 without
# Python/HarfBuzz/OpenSSL ABI conflicts.
#
# Optional env vars:
#   KITTY_REF  - Release tag (e.g. v0.40.1; defaults to latest GitHub release)
#   OUT_DIR    - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) KITTY_ARCH="x86_64" ;;
    arm64) KITTY_ARCH="arm64" ;;
    *)
        echo "ERROR: Unsupported architecture: ${ARCH}" >&2
        exit 1
        ;;
esac

TAG="${KITTY_REF:-}"
if [ -z "${TAG}" ]; then
    AUTH_HEADER=()
    [ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/kovidgoyal/kitty/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
if [ -z "${TAG}" ]; then
    echo "ERROR: Failed to determine latest kovidgoyal/kitty release tag." >&2
    exit 1
fi

VERSION="${TAG#v}"
TARBALL="kitty-${VERSION}-${KITTY_ARCH}.txz"
DOWNLOAD_URL="https://github.com/kovidgoyal/kitty/releases/download/${TAG}/${TARBALL}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${TARBALL}" "${DOWNLOAD_URL}"

STAGE="${WORK_DIR}/stage"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/opt/kitty" \
    "${STAGE}/usr/bin" \
    "${STAGE}/usr/share/applications" \
    "${STAGE}/usr/share/icons/hicolor" \
    "${STAGE}/usr/share/terminfo" \
    "${STAGE}/usr/share/man"

echo "==> Extracting ${TARBALL}"
tar -xJf "${WORK_DIR}/${TARBALL}" -C "${STAGE}/opt/kitty"

# Symlink binaries into /usr/bin
ln -sf /opt/kitty/bin/kitty "${STAGE}/usr/bin/kitty"
ln -sf /opt/kitty/bin/kitten "${STAGE}/usr/bin/kitten"

# Install icons, terminfo, and man pages into standard /usr/share locations
if [ -d "${STAGE}/opt/kitty/share/icons/hicolor" ]; then
    cp -a "${STAGE}/opt/kitty/share/icons/hicolor/." "${STAGE}/usr/share/icons/hicolor/"
fi
if [ -d "${STAGE}/opt/kitty/share/terminfo" ]; then
    cp -a "${STAGE}/opt/kitty/share/terminfo/." "${STAGE}/usr/share/terminfo/"
fi
if [ -d "${STAGE}/opt/kitty/share/man" ]; then
    cp -a "${STAGE}/opt/kitty/share/man/." "${STAGE}/usr/share/man/"
fi

# Install and patch .desktop files so Exec/Icon point to standard system paths
if [ -d "${STAGE}/opt/kitty/share/applications" ]; then
    for desktop in "${STAGE}/opt/kitty/share/applications/"*.desktop; do
        [ -f "${desktop}" ] || continue
        base="$(basename "${desktop}")"
        sed \
            -e 's|^Icon=kitty|Icon=/usr/share/icons/hicolor/256x256/apps/kitty.png|g' \
            -e 's|^Exec=kitty|Exec=/usr/bin/kitty|g' \
            -e 's|^TryExec=kitty|TryExec=/usr/bin/kitty|g' \
            "${desktop}" > "${STAGE}/usr/share/applications/${base}"
        chmod 0644 "${STAGE}/usr/share/applications/${base}"
    done
fi

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: kitty
Version: ${VERSION}
Section: x11
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: libc6, libgl1, libx11-6, libdbus-1-3, libfontconfig1
Provides: x-terminal-emulator
Conflicts: kitty-terminfo
Replaces: kitty-terminfo
Maintainer: APT Repo Maintainer <maintainer@example.com>
Homepage: https://sw.kovidgoyal.net/kitty/
Description: Fast, feature-rich, GPU based terminal emulator
 kitty is a cross-platform, fast, feature-rich, GPU based terminal emulator
 supporting graphics, ligatures, tabs, splits, and extensible kittens.
 Packaged from upstream self-contained release binaries for cross-distro compatibility.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e

if [ "$1" = "configure" ]; then
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database -q /usr/share/applications || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/kitty_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"

echo "==> Built ${DEB_FILE}"
