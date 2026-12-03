#!/usr/bin/env bash
# Build the private, pinned PlxNative libass facade and its isolated font stack.
set -euo pipefail
source "$(dirname "$0")/common.sh"
setup_qemu_env
export WEBOS_SDK
sysroot="$("$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" -print-sysroot)"
export WEBZY_SDK_KEY="$(webos_toolchain_key "$sysroot")"
need python3; need cmake; need make; need git; need pkg-config; need readelf; need curl
out="$ROOT/build/ass-webos"
mkdir -p "$out/downloads" "$out/staged"
export WEBZY_ASS_BUILD="$out" PLX_DEPS_CACHE="$out/downloads" PLX_ASS_STAGE="$out/staged"
export JOBS="$(build_jobs)"
unset HOST
python3 "$ROOT/third_party/plx-ass/ci/build-libass.py"
test -s "$out/staged/libass-plx.so.0"
