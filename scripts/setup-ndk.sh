#!/usr/bin/env bash
# Install the pinned webosbrew NDK on Linux: native on ARM64, QEMU on x86-64.
set -euo pipefail
source "$(dirname "$0")/common.sh"
REL="webos-d7ed7ee.6"   # the release PlxNative pins
NAME="arm-webos-linux-gnueabi_sdk-buildroot_linux-aarch64.tar.bz2"
URL="https://github.com/webosbrew/native-toolchain/releases/download/$REL/$NAME"
if [ "${1:-}" != "--no-apt" ]; then
  sudo apt update
  # Native ARM64 hosts do not need emulation or the cross-host libc.
  qemu_packages=()
  if [[ "$(uname -m)" = x86_64 ]]; then
    # Ubuntu 25.04+ ships static user emulators under the unsuffixed names.
    if apt-cache show qemu-user-binfmt >/dev/null 2>&1 && apt-cache show qemu-user >/dev/null 2>&1; then
      qemu_packages=(qemu-user qemu-user-binfmt libc6-arm64-cross)
    else
      qemu_packages=(qemu-user-static binfmt-support libc6-arm64-cross)
    fi
  fi
  sudo apt install -y curl ca-certificates binutils file build-essential cmake pkg-config python3 perl xz-utils openssh-client ccache \
    libsdl2-dev libsdl2-ttf-dev libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk libgles2-mesa-dev "${qemu_packages[@]}"
fi
[ -x "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" ] && { echo "NDK already at $WEBOS_SDK"; } || {
  cache="${WEBOS_SDK_DOWNLOAD_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/webzy/sdk}/$REL"
  mkdir -p "$cache" "$(dirname "$WEBOS_SDK")"
  archive="$cache/$NAME"
  sha=45a2d12ff557457d92cde4fddaa77a6f1090fca03adc43bb74397e5e0c379501
  if [[ ! -f "$archive" ]]; then
    tmp="$(mktemp "$cache/.sdk-download.XXXXXX")"
    trap 'rm -f "$tmp"' EXIT
    echo "downloading $URL"
    curl -fL --retry 2 "$URL" -o "$tmp"
    printf '%s  %s\n' "$sha" "$tmp" | sha256sum -c -
    mv "$tmp" "$archive"
    trap - EXIT
  fi
  # Restored cache entries remain subject to the pinned source checksum.
  printf '%s  %s\n' "$sha" "$archive" | sha256sum -c -
  tar xjf "$archive" -C "$(dirname "$WEBOS_SDK")"
  ( setup_qemu_env; cd "$WEBOS_SDK" && ./relocate-sdk.sh )
}
setup_qemu_env
echo "compiler check:"; "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" --version | head -1
echo "ok. Next: scripts/build-webos.sh"
