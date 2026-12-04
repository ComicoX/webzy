#!/usr/bin/env bash
# Ubuntu 24.04 GitHub-hosted Linux runner only. Keep package signatures enabled.
set -euo pipefail
packages=(build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev
  libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev
  fonts-dejavu-core fonts-noto-core fonts-noto-cjk fontconfig xvfb xauth)
case "${1:-}" in
  ci) packages+=(libarchive-dev libavformat-dev libavcodec-dev libswresample-dev libavutil-dev ffmpeg);;
  release) ;;
  *) echo 'Usage: ci-linux-deps.sh ci|release' >&2; exit 2;;
esac
opts=(-o Acquire::Retries=1 -o Acquire::http::Timeout=30 -o Acquire::https::Timeout=30)
fetch() {
  sudo timeout --kill-after=10s 60s apt-get "${opts[@]}" update -o APT::Update::Error-Mode=any &&
  sudo timeout --kill-after=10s 240s apt-get "${opts[@]}" install -y --no-install-recommends --download-only "${packages[@]}"
}
if ! fetch; then
  echo '::warning::APT download failed or exceeded its time budget; switching Ubuntu Azure mirror to archive.ubuntu.com'
  for source in /etc/apt/sources.list /etc/apt/sources.list.d/*.list /etc/apt/sources.list.d/*.sources /etc/apt/apt-mirrors.txt; do
    [[ -f "$source" ]] || continue
    sudo sed -i 's|://azure\.archive\.ubuntu\.com/ubuntu|://archive.ubuntu.com/ubuntu|g' "$source"
  done
  fetch
fi
# Do not interrupt dpkg mid-transaction with the download timeout.
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends --no-download "${packages[@]}"
