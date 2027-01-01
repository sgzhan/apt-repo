#!/usr/bin/env bash
set -euo pipefail

# Package official fzf release binaries (amd64 or arm64) into a .deb.
# Optional env vars:
#   FZF_REF  - Release tag (e.g. v0.77.0; defaults to latest GitHub release)
#   OUT_DIR  - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) FZF_ARCH="amd64" ;;
    arm64) FZF_ARCH="arm64" ;;
    *)
        echo "ERROR: Unsupported architecture: ${ARCH}" >&2
        exit 1
        ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${FZF_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/junegunn/fzf/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
if [ -z "${TAG}" ]; then
    echo "ERROR: Failed to determine latest junegunn/fzf release tag." >&2
    exit 1
fi

VERSION="${TAG#v}"
TARBALL="fzf-${VERSION}-linux_${FZF_ARCH}.tar.gz"
DOWNLOAD_URL="https://github.com/junegunn/fzf/releases/download/${TAG}/${TARBALL}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${TARBALL}" "${DOWNLOAD_URL}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin"

tar -xzf "${WORK_DIR}/${TARBALL}" -C "${WORK_DIR}"
install -m 0755 "${WORK_DIR}/fzf" "${STAGE}/usr/bin/fzf"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: fzf
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Maintainer: APT Repo Maintainer <maintainer@example.com>
Homepage: https://github.com/junegunn/fzf
Description: General-purpose command-line fuzzy finder
 fzf is an interactive Unix filter for command-line that can be used with any
 list: files, command history, processes, hostnames, bookmarks, git commits, etc.
EOF

DEB_FILE="${OUT_DIR}/fzf_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
