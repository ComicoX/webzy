#!/usr/bin/env bash
# Build FFmpeg demuxing and software audio conversion; HTTPS byte reads use libcurl. Pin and checksum from the supplied PlxNative reference.
# Static libraries are locally built, not distributed with Webzy source archives.
set -euo pipefail
source "$(dirname "$0")/common.sh"
setup_qemu_env
jobs="$(build_jobs)"
need curl; need make; need tar; need sha256sum
version=9.0.2
sha=8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e
base="$ROOT/build/ffmpeg-webos"
prefix="$base/install"
mkdir -p "$base"
archive="${WEBZY_FFMPEG_TARBALL:-$base/ffmpeg-$version.tar.xz}"
if [ ! -f "$archive" ]; then
  curl -fL --retry 2 "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" -o "$archive.part"
  mv "$archive.part" "$archive"
fi
printf '%s  %s\n' "$sha" "$archive" | sha256sum -c -
cc="$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc"
[ -x "$cc" ] || die 'NDK missing; run setup-ndk.sh'
sysroot="$($cc -print-sysroot)"
sdk_key="$(webos_toolchain_key "$sysroot")"
key="$version:$sha:$sdk_key:$(sha256sum "$ROOT/scripts/build-ffmpeg-webos.sh" | cut -d' ' -f1)"
if [ -s "$prefix/lib/libavformat.a" ] && [ -s "$prefix/lib/libavcodec.a" ] && [ -s "$prefix/lib/libswresample.a" ] && [ -s "$prefix/lib/libavutil.a" ] && [ -f "$base/build-key" ] && [ "$(cat "$base/build-key")" = "$key" ]; then
  echo "FFmpeg already built: $prefix"; exit 0
fi
rm -rf "$base/ffmpeg-$version" "$prefix" "$base/build-key"
tar xf "$archive" -C "$base"
cd "$base/ffmpeg-$version"
echo "Configuring FFmpeg $version for ARM (QEMU cross tools may take time)..."
./configure --prefix="$prefix" --enable-cross-compile --cross-prefix="$WEBOS_SDK/bin/arm-webos-linux-gnueabi-" \
  --arch=arm --cpu=cortex-a9 --target-os=linux --sysroot="$sysroot" --host-cc=cc \
  --enable-static --disable-shared --enable-pic --disable-programs --disable-doc --disable-avdevice \
  --disable-avfilter --disable-network --disable-swscale --enable-swresample --disable-debug \
  --disable-autodetect --disable-everything --enable-small --disable-asm \
  --extra-cflags='-Dstatic_assert=_Static_assert' \
  --enable-decoder=aac,ac3,eac3,dca,truehd,mlp,flac,alac,mp3,vorbis,opus,pcm_s16le,pcm_s24le,pcm_s32le,pcm_s16be,pcm_s24be,pcm_s32be,pcm_f32le,pcm_f64le --enable-demuxer=matroska,mov,mpegts --enable-parser=h264,hevc,ac3,aac,dca,vp9,av1 \
  --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,null --enable-protocol=file
echo "Building FFmpeg..."
make -j"$jobs"
make install
printf '%s\n' "$key" > "$base/build-key"
echo "FFmpeg built: $prefix"
