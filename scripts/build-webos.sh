#!/usr/bin/env bash
# Cross-build the full ARMv7 TV application.
set -euo pipefail
source "$(dirname "$0")/common.sh"
need cmake "cmake"; need python3; need pkg-config; need readelf binutils; need file
[ -x "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" ] || die "NDK not found at $WEBOS_SDK. Run scripts/setup-ndk.sh (or set WEBOS_SDK)"
setup_qemu_env
export WEBOS_SDK
[ "$#" -eq 0 ] || die "usage: $0"
configure_party_relay
target=webzy; B="$ROOT/build/webos"
jobs="$(build_jobs)"
export WEBZY_JOBS="$jobs"
printf 'Building webOS on %s using %s parallel jobs\n' "$(uname -m)" "$jobs"
configure_ccache
sysroot="$("$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" -print-sysroot)"
sdk_key="$(webos_toolchain_key "$sysroot")"
if [[ -n "${CMAKE_CACHE_ARGS[0]#*=}" ]]; then
  export CCACHE_NAMESPACE="${CCACHE_NAMESPACE:-webzy}-webos-$sdk_key"
fi
# Do not reuse application objects or CMake compiler detection across SDK changes.
if [[ -d "$B" && ( ! -f "$B/.webzy-sdk-key" || "$(cat "$B/.webzy-sdk-key")" != "$sdk_key" ) ]]; then
  rm -rf -- "$B"
fi
build_stage 'Private OpenSSL and curl' "$ROOT/scripts/build-tls-webos.sh"
tls_prefix="$ROOT/build/tls-webos/install"
build_stage 'FFmpeg' "$ROOT/scripts/build-ffmpeg-webos.sh"
demux_prefix="$ROOT/build/ffmpeg-webos/install"
ass_library=""
if [ "${WEBZY_ASS:-1}" = 1 ]; then
  build_stage 'libass and font dependencies' "$ROOT/scripts/build-ass-webos.sh"
  ass_library="$ROOT/build/ass-webos/staged/libass-plx.so.0"
fi
cmake -S "$ROOT" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchain-webos.cmake" \
      "${CMAKE_CACHE_ARGS[@]}" -DCMAKE_BUILD_TYPE=Release -DWEBZY_OFFICIAL_RELEASE="${WEBZY_OFFICIAL_RELEASE:-OFF}" -DWEBZY_BUILD_TESTS=OFF -DWEBZY_ARM_ABI_AUDIT="${WEBZY_ARM_ABI_AUDIT:-OFF}" -DWEBZY_DEMUX_PREFIX="$demux_prefix" -DWEBZY_TLS_PREFIX="$tls_prefix"
# A source archive can preserve older file mtimes than an existing object file.
# Force a clean application rebuild on release changes, without rebuilding SDK dependencies.
version="$(cat "$B/webzy-version.txt")"
clean_args=()
if [[ ! -f "$B/.webzy-built-version" || "$(cat "$B/.webzy-built-version")" != "$version" ]]; then
  echo "Release changed to $version; rebuilding application objects"
  clean_args+=(--clean-first)
fi
build_stage 'Webzy application' cmake --build "$B" --target "$target" -j"$jobs" "${clean_args[@]}"
if [[ -n "${CMAKE_CACHE_ARGS[0]#*=}" ]]; then ccache --show-stats; fi
# The same marker is printed by the installed executable's headless version check.
LC_ALL=C grep -aqF "WEBZY_BUILD_VERSION=$version" "$B/$target" || die "built executable does not contain release $version; refusing stale package"
if [[ "${WEBZY_OFFICIAL_RELEASE:-OFF}" = ON ]]; then
  LC_ALL=C grep -aqF "WEBZY_BUILD_ID=$version;" "$B/$target" || die "official release build ID missing"
fi
printf '%s\n' "$version" > "$B/.webzy-built-version"
printf '%s\n' "$sdk_key" > "$B/.webzy-sdk-key"
file "$B/$target" | tee "$B/$target.file.txt"
readelf -h "$B/$target" | tee "$B/$target.elf.txt"
grep -Eq 'Class:.*ELF32' "$B/$target.elf.txt" && grep -Eq 'Machine:.*ARM' "$B/$target.elf.txt" || die "output is not a 32-bit ARM ELF"
readelf -d "$B/$target" > "$B/$target.dynamic.txt"
grep -qi 'SDL2' "$B/$target.dynamic.txt" || die "output does not link firmware SDL2"
grep -q '\[libssl.so.3\]' "$B/$target.dynamic.txt" || die 'output does not link OpenSSL 3' 
"$WEBOS_SDK/bin/arm-webos-linux-gnueabi-strip" --strip-unneeded -o "$B/$target.stripped" "$B/$target"
python3 "$ROOT/tools/check-webos-exports.py" "$B/$target.stripped"
sysroot="$("$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" -print-sysroot)"
python3 "$ROOT/tools/stage-webos-libs.py" "$B/$target.stripped" "$sysroot" "$B/stage/lib" "$tls_prefix"
if [ -n "$ass_library" ]; then
  cp "$ass_library" "$B/stage/lib/libass-plx.so.0"
  printf 'Bundled private styled subtitle renderer: libass-plx.so.0\n' >> "$B/stage/libraries.txt"
fi
"$ROOT/scripts/stage-webos-assets.sh" "$B/stage"
echo "built $B/$target.stripped"
