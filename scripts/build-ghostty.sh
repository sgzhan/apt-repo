#!/usr/bin/env bash
set -euo pipefail

# Fetch prebuilt Debian .deb package for Ghostty from mkasberg/ghostty-ubuntu
# (the official community Debian/Ubuntu package repository recommended by Ghostty docs).
#
# Usage: bash scripts/build-ghostty.sh [amd64|arm64]
# Optional env vars:
#   GHOSTTY_REF     - Release tag (e.g. 1.4.0-0-ppa2; defaults to latest release)
#   GHOSTTY_DISTRO  - Target distro suffix (default: trixie; e.g. trixie, forky, 26.04)
#   OUT_DIR         - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
DISTRO="${GHOSTTY_DISTRO:-trixie}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"

mkdir -p "${OUT_DIR}"

AUTH_HEADER=()
if [ -n "${GITHUB_TOKEN:-}" ]; then
    AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")
fi

if [ -n "${GHOSTTY_REF:-}" ]; then
    API_URL="https://api.github.com/repos/mkasberg/ghostty-ubuntu/releases/tags/${GHOSTTY_REF}"
else
    API_URL="https://api.github.com/repos/mkasberg/ghostty-ubuntu/releases/latest"
fi

echo "==> Querying ${API_URL} for arch=${ARCH}, distro=${DISTRO}"
RELEASE_JSON="$(curl -fsSL "${AUTH_HEADER[@]}" "${API_URL}")"

DOWNLOAD_URL="$(printf '%s' "${RELEASE_JSON}" \
    | grep -oE '"browser_download_url":[[:space:]]*"[^"]*_'${ARCH}'_'${DISTRO}'\.deb"' \
    | head -n1 \
    | sed -E 's/.*"([^"]+)"$/\1/')"

if [ -z "${DOWNLOAD_URL}" ]; then
    echo "ERROR: Could not find a .deb asset matching *_${ARCH}_${DISTRO}.deb in mkasberg/ghostty-ubuntu" >&2
    exit 1
fi

FILENAME="$(basename "${DOWNLOAD_URL}")"
DEST_FILE="${OUT_DIR}/${FILENAME}"

echo "==> Downloading ${DOWNLOAD_URL}"
curl -fL --retry 3 --retry-delay 2 -o "${DEST_FILE}" "${DOWNLOAD_URL}"

echo "==> Verifying ${DEST_FILE}"
dpkg-deb --info "${DEST_FILE}" | grep -E '^\s*(Package|Version|Architecture):'

echo "==> Ready: ${DEST_FILE}"
