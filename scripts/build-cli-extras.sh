#!/usr/bin/env bash
set -euo pipefail

# Package 13 modern CLI & ops tools (amd64 + arm64) from official GitHub Releases:
#   doggo, fd, bat, ripgrep, zoxide, git-delta, yq, jq, duf, dust, lazydocker, lazygit, btop
#
# Usage: bash scripts/build-cli-extras.sh [amd64|arm64]
# If no arch argument is passed, builds both amd64 and arm64.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
mkdir -p "${OUT_DIR}"

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

latest_tag() {
    local repo="$1"
    curl -fsSL "${AUTH_HEADER[@]}" "https://api.github.com/repos/${repo}/releases/latest" \
        | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1
}

download() {
    local url="$1"
    local dest="$2"
    echo "    GET ${url}"
    curl -fL --retry 3 --retry-delay 2 -o "${dest}" "${url}"
}

# Build a .deb from a staged directory containing usr/...
pack_deb() {
    local stage="$1"
    local pkg="$2"
    local ver="$3"
    local arch="$4"
    local homepage="$5"
    local desc="$6"
    local extra_fields="${7:-}"

    mkdir -p "${stage}/DEBIAN"
    local size
    size="$(du -sk "${stage}" | awk '{print $1}')"

    cat > "${stage}/DEBIAN/control" <<EOF
Package: ${pkg}
Version: ${ver}
Section: utils
Priority: optional
Architecture: ${arch}
Installed-Size: ${size}
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: ${homepage}
${extra_fields:+${extra_fields}
}Description: ${desc}
EOF
    # Remove any blank lines accidentally introduced by empty extra_fields
    sed -i '/^$/d' "${stage}/DEBIAN/control"

    local out="${OUT_DIR}/${pkg}_${ver}_${arch}.deb"
    dpkg-deb --root-owner-group --build "${stage}" "${out}" >/dev/null
    echo "    -> Built $(basename "${out}")"
}

# Helper to install man pages & shell completions if present in extracted tree
install_extras() {
    local search_dir="$1"
    local stage="$2"
    local bin_name="$3"

    while IFS= read -r -d '' mp; do
        mkdir -p "${stage}/usr/share/man/man1"
        gzip -9 -c "${mp}" > "${stage}/usr/share/man/man1/$(basename "${mp}").gz"
    done < <(find "${search_dir}" -type f -name "*.1" -print0 2>/dev/null)

    local bash_c zsh_c fish_c
    bash_c="$(find "${search_dir}" -type f \( -name "${bin_name}.bash" -o -path "*/bash/${bin_name}" \) | head -n1 || true)"
    zsh_c="$(find "${search_dir}" -type f \( -name "_${bin_name}" -o -name "${bin_name}.zsh" \) | head -n1 || true)"
    fish_c="$(find "${search_dir}" -type f -name "${bin_name}.fish" | head -n1 || true)"

    if [ -n "${bash_c}" ]; then
        mkdir -p "${stage}/usr/share/bash-completion/completions"
        install -m 0644 "${bash_c}" "${stage}/usr/share/bash-completion/completions/${bin_name}"
    fi
    if [ -n "${zsh_c}" ]; then
        mkdir -p "${stage}/usr/share/zsh/vendor-completions"
        install -m 0644 "${zsh_c}" "${stage}/usr/share/zsh/vendor-completions/_${bin_name}"
    fi
    if [ -n "${fish_c}" ]; then
        mkdir -p "${stage}/usr/share/fish/vendor_completions.d"
        install -m 0644 "${fish_c}" "${stage}/usr/share/fish/vendor_completions.d/${bin_name}.fish"
    fi
}

# Fetch an upstream .deb and rename to canonical Debian filename (*_<arch>.deb)
fetch_canonical_deb() {
    local url="$1"
    local tmp
    tmp="$(mktemp)"
    download "${url}" "${tmp}"
    local p v a
    p="$(dpkg-deb -f "${tmp}" Package)"
    v="$(dpkg-deb -f "${tmp}" Version)"
    a="$(dpkg-deb -f "${tmp}" Architecture)"
    mv "${tmp}" "${OUT_DIR}/${p}_${v}_${a}.deb"
    echo "    -> Ready ${p}_${v}_${a}.deb"
}

build_for_arch() {
    local arch="$1"
    local x86_or_arm64 x86_or_aarch64
    case "${arch}" in
        amd64) x86_or_arm64="x86_64"; x86_or_aarch64="x86_64" ;;
        arm64) x86_or_arm64="arm64";  x86_or_aarch64="aarch64" ;;
        *) echo "ERROR: Unsupported arch ${arch}" >&2; exit 1 ;;
    esac

    local work
    work="$(mktemp -d)"
    trap 'rm -rf "${work}"' RETURN

    # 1. doggo
    echo "==> [doggo] (${arch})"
    local tag ver stage
    tag="$(latest_tag mr-karan/doggo)"; ver="${tag#v}"
    download "https://github.com/mr-karan/doggo/releases/download/${tag}/doggo-linux-${x86_or_aarch64}.tar.gz" "${work}/doggo.tgz"
    mkdir -p "${work}/doggo" "${work}/doggo-stage/usr/bin"
    tar -xzf "${work}/doggo.tgz" -C "${work}/doggo"
    install -m 0755 "$(find "${work}/doggo" -type f -name doggo | head -n1)" "${work}/doggo-stage/usr/bin/doggo"
    pack_deb "${work}/doggo-stage" "doggo" "${ver}" "${arch}" "https://doggo.mrkaran.dev/" "Command-line DNS client for humans (DoH/DoT/DoQ)"

    # 2. fd (musl static)
    echo "==> [fd] (${arch})"
    tag="$(latest_tag sharkdp/fd)"; ver="${tag#v}"
    download "https://github.com/sharkdp/fd/releases/download/${tag}/fd-${tag}-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/fd.tgz"
    mkdir -p "${work}/fd" "${work}/fd-stage/usr/bin"
    tar -xzf "${work}/fd.tgz" -C "${work}/fd"
    install -m 0755 "$(find "${work}/fd" -type f -name fd | head -n1)" "${work}/fd-stage/usr/bin/fd"
    install_extras "${work}/fd" "${work}/fd-stage" "fd"
    pack_deb "${work}/fd-stage" "fd" "${ver}" "${arch}" "https://github.com/sharkdp/fd" "Simple, fast and user-friendly alternative to find" "Provides: fd-find"

    # 3. bat (musl static)
    echo "==> [bat] (${arch})"
    tag="$(latest_tag sharkdp/bat)"; ver="${tag#v}"
    download "https://github.com/sharkdp/bat/releases/download/${tag}/bat-${tag}-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/bat.tgz"
    mkdir -p "${work}/bat" "${work}/bat-stage/usr/bin"
    tar -xzf "${work}/bat.tgz" -C "${work}/bat"
    install -m 0755 "$(find "${work}/bat" -type f -name bat | head -n1)" "${work}/bat-stage/usr/bin/bat"
    install_extras "${work}/bat" "${work}/bat-stage" "bat"
    pack_deb "${work}/bat-stage" "bat" "${ver}" "${arch}" "https://github.com/sharkdp/bat" "A cat(1) clone with syntax highlighting and Git integration"

    # 4. ripgrep (musl static)
    echo "==> [ripgrep] (${arch})"
    tag="$(latest_tag BurntSushi/ripgrep)"; ver="${tag#v}"
    download "https://github.com/BurntSushi/ripgrep/releases/download/${tag}/ripgrep-${ver}-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/rg.tgz"
    mkdir -p "${work}/rg" "${work}/rg-stage/usr/bin"
    tar -xzf "${work}/rg.tgz" -C "${work}/rg"
    install -m 0755 "$(find "${work}/rg" -type f -name rg | head -n1)" "${work}/rg-stage/usr/bin/rg"
    install_extras "${work}/rg" "${work}/rg-stage" "rg"
    pack_deb "${work}/rg-stage" "ripgrep" "${ver}" "${arch}" "https://github.com/BurntSushi/ripgrep" "Recursively searches directories for a regex pattern"

    # 5. zoxide (musl static)
    echo "==> [zoxide] (${arch})"
    tag="$(latest_tag ajeetdsouza/zoxide)"; ver="${tag#v}"
    download "https://github.com/ajeetdsouza/zoxide/releases/download/${tag}/zoxide-${ver}-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/zoxide.tgz"
    mkdir -p "${work}/zoxide" "${work}/zoxide-stage/usr/bin"
    tar -xzf "${work}/zoxide.tgz" -C "${work}/zoxide"
    install -m 0755 "$(find "${work}/zoxide" -type f -name zoxide | head -n1)" "${work}/zoxide-stage/usr/bin/zoxide"
    install_extras "${work}/zoxide" "${work}/zoxide-stage" "zoxide"
    pack_deb "${work}/zoxide-stage" "zoxide" "${ver}" "${arch}" "https://github.com/ajeetdsouza/zoxide" "A smarter cd command for your terminal"

    # 6. git-delta (official .deb)
    echo "==> [git-delta] (${arch})"
    tag="$(latest_tag dandavison/delta)"; ver="${tag#v}"
    fetch_canonical_deb "https://github.com/dandavison/delta/releases/download/${tag}/git-delta_${ver}_${arch}.deb"

    # 7. yq (static Go binary)
    echo "==> [yq] (${arch})"
    tag="$(latest_tag mikefarah/yq)"; ver="${tag#v}"
    mkdir -p "${work}/yq-stage/usr/bin"
    download "https://github.com/mikefarah/yq/releases/download/${tag}/yq_linux_${arch}" "${work}/yq-stage/usr/bin/yq"
    chmod 0755 "${work}/yq-stage/usr/bin/yq"
    pack_deb "${work}/yq-stage" "yq" "${ver}" "${arch}" "https://github.com/mikefarah/yq" "Portable command-line YAML, JSON, XML, CSV, TOML processor"

    # 8. jq (static binary)
    echo "==> [jq] (${arch})"
    tag="$(latest_tag jqlang/jq)"; ver="${tag#jq-}"; ver="${ver#v}"
    mkdir -p "${work}/jq-stage/usr/bin"
    download "https://github.com/jqlang/jq/releases/download/${tag}/jq-linux-${arch}" "${work}/jq-stage/usr/bin/jq"
    chmod 0755 "${work}/jq-stage/usr/bin/jq"
    pack_deb "${work}/jq-stage" "jq" "${ver}" "${arch}" "https://jqlang.org/" "Lightweight and flexible command-line JSON processor"

    # 9. duf (official .deb)
    echo "==> [duf] (${arch})"
    tag="$(latest_tag muesli/duf)"; ver="${tag#v}"
    fetch_canonical_deb "https://github.com/muesli/duf/releases/download/${tag}/duf_${ver}_linux_${arch}.deb"

    # 10. dust (musl static)
    echo "==> [dust] (${arch})"
    tag="$(latest_tag bootandy/dust)"; ver="${tag#v}"
    download "https://github.com/bootandy/dust/releases/download/${tag}/dust-${tag}-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/dust.tgz"
    mkdir -p "${work}/dust" "${work}/dust-stage/usr/bin"
    tar -xzf "${work}/dust.tgz" -C "${work}/dust"
    install -m 0755 "$(find "${work}/dust" -type f -name dust | head -n1)" "${work}/dust-stage/usr/bin/dust"
    pack_deb "${work}/dust-stage" "dust" "${ver}" "${arch}" "https://github.com/bootandy/dust" "A more intuitive version of du in rust" "Provides: du-dust"

    # 11. lazydocker (static Go binary)
    echo "==> [lazydocker] (${arch})"
    tag="$(latest_tag jesseduffield/lazydocker)"; ver="${tag#v}"
    download "https://github.com/jesseduffield/lazydocker/releases/download/${tag}/lazydocker_${ver}_Linux_${x86_or_arm64}.tar.gz" "${work}/lazydocker.tgz"
    mkdir -p "${work}/lazydocker" "${work}/lazydocker-stage/usr/bin"
    tar -xzf "${work}/lazydocker.tgz" -C "${work}/lazydocker"
    install -m 0755 "$(find "${work}/lazydocker" -type f -name lazydocker | head -n1)" "${work}/lazydocker-stage/usr/bin/lazydocker"
    pack_deb "${work}/lazydocker-stage" "lazydocker" "${ver}" "${arch}" "https://github.com/jesseduffield/lazydocker" "Simple terminal UI for docker and docker-compose"

    # 12. lazygit (static Go binary)
    echo "==> [lazygit] (${arch})"
    tag="$(latest_tag jesseduffield/lazygit)"; ver="${tag#v}"
    download "https://github.com/jesseduffield/lazygit/releases/download/${tag}/lazygit_${ver}_linux_${x86_or_arm64}.tar.gz" "${work}/lazygit.tgz"
    mkdir -p "${work}/lazygit" "${work}/lazygit-stage/usr/bin"
    tar -xzf "${work}/lazygit.tgz" -C "${work}/lazygit"
    install -m 0755 "$(find "${work}/lazygit" -type f -name lazygit | head -n1)" "${work}/lazygit-stage/usr/bin/lazygit"
    pack_deb "${work}/lazygit-stage" "lazygit" "${ver}" "${arch}" "https://github.com/jesseduffield/lazygit" "Simple terminal UI for git commands"

    # 13. btop (musl static + themes)
    echo "==> [btop] (${arch})"
    tag="$(latest_tag aristocratos/btop)"; ver="${tag#v}"
    download "https://github.com/aristocratos/btop/releases/download/${tag}/btop-${x86_or_aarch64}-unknown-linux-musl.tar.gz" "${work}/btop.tgz"
    mkdir -p "${work}/btop" "${work}/btop-stage/usr/bin"
    tar -xzf "${work}/btop.tgz" -C "${work}/btop"
    install -m 0755 "$(find "${work}/btop" -type f -name btop | head -n1)" "${work}/btop-stage/usr/bin/btop"
    local themes_dir
    themes_dir="$(find "${work}/btop" -type d -name themes | head -n1 || true)"
    if [ -n "${themes_dir}" ]; then
        mkdir -p "${work}/btop-stage/usr/share/btop/themes"
        cp -a "${themes_dir}/." "${work}/btop-stage/usr/share/btop/themes/"
    fi
    pack_deb "${work}/btop-stage" "btop" "${ver}" "${arch}" "https://github.com/aristocratos/btop" "A monitor of system resources"
}

if [ $# -gt 0 ]; then
    build_for_arch "$1"
else
    build_for_arch amd64
    build_for_arch arm64
fi
