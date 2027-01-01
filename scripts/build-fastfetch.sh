#!/usr/bin/env bash
set -euo pipefail

# Fetch official fastfetch .deb release packages (amd64 or arm64) and rename to
# canonical Debian filename (*_<arch>.deb) for dpkg-scanpackages.
# Optional env vars:
#   FASTFETCH_REF  - Release tag (e.g. 2.74.0; defaults to latest GitHub release)
#   OUT_DIR        - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) FF_ASSET="fastfetch-linux-amd64.deb" ;;
    arm64) FF_ASSET="fastfetch-linux-aarch64.deb" ;;
    *)
        echo "ERROR: Unsupported architecture: ${ARCH}" >&2
        exit 1
        ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${FASTFETCH_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/fastfetch-cli/fastfetch/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
if [ -z "${TAG}" ]; then
    echo "ERROR: Failed to determine latest fastfetch-cli/fastfetch release tag." >&2
    exit 1
fi

DOWNLOAD_URL="https://github.com/fastfetch-cli/fastfetch/releases/download/${TAG}/${FF_ASSET}"
TMP_FILE="$(mktemp)"
trap 'rm -f "${TMP_FILE}"' EXIT

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${TMP_FILE}" "${DOWNLOAD_URL}"

PKG_VER="$(dpkg-deb -f "${TMP_FILE}" Version)"
PKG_ARCH="$(dpkg-deb -f "${TMP_FILE}" Architecture)"
DEST_FILE="${OUT_DIR}/fastfetch_${PKG_VER}_${PKG_ARCH}.deb"
mv "${TMP_FILE}" "${DEST_FILE}"

echo "==> Verifying ${DEST_FILE}"
dpkg-deb --info "${DEST_FILE}" | grep -E '^\s*(Package|Version|Architecture):'
echo "==> Ready: ${DEST_FILE}"
