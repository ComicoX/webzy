#!/usr/bin/env bash
# Prints what is needed to debug the NDK under qemu. Paste the whole output back.
source "$(dirname "$0")/common.sh"
echo "== host"; uname -m; command -v qemu-aarch64-static || command -v qemu-aarch64; ls /proc/sys/fs/binfmt_misc/ 2>/dev/null | tr '\n' ' '; echo
echo "== sdk: $WEBOS_SDK"; ls "$WEBOS_SDK" | head -30
CC1="$(find "$WEBOS_SDK/libexec" -name cc1plus 2>/dev/null | head -1)"; echo "cc1plus: $CC1"
echo "== cc1plus dynamic section"; readelf -d "$CC1" 2>&1 | grep -E 'RPATH|RUNPATH|NEEDED' 
echo "== where are the libs"; find "$WEBOS_SDK" \( -name 'libisl*' -o -name 'libmpc*' -o -name 'libmpfr*' -o -name 'libgmp*' \) 2>/dev/null | head -20
echo "== sdk/lib sample"; ls "$WEBOS_SDK/lib" 2>/dev/null | head -20
setup_qemu_env
echo "QEMU_LD_PREFIX=${QEMU_LD_PREFIX:-} QEMU_SET_ENV=${QEMU_SET_ENV:-}"
echo "== try cc1plus"; "$CC1" --version 2>&1 | head -3
echo "== try driver"; "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-g++" --version 2>&1 | head -2
echo "== target pkg-config packages"
SYSROOT="$("$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" -print-sysroot 2>/dev/null)"
echo "sysroot: $SYSROOT"
if [ -n "$SYSROOT" ] && [ -d "$SYSROOT" ]; then
  export PKG_CONFIG_PATH= PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
  export PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig:$SYSROOT/lib/pkgconfig:$SYSROOT/usr/local/lib/pkgconfig:$SYSROOT/usr/local/share/pkgconfig"
  for pkg in sdl2 SDL2_ttf SDL2_image glesv2 gles2 libcurl openssl; do
    if pkg-config --exists "$pkg"; then echo "$pkg: $(pkg-config --modversion "$pkg")"; else echo "$pkg: MISSING"; fi
  done
fi
