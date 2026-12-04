#!/usr/bin/env bash
# Linux -> Windows x86-64. Uses a separately installed quasi-msys2 UCRT64 SDK.
# No Windows compiler is run through Wine: native Clang/LLD emit Windows PE files.
set -euo pipefail
source "$(dirname "$0")/common.sh"
mode="${1:-build}"
case "$mode" in deps|build|run) ;; *) die "usage: $0 [deps|build|run]";; esac
[[ "$(uname -s)" == Linux ]] || die 'This is the Linux cross-build script; on Windows use dev-windows.sh.'
SDK="${WEBZY_WINDOWS_SDK:-$HOME/quasi-msys2}"
[[ -f "$SDK/env/vars.src" ]] || die 'Set WEBZY_WINDOWS_SDK to an installed quasi-msys2 checkout (see docs/building.md).'
SDK="$(cd "$SDK" && pwd)"
# Explicitly select a single CRT. Never use an existing SDK for a different CRT.
if [[ -f "$SDK/msystem.txt" ]]; then
  [[ "$(tr -d '[:space:]' < "$SDK/msystem.txt")" == UCRT64 ]] || die 'Use a separate quasi-msys2 UCRT64 installation.'
fi
if [[ "$mode" == deps ]]; then
  (cd "$SDK" && make install _gcc _SDL2 _SDL2_ttf _SDL2_image _curl _openssl _mpv _libass _libarchive _ca-certificates)
  exit 0
fi
# Resolve host programs before the target SDK prepends Wine-backed wrappers.
HOST_PATH="$PATH"
HOST_PYTHON="$(type -P python3)" || die 'Install Linux python3.'
HOST_CMAKE="$(type -P cmake)" || die 'Install Linux cmake.'
HOST_NINJA="$(type -P ninja)" || die 'Install Linux ninja-build.'
"$HOST_PYTHON" -I -c 'import sys; sys.exit(0 if sys.platform == "linux" else 1)' || die 'Cross-build requires native Linux Python 3.'
# LLVM tools may be installed with a version suffix; resolve them against
# the original host PATH after quasi-msys2 identifies its Clang version.
host_llvm() {
  local name="$1" suffix="${WIN_NATIVE_CLANG_VER:-}"
  if [[ -n "$suffix" ]]; then
    PATH="$HOST_PATH" type -P "$name$suffix" && return
  fi
  PATH="$HOST_PATH" type -P "$name" || die "Missing Linux $name (install LLVM)."
}
WEBZY_PROJECT_ROOT="$ROOT"
export WIN_DEFAULT_COMPILER=native_clang
# quasi-msys2 initializes its cross-compiler, linker and target pkg-config paths.
# Its environment scripts are external and do not assume Bash nounset.
cd "$SDK"
# Only generate SDK-local wrappers and set environment variables; do not
# configure system-wide binfmt or run sudo as part of the build.
make -f env/fakebin.mk QUIET=1
set +eu
source env/vars.src
set -eu
[[ "${MSYSTEM:-}" == UCRT64 && -n "${WIN_NATIVE_CLANG_CXX:-}" ]] || die 'A usable native Clang and UCRT64 target SDK are required.' 
cd "$WEBZY_PROJECT_ROOT"
ROOT="$WEBZY_PROJECT_ROOT"
PREFIX="$SDK/root/ucrt64"
[[ -d "$PREFIX/include" && -d "$PREFIX/lib" ]] || die 'Missing target packages; run this script with deps first.'
CROSS_CXX="$(type -P win-clang++)" || die 'Missing quasi-msys2 compiler wrapper.'
HOST_AR="$(host_llvm llvm-ar)"
HOST_RANLIB="$(host_llvm llvm-ranlib)"
HOST_OBJDUMP="$(host_llvm llvm-objdump)"
# Use native LLVM windres (not a Wine-backed SDK program) for PE resources.
HOST_WINDRES="$(host_llvm llvm-windres)"
unset PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_PATH PKG_CONFIG_SYSTEM_INCLUDE_PATH PKG_CONFIG_SYSTEM_LIBRARY_PATH PKG_CONFIG_TOP_BUILD_DIR PKG_CONFIG_DIR
B="$ROOT/build/windows-cross"
# Development builds may use the host distro's maintained PEM trust store.
# Release candidates require an explicitly audited public CA bundle instead.
release=OFF
build_type="${WEBZY_BUILD_TYPE:-Debug}"
stage_args=()
if [[ "${WEBZY_WINDOWS_RELEASE:-0}" == 1 ]]; then
  release=ON
  build_type="${WEBZY_BUILD_TYPE:-Release}"
  [[ -n "${WEBZY_WINDOWS_CA_BUNDLE:-}" ]] || die 'Release candidates require an explicit audited public CA bundle.'
  stage_args+=(--release)
else
  if [[ -z "${WEBZY_WINDOWS_CA_BUNDLE:-}" ]]; then
    export WEBZY_WINDOWS_HOST_CA_FALLBACK=1
  fi
fi
# Do not discover host SDL, TLS or mpv headers/libraries through CMake prefixes.
"$HOST_CMAKE" -S "$ROOT" -B "$B" -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_CXX_COMPILER="$CROSS_CXX" -DCMAKE_RC_COMPILER="$HOST_WINDRES" -DCMAKE_MAKE_PROGRAM="$HOST_NINJA" -DCMAKE_AR="$HOST_AR" -DCMAKE_RANLIB="$HOST_RANLIB" -DCMAKE_FIND_ROOT_PATH="$PREFIX" -DCMAKE_PREFIX_PATH="$PREFIX" \
  -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
  -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
  -DWEBZY_WINDOWS_CROSS_PREFIX="$PREFIX" -DCMAKE_BUILD_TYPE="$build_type" \
  -DWEBZY_BUILD_TESTS=OFF -DWEBZY_OFFICIAL_RELEASE="$release"
"$HOST_CMAKE" --build "$B" --parallel "$(build_jobs)" --target webzy
"$HOST_PYTHON" -I "$ROOT/tools/stage-windows.py" --build "$B" --prefix "$PREFIX" --objdump "$HOST_OBJDUMP" "${stage_args[@]}"
if [[ "$mode" == run ]]; then command -v wine >/dev/null || die 'Install Wine to run the Windows executable.'; env -u WINEPATH wine "$B/portable/webzy.exe"; fi
