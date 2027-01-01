#!/usr/bin/env bash
set -euo pipefail

# Build a self-contained haproxy .deb (OpenSSL 3.5 LTS + PCRE2 + zlib statically linked)
# inside Debian 12 (bookworm) for broad glibc 2.36+ compatibility across Debian 12/13 & Ubuntu 24.04+.
# Bundles harden@haproxy.service.d/haproxy.conf.
#
# Optional env vars: HAPROXY_REF, OPENSSL_VER, PCRE2_VER, ZLIB_VER, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
UNIT_SRC="${ROOT_DIR}/packages/harden-units/haproxy/usr/lib/systemd/system/harden@haproxy.service.d/haproxy.conf"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

# Resolve latest stable HAProxy tag (exclude -dev / -rc)
HAPROXY_REF="${HAPROXY_REF:-}"
if [ -z "${HAPROXY_REF}" ]; then
    HAPROXY_REF="$(curl -fsSL "${AUTH_HEADER[@]}" "https://api.github.com/repos/haproxy/haproxy/tags?per_page=30" \
        | grep -oE '"name":[[:space:]]*"v[0-9]+\.[0-9]+\.[0-9]+"' \
        | head -n1 | sed -E 's/.*"([^"]+)"/\1/')"
fi
HAPROXY_VER="${HAPROXY_REF#v}"

OPENSSL_VER="${OPENSSL_VER:-}"
if [ -z "${OPENSSL_VER}" ]; then
    OPENSSL_VER="$(curl -fsSL "${AUTH_HEADER[@]}" "https://api.github.com/repos/openssl/openssl/releases?per_page=30" \
        | grep -oE '"tag_name":[[:space:]]*"openssl-3\.5\.[0-9]+"' \
        | head -n1 | sed -E 's/.*"openssl-([^"]+)"/\1/' || true)"
fi
OPENSSL_VER="${OPENSSL_VER:-3.5.10}"

PCRE2_VER="${PCRE2_VER:-10.45}"
ZLIB_VER="${ZLIB_VER:-1.3.1}"

DEPS="${WORK_DIR}/deps"
mkdir -p "${DEPS}"

echo "==> Building self-contained haproxy ${HAPROXY_VER} (${ARCH}) with OpenSSL ${OPENSSL_VER}, PCRE2 ${PCRE2_VER}, zlib ${ZLIB_VER}"

pushd "${WORK_DIR}" > /dev/null

# 1. Build static zlib
curl -fL --retry 3 -o "zlib-${ZLIB_VER}.tar.gz" "https://github.com/madler/zlib/releases/download/v${ZLIB_VER}/zlib-${ZLIB_VER}.tar.gz"
tar -xzf "zlib-${ZLIB_VER}.tar.gz"
(
    cd "zlib-${ZLIB_VER}"
    CFLAGS="-O2 -fPIC" ./configure --static --prefix="${DEPS}"
    make -j"$(nproc)" install
)

# 2. Build static PCRE2
curl -fL --retry 3 -o "pcre2-${PCRE2_VER}.tar.gz" "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-${PCRE2_VER}/pcre2-${PCRE2_VER}.tar.gz"
tar -xzf "pcre2-${PCRE2_VER}.tar.gz"
(
    cd "pcre2-${PCRE2_VER}"
    CFLAGS="-O2 -fPIC" ./configure --prefix="${DEPS}" --disable-shared --enable-static --enable-jit --disable-cpp
    make -j"$(nproc)" install
)

# 3. Build static OpenSSL 3.5 LTS
curl -fL --retry 3 -o "openssl-${OPENSSL_VER}.tar.gz" "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz"
tar -xzf "openssl-${OPENSSL_VER}.tar.gz"
(
    cd "openssl-${OPENSSL_VER}"
    ./Configure --prefix="${DEPS}" --libdir=lib no-shared no-tests -fPIC
    make -j"$(nproc)" build_libs
    make install_dev
)

# 4. Clone and build HAProxy
git clone --depth 1 --branch "${HAPROXY_REF}" https://github.com/haproxy/haproxy.git haproxy-src
cd haproxy-src

make -j"$(nproc)" \
    TARGET=linux-glibc \
    USE_OPENSSL=1 \
    SSL_INC="${DEPS}/include" \
    SSL_LIB="${DEPS}/lib" \
    USE_PCRE2=1 \
    USE_PCRE2_STATIC=1 \
    PCRE2_INC="${DEPS}/include" \
    PCRE2_LIB="${DEPS}/lib" \
    USE_ZLIB=1 \
    ZLIB_INC="${DEPS}/include" \
    ZLIB_LIB="${DEPS}/lib" \
    USE_SYSTEMD=1 \
    USE_PROMEX=1 \
    ADDLIB="-ldl -pthread"

strip haproxy

echo "==> Verifying dynamic dependencies of haproxy:"
ldd haproxy

STAGE="${WORK_DIR}/stage"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/sbin" \
    "${STAGE}/etc/haproxy" \
    "${STAGE}/usr/lib/systemd/system/harden@haproxy.service.d"

install -m 0755 haproxy "${STAGE}/usr/sbin/haproxy"
install -m 0644 "${UNIT_SRC}" "${STAGE}/usr/lib/systemd/system/harden@haproxy.service.d/haproxy.conf"

CFG_REV="$(git -C "${ROOT_DIR}" rev-list --count HEAD -- packages/harden-units/haproxy 2>/dev/null || echo 1)"
[ "${CFG_REV}" -eq 0 ] && CFG_REV=1
DEB_VER="${HAPROXY_VER}+harden.${CFG_REV}"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: haproxy
Version: ${DEB_VER}
Section: net
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd, libc6, libsystemd0
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://www.haproxy.org/
Description: Self-contained HAProxy with static OpenSSL/PCRE2/zlib & harden@haproxy
 Compiled with OpenSSL ${OPENSSL_VER}, PCRE2 ${PCRE2_VER}, and zlib ${ZLIB_VER}
 statically linked, systemd notify and Prometheus exporter enabled.
 Includes harden@haproxy.service.d/haproxy.conf.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    getent group haproxy >/dev/null 2>&1 || groupadd -r haproxy || true
    getent passwd haproxy >/dev/null 2>&1 || useradd -r -g haproxy -s /usr/sbin/nologin -d /nonexistent haproxy || true
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet harden@haproxy.service; then
            if [ -f /etc/haproxy/haproxy.cfg ] && /usr/sbin/haproxy -f /etc/haproxy/haproxy.cfg -c -q; then
                systemctl reload harden@haproxy.service || systemctl restart harden@haproxy.service || true
            fi
        fi
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/haproxy_${DEB_VER}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
popd > /dev/null
echo "==> Built ${DEB_FILE}"
