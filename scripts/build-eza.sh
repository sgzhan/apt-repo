#!/usr/bin/env bash
set -euo pipefail

# Package official eza release binaries (amd64 or arm64) + man pages + shell completions into a .deb.
# Optional env vars:
#   EZA_REF  - Release tag (e.g. v0.23.5; defaults to latest GitHub release)
#   OUT_DIR  - Output directory for the .deb file (defaults to build/debs)

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

case "${ARCH}" in
    amd64) EZA_TARGET="x86_64-unknown-linux-gnu" ;;
    arm64) EZA_TARGET="aarch64-unknown-linux-gnu" ;;
    *)
        echo "ERROR: Unsupported architecture: ${ARCH}" >&2
        exit 1
        ;;
esac

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

TAG="${EZA_REF:-}"
if [ -z "${TAG}" ]; then
    TAG="$(curl -fsSL "${AUTH_HEADER[@]}" https://api.github.com/repos/eza-community/eza/releases/latest \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
fi
if [ -z "${TAG}" ]; then
    echo "ERROR: Failed to determine latest eza-community/eza release tag." >&2
    exit 1
fi

VERSION="${TAG#v}"
BASE_URL="https://github.com/eza-community/eza/releases/download/${TAG}"
BIN_TAR="eza_${EZA_TARGET}.tar.gz"

echo "==> Downloading eza ${VERSION} (${ARCH})"
curl -fL --retry 3 --retry-delay 2 -o "${WORK_DIR}/${BIN_TAR}" "${BASE_URL}/${BIN_TAR}"

STAGE="${WORK_DIR}/stage"
mkdir -p "${STAGE}/DEBIAN" "${STAGE}/usr/bin"

tar -xzf "${WORK_DIR}/${BIN_TAR}" -C "${WORK_DIR}"
EZA_BIN="$(find "${WORK_DIR}" -maxdepth 3 -type f -name eza | head -n1)"
if [ -z "${EZA_BIN}" ]; then
    echo "ERROR: Could not locate eza binary in ${BIN_TAR}" >&2
    exit 1
fi
install -m 0755 "${EZA_BIN}" "${STAGE}/usr/bin/eza"

# Optional: bundle man pages if available in release
if curl -fL --retry 2 -o "${WORK_DIR}/man.tar.gz" "${BASE_URL}/man-${VERSION}.tar.gz" 2>/dev/null; then
    mkdir -p "${WORK_DIR}/man"
    tar -xzf "${WORK_DIR}/man.tar.gz" -C "${WORK_DIR}/man"
    for sec in 1 5; do
        while IFS= read -r -d '' mp; do
            mkdir -p "${STAGE}/usr/share/man/man${sec}"
            gzip -9 -c "${mp}" > "${STAGE}/usr/share/man/man${sec}/$(basename "${mp}").gz"
        done < <(find "${WORK_DIR}/man" -type f -name "*.${sec}" -print0)
    done
fi

# Optional: bundle shell completions if available in release
if curl -fL --retry 2 -o "${WORK_DIR}/completions.tar.gz" "${BASE_URL}/completions-${VERSION}.tar.gz" 2>/dev/null; then
    mkdir -p "${WORK_DIR}/comp"
    tar -xzf "${WORK_DIR}/completions.tar.gz" -C "${WORK_DIR}/comp"
    BASH_COMP="$(find "${WORK_DIR}/comp" -type f -path '*/bash/eza' | head -n1 || true)"
    ZSH_COMP="$(find "${WORK_DIR}/comp" -type f -path '*/zsh/_eza' | head -n1 || true)"
    FISH_COMP="$(find "${WORK_DIR}/comp" -type f -path '*/fish/eza.fish' | head -n1 || true)"
    if [ -n "${BASH_COMP}" ]; then
        mkdir -p "${STAGE}/usr/share/bash-completion/completions"
        install -m 0644 "${BASH_COMP}" "${STAGE}/usr/share/bash-completion/completions/eza"
    fi
    if [ -n "${ZSH_COMP}" ]; then
        mkdir -p "${STAGE}/usr/share/zsh/vendor-completions"
        install -m 0644 "${ZSH_COMP}" "${STAGE}/usr/share/zsh/vendor-completions/_eza"
    fi
    if [ -n "${FISH_COMP}" ]; then
        mkdir -p "${STAGE}/usr/share/fish/vendor_completions.d"
        install -m 0644 "${FISH_COMP}" "${STAGE}/usr/share/fish/vendor_completions.d/eza.fish"
    fi
fi

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: eza
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: libc6
Maintainer: APT Repo Maintainer <maintainer@example.com>
Homepage: https://eza.rocks/
Description: Modern, maintained replacement for ls
 eza is a modern alternative for the venerable file-listing command-line
 program ls that ships with Unix and Linux operating systems, giving it more
 features and better defaults.
EOF

DEB_FILE="${OUT_DIR}/eza_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
echo "==> Built ${DEB_FILE}"
