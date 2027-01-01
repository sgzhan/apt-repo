#!/usr/bin/env bash
set -euo pipefail

# Build a self-contained nginx .deb (OpenSSL 3.5 LTS + PCRE2 + zlib statically linked)
# inside Debian 12 (bookworm) for broad glibc 2.36+ compatibility across Debian 12/13 & Ubuntu 24.04+.
# Bundles custom /etc/nginx/{nginx.conf,proxy_params}, tmpfiles.d, and harden@nginx.service.d/nginx.conf.
#
# Optional env vars: NGINX_VER, OPENSSL_VER, PCRE2_VER, ZLIB_VER, OUT_DIR

ARCH="${1:-$(dpkg --print-architecture)}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}/build/debs}"
CFG_DIR="${ROOT_DIR}/packages/harden-units/nginx"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

mkdir -p "${OUT_DIR}"

AUTH_HEADER=()
[ -n "${GITHUB_TOKEN:-}" ] && AUTH_HEADER=(-H "Authorization: Bearer ${GITHUB_TOKEN}")

# Resolve latest nginx mainline version
NGINX_VER="${NGINX_VER:-}"
if [ -z "${NGINX_VER}" ]; then
    NGINX_VER="$(curl -fsSL "${AUTH_HEADER[@]}" "https://api.github.com/repos/nginx/nginx/tags?per_page=10" \
        | grep -oE '"name":[[:space:]]*"release-[0-9]+\.[0-9]+\.[0-9]+"' \
        | head -n1 | sed -E 's/.*"release-([^"]+)"/\1/')"
fi

# Resolve latest OpenSSL 3.5 LTS (native HTTP/3 QUIC support)
OPENSSL_VER="${OPENSSL_VER:-}"
if [ -z "${OPENSSL_VER}" ]; then
    OPENSSL_VER="$(curl -fsSL "${AUTH_HEADER[@]}" "https://api.github.com/repos/openssl/openssl/releases?per_page=30" \
        | grep -oE '"tag_name":[[:space:]]*"openssl-3\.5\.[0-9]+"' \
        | head -n1 | sed -E 's/.*"openssl-([^"]+)"/\1/' || true)"
fi
OPENSSL_VER="${OPENSSL_VER:-3.5.10}"

PCRE2_VER="${PCRE2_VER:-10.45}"
ZLIB_VER="${ZLIB_VER:-1.3.1}"

echo "==> Building self-contained nginx ${NGINX_VER} (${ARCH}) with OpenSSL ${OPENSSL_VER}, PCRE2 ${PCRE2_VER}, zlib ${ZLIB_VER}"

pushd "${WORK_DIR}" > /dev/null

curl -fL --retry 3 -o "nginx-${NGINX_VER}.tar.gz" "https://nginx.org/download/nginx-${NGINX_VER}.tar.gz"
curl -fL --retry 3 -o "openssl-${OPENSSL_VER}.tar.gz" "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz"
curl -fL --retry 3 -o "pcre2-${PCRE2_VER}.tar.gz" "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-${PCRE2_VER}/pcre2-${PCRE2_VER}.tar.gz"
curl -fL --retry 3 -o "zlib-${ZLIB_VER}.tar.gz" "https://github.com/madler/zlib/releases/download/v${ZLIB_VER}/zlib-${ZLIB_VER}.tar.gz"

tar -xzf "nginx-${NGINX_VER}.tar.gz"
tar -xzf "openssl-${OPENSSL_VER}.tar.gz"
tar -xzf "pcre2-${PCRE2_VER}.tar.gz"
tar -xzf "zlib-${ZLIB_VER}.tar.gz"

cd "nginx-${NGINX_VER}"

./configure \
    --prefix=/etc/nginx \
    --sbin-path=/usr/sbin/nginx \
    --modules-path=/usr/lib/nginx/modules \
    --conf-path=/etc/nginx/nginx.conf \
    --error-log-path=/var/log/nginx/error.log \
    --http-log-path=/var/log/nginx/access.log \
    --pid-path=/run/nginx/nginx.pid \
    --lock-path=/run/nginx/nginx.lock \
    --http-client-body-temp-path=/var/cache/nginx/client_temp \
    --http-proxy-temp-path=/var/cache/nginx/proxy_temp \
    --http-fastcgi-temp-path=/var/cache/nginx/fastcgi_temp \
    --http-uwsgi-temp-path=/var/cache/nginx/uwsgi_temp \
    --http-scgi-temp-path=/var/cache/nginx/scgi_temp \
    --user=nginx \
    --group=nginx \
    --with-compat \
    --with-file-aio \
    --with-threads \
    --with-http_addition_module \
    --with-http_auth_request_module \
    --with-http_dav_module \
    --with-http_flv_module \
    --with-http_gunzip_module \
    --with-http_gzip_static_module \
    --with-http_mp4_module \
    --with-http_random_index_module \
    --with-http_realip_module \
    --with-http_secure_link_module \
    --with-http_slice_module \
    --with-http_ssl_module \
    --with-http_stub_status_module \
    --with-http_sub_module \
    --with-http_v2_module \
    --with-http_v3_module \
    --with-mail \
    --with-mail_ssl_module \
    --with-stream \
    --with-stream_realip_module \
    --with-stream_ssl_module \
    --with-stream_ssl_preread_module \
    --with-openssl="${WORK_DIR}/openssl-${OPENSSL_VER}" \
    --with-openssl-opt="no-tests" \
    --with-pcre="${WORK_DIR}/pcre2-${PCRE2_VER}" \
    --with-pcre-jit \
    --with-zlib="${WORK_DIR}/zlib-${ZLIB_VER}" \
    --with-cc-opt="-O2 -fstack-protector-strong -Wformat -Werror=format-security -Wp,-D_FORTIFY_SOURCE=2 -fPIC" \
    --with-ld-opt="-Wl,-z,relro -Wl,-z,now -Wl,--as-needed -pie"

make -j"$(nproc)"
strip objs/nginx

echo "==> Verifying dynamic dependencies of nginx:"
ldd objs/nginx

STAGE="${WORK_DIR}/stage"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/sbin" \
    "${STAGE}/etc/nginx/http.d" \
    "${STAGE}/etc/nginx/stream.d" \
    "${STAGE}/usr/share/nginx/html" \
    "${STAGE}/usr/lib/tmpfiles.d" \
    "${STAGE}/usr/lib/systemd/system/harden@nginx.service.d"

install -m 0755 objs/nginx "${STAGE}/usr/sbin/nginx"
install -m 0644 conf/mime.types "${STAGE}/etc/nginx/mime.types"
install -m 0644 conf/fastcgi_params "${STAGE}/etc/nginx/fastcgi_params"
install -m 0644 conf/scgi_params "${STAGE}/etc/nginx/scgi_params"
install -m 0644 conf/uwsgi_params "${STAGE}/etc/nginx/uwsgi_params"
install -m 0644 html/index.html "${STAGE}/usr/share/nginx/html/index.html"
install -m 0644 html/50x.html "${STAGE}/usr/share/nginx/html/50x.html"

install -m 0644 "${CFG_DIR}/etc/nginx/nginx.conf" "${STAGE}/etc/nginx/nginx.conf"
install -m 0644 "${CFG_DIR}/etc/nginx/proxy_params" "${STAGE}/etc/nginx/proxy_params"
install -m 0644 "${CFG_DIR}/usr/lib/tmpfiles.d/nginx-proxy.conf" "${STAGE}/usr/lib/tmpfiles.d/nginx-proxy.conf"
install -m 0644 "${CFG_DIR}/usr/lib/systemd/system/harden@nginx.service.d/nginx.conf" \
    "${STAGE}/usr/lib/systemd/system/harden@nginx.service.d/nginx.conf"

# Bump config revision from git history so config-only pushes trigger apt upgrade
CFG_REV="$(git -C "${ROOT_DIR}" rev-list --count HEAD -- packages/harden-units/nginx 2>/dev/null || echo 1)"
[ "${CFG_REV}" -eq 0 ] && CFG_REV=1
DEB_VER="${NGINX_VER}+harden.${CFG_REV}"

INSTALLED_SIZE="$(du -sk "${STAGE}" | awk '{print $1}')"

cat > "${STAGE}/DEBIAN/control" <<EOF
Package: nginx
Version: ${DEB_VER}
Section: httpd
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: harden-systemd, libc6
Conflicts: nginx-common, nginx-core, nginx-full, nginx-light, nginx-extras
Replaces: nginx-common, nginx-core, nginx-full, nginx-light, nginx-extras
Maintainer: sgzhan <sgzhan@users.noreply.github.com>
Homepage: https://nginx.org/
Description: Self-contained mainline nginx with static OpenSSL/PCRE2/zlib & harden@nginx
 Compiled with OpenSSL ${OPENSSL_VER} (HTTP/3 QUIC), PCRE2 ${PCRE2_VER}, and zlib ${ZLIB_VER}
 statically linked. Includes hardened nginx.conf, proxy_params, tmpfiles.d, and
 harden@nginx.service.d/nginx.conf.
EOF

cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    getent group nginx >/dev/null 2>&1 || groupadd -r nginx || true
    getent passwd nginx >/dev/null 2>&1 || useradd -r -g nginx -s /usr/sbin/nologin -d /nonexistent nginx || true
    mkdir -p /var/www/html /var/log/nginx /var/cache/nginx /etc/nginx/http.d /etc/nginx/stream.d
    chown -R nginx:nginx /var/log/nginx /var/cache/nginx
    if command -v systemd-tmpfiles >/dev/null 2>&1; then
        systemd-tmpfiles --create /usr/lib/tmpfiles.d/nginx-proxy.conf || true
    fi
    if [ -d /run/systemd/system ]; then
        systemctl daemon-reload || true
        if systemctl is-active --quiet harden@nginx.service; then
            if /usr/sbin/nginx -t >/dev/null 2>&1; then
                systemctl reload harden@nginx.service || systemctl restart harden@nginx.service || true
            fi
        fi
    fi
fi
EOF
chmod 0755 "${STAGE}/DEBIAN/postinst"

DEB_FILE="${OUT_DIR}/nginx_${DEB_VER}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "${STAGE}" "${DEB_FILE}"
popd > /dev/null
echo "==> Built ${DEB_FILE}"
