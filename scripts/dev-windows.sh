#!/usr/bin/env bash
# Native Windows x86-64 build in an MSYS2 UCRT64 shell. GPL-3.0-or-later.
set -euo pipefail
source "$(dirname "$0")/common.sh"
mode="${1:-all}"
case "$mode" in deps|all|build|test|run) ;; *) die "usage: $0 [deps|all|build|test|run]";; esac
[[ "${MSYSTEM:-}" == UCRT64 ]] || die 'Open the MSYS2 UCRT64 shell (not MSYS or MINGW64).'
if [[ "$mode" == deps ]]; then
  # Update the complete MSYS2 installation with pacman -Syu before this command.
  pacman -S --needed --noconfirm git python diffutils gnupg msys2-keyring zstd \
    mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,python,SDL2,SDL2_ttf,SDL2_image,curl,openssl,mpv,libass,libarchive,ca-certificates}
  exit 0
fi
for tool in cmake ninja g++ python objdump windres cygpath; do command -v "$tool" >/dev/null || die "Missing $tool; run $0 deps"; done
# CMake and Python are native Windows programs, not MSYS POSIX programs.
# Give them the same explicit SDK prefix; do not interpret /ucrt64 in .pc files.
PREFIX="$(cygpath -am "${MINGW_PREFIX:-/ucrt64}")"
[[ -d "$PREFIX/include" && -d "$PREFIX/lib" ]] || die "Missing UCRT64 SDK; run $0 deps"
# Don't reuse native Linux, webOS or Linux-cross-compiled objects.
B="$ROOT/build/windows-native"
release=OFF
build_type="${WEBZY_BUILD_TYPE:-Debug}"
stage_args=()
if [[ "${WEBZY_WINDOWS_RELEASE:-0}" == 1 ]]; then
  release=ON
  build_type="${WEBZY_BUILD_TYPE:-Release}"
  [[ -n "${WEBZY_WINDOWS_CA_BUNDLE:-}" ]] || die 'Release candidates require an explicit audited public CA bundle.'
  stage_args+=(--release)
fi
cmake -S "$ROOT" -B "$B" -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_RC_COMPILER="$PREFIX/bin/windres.exe" \
  -DWEBZY_WINDOWS_NATIVE_PREFIX="$PREFIX" -DCMAKE_BUILD_TYPE="$build_type" -DWEBZY_BUILD_TESTS=ON \
  -DWEBZY_OFFICIAL_RELEASE="$release" -DWEBZY_STRICT_PARTY_TRACES=ON
cmake --build "$B" --parallel "$(build_jobs)" --target webzy webzy_tests webzy_party_traces
python "$ROOT/tools/stage-windows.py" --build "$B" --prefix "$PREFIX" --objdump "$(command -v objdump)" "${stage_args[@]}"
if [[ "$mode" == all || "$mode" == test ]]; then
  python "$ROOT/tests/test_windows_resources.py" --native-build "$B"
  ctest --test-dir "$B" --output-on-failure
fi
if [[ "$mode" == all || "$mode" == run ]]; then "$B/portable/webzy.exe"; fi
