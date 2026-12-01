#!/usr/bin/env bash
# Build the app's private ARM TLS stack. Never modify the SDK or TV firmware.
set -euo pipefail
source "$(dirname "$0")/common.sh"
setup_qemu_env
jobs="$(build_jobs)"
for tool in curl make tar sha256sum perl pkg-config readelf; do need "$tool"; done
openssl_version=3.5.9
openssl_sha=603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
curl_version=8.23.0
curl_sha=8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5
base="$ROOT/build/tls-webos"
prefix="$base/install"
cross="$WEBOS_SDK/bin/arm-webos-linux-gnueabi-"
[ -x "${cross}gcc" ] || die 'NDK missing; run scripts/setup-ndk.sh'
sysroot="$("${cross}gcc" -print-sysroot)"
sdk_key="$(webos_toolchain_key "$sysroot")"
key="$openssl_version:$openssl_sha:$curl_version:$curl_sha:$sdk_key:$(sha256sum "$ROOT/scripts/build-tls-webos.sh" | cut -d' ' -f1)"
mkdir -p "$base"
fetch() {
  local url="$1" archive="$2" sha="$3"
  if [ ! -f "$archive" ]; then
    curl --fail --location --retry 2 "$url" -o "$archive.part"
    mv "$archive.part" "$archive"
  fi
  printf '%s  %s\n' "$sha" "$archive" | sha256sum -c -
}
ossl_archive="${WEBZY_OPENSSL_TARBALL:-$base/openssl-$openssl_version.tar.gz}"
curl_archive="${WEBZY_CURL_TARBALL:-$base/curl-$curl_version.tar.xz}"
fetch "https://github.com/openssl/openssl/releases/download/openssl-$openssl_version/openssl-$openssl_version.tar.gz" "$ossl_archive" "$openssl_sha"
fetch "https://curl.se/download/curl-$curl_version.tar.xz" "$curl_archive" "$curl_sha"
# Cache hits still retain verified source archives for release build materials
# and undergo the same target architecture and OpenSSL dependency checks.
validate_tls() {
  for lib in libssl.so.3 libcrypto.so.3 libcurl.so.4; do
    readelf -h "$prefix/lib/$lib" | grep -Eq 'Machine:.*ARM' || die "$lib is not ARM"
  done
  readelf -d "$prefix/lib/libcurl.so.4" > "$base/curl.dynamic.txt"
  grep -q '\[libssl.so.3\]' "$base/curl.dynamic.txt" || die 'libcurl did not link OpenSSL 3'
  if grep -Eq 'lib(ssl|crypto)\.so\.1' "$base/curl.dynamic.txt"; then die 'legacy TLS library in new libcurl'; fi
}
if [ -s "$prefix/lib/libssl.so.3" ] && [ -s "$prefix/lib/libcrypto.so.3" ] && [ -s "$prefix/lib/libcurl.so.4" ] && [ -f "$base/build-key" ] && [ "$(cat "$base/build-key")" = "$key" ]; then
  validate_tls
  echo "TLS stack already built: $prefix"; exit 0
fi
rm -rf "$base/openssl-$openssl_version" "$base/curl-$curl_version" "$prefix" "$base/build-key"
tar xf "$ossl_archive" -C "$base"
tar xf "$curl_archive" -C "$base"
(
  cd "$base/openssl-$openssl_version"
  # Default provider is built in. No external provider modules are needed for ordinary HTTPS/WSS.
  env -u CC -u CXX -u AR -u RANLIB -u CFLAGS -u CPPFLAGS -u LDFLAGS \
    perl Configure linux-armv4 --cross-compile-prefix="$cross" --prefix="$prefix" \
      --openssldir=/etc/ssl --libdir=lib shared no-tests no-module no-legacy no-asm
  make -j"$jobs"
  make install_sw
)
(
  cd "$base/curl-$curl_version"
  # Restrict pkg-config to the new target prefix. Compiler defaults still locate target libc/zlib.
  export CC="${cross}gcc" AR="${cross}ar" RANLIB="${cross}ranlib" STRIP="${cross}strip"
  export PKG_CONFIG_PATH='' PKG_CONFIG_SYSROOT_DIR='' PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
  export CPPFLAGS="-I$prefix/include" LDFLAGS="-L$prefix/lib -Wl,-rpath-link,$prefix/lib"
  ./configure --host=arm-webos-linux-gnueabi --prefix="$prefix" --libdir="$prefix/lib" \
    --enable-shared --disable-static --with-openssl="$prefix" --with-zlib \
    --without-libpsl --without-libidn2 --without-brotli --without-zstd \
    --without-nghttp2 --without-nghttp3 --without-ngtcp2 --without-quiche \
    --without-libssh2 --without-libssh --without-librtmp --disable-ldap --disable-ldaps \
    --disable-manual --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt
  make -j"$jobs"
  make install
)
validate_tls
printf '%s\n' "$key" > "$base/build-key"
echo "Built private ARM OpenSSL $openssl_version + curl $curl_version: $prefix"
