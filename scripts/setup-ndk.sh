#!/usr/bin/env bash
# One-time: install host deps and the webosbrew NDK for an x86_64 Linux dev machine (Pop!_OS/Ubuntu).
# The NDK is published for linux-aarch64 only, so it runs under qemu-user here.
set -euo pipefail
source "$(dirname "$0")/common.sh"
REL="webos-d7ed7ee.6"   # the release PlxNative pins
NAME="arm-webos-linux-gnueabi_sdk-buildroot_linux-aarch64.tar.bz2"
URL="https://github.com/webosbrew/native-toolchain/releases/download/$REL/$NAME"
if [ "${1:-}" != "--no-apt" ]; then
  sudo apt update
  # Ubuntu 25.04+ ships static user emulators under the unsuffixed names.
  if apt-cache show qemu-user-binfmt >/dev/null 2>&1 && apt-cache show qemu-user >/dev/null 2>&1; then
    qemu_packages=(qemu-user qemu-user-binfmt)
  else
    qemu_packages=(qemu-user-static binfmt-support)
  fi
  sudo apt install -y curl ca-certificates binutils file build-essential cmake pkg-config python3 perl xz-utils openssh-client \
    libsdl2-dev libsdl2-ttf-dev libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk libgles2-mesa-dev "${qemu_packages[@]}" libc6-arm64-cross
fi
[ -x "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" ] && { echo "NDK already at $WEBOS_SDK"; } || {
  mkdir -p "$(dirname "$WEBOS_SDK")"; tmp="$(mktemp -d)"
  echo "downloading $URL"; curl -fL "$URL" -o "$tmp/$NAME"
  echo "45a2d12ff557457d92cde4fddaa77a6f1090fca03adc43bb74397e5e0c379501  $tmp/$NAME" | sha256sum -c -
  tar xjf "$tmp/$NAME" -C "$(dirname "$WEBOS_SDK")"; rm -rf "$tmp"
  ( setup_qemu_env; cd "$WEBOS_SDK" && ./relocate-sdk.sh )
}
setup_qemu_env
echo "compiler check:"; "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" --version | head -1
echo "ok. Next: scripts/build-webos.sh"
