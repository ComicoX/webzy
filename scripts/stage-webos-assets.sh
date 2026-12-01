#!/usr/bin/env bash
# Package local, user-installed font and CA trust store. No private keys or credentials.
set -euo pipefail
source "$(dirname "$0")/common.sh"
stage="${1:?stage directory required}"
mkdir -p "$stage"
font="${WEBZY_TV_FONT:-/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf}"
license="${WEBZY_TV_FONT_LICENSE:-/usr/share/doc/fonts-dejavu-core/copyright}"
ca="${WEBZY_TV_CA_BUNDLE:-/etc/ssl/certs/ca-certificates.crt}"
[ -s "$font" ] && [ -s "$license" ] || die "install fonts-dejavu-core or set WEBZY_TV_FONT and WEBZY_TV_FONT_LICENSE"
[ -s "$ca" ] && grep -q -- '-----BEGIN CERTIFICATE-----' "$ca" || die "install ca-certificates or set WEBZY_TV_CA_BUNDLE to a public CA bundle"
if grep -q -- 'PRIVATE KEY-----' "$ca"; then die "CA bundle contains a private key"; fi
cp "$font" "$stage/appfont.ttf"
cp "$license" "$stage/font-license.txt"
# Optional alternative subtitle faces, retaining their own distribution notice.
rm -f "$stage/DejaVuSerif.ttf" "$stage/DejaVuSansMono.ttf" "$stage/dejavu-subtitle-license.txt"
for face in DejaVuSerif DejaVuSansMono; do
  if [ -s "/usr/share/fonts/truetype/dejavu/$face.ttf" ] && [ -s /usr/share/doc/fonts-dejavu-core/copyright ]; then
    cp "/usr/share/fonts/truetype/dejavu/$face.ttf" "$stage/"
    cp /usr/share/doc/fonts-dejavu-core/copyright "$stage/dejavu-subtitle-license.txt"
  fi
done
# Use locally installed Noto families for script fallback. Preserve their distribution notices.
rm -f "$stage"/NotoSans*-Regular.ttf "$stage"/NotoSansCJK-Regular.ttc "$stage"/noto-*-license.txt
for family in Arabic Hebrew Devanagari Thai Bengali Tamil Georgian Armenian '' Telugu Kannada Malayalam Gujarati Gurmukhi Sinhala Myanmar Khmer Lao Ethiopic; do
  fallback="/usr/share/fonts/truetype/noto/NotoSans${family}-Regular.ttf"
  if [ -s "$fallback" ] && [ -s /usr/share/doc/fonts-noto-core/copyright ]; then cp "$fallback" "$stage/"; cp /usr/share/doc/fonts-noto-core/copyright "$stage/noto-core-license.txt"; fi
done
if [ -s /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc ] && [ -s /usr/share/doc/fonts-noto-cjk/copyright ]; then
  cp /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc "$stage/"
  cp /usr/share/doc/fonts-noto-cjk/copyright "$stage/noto-cjk-license.txt"
else
  echo 'Optional CJK fallback missing: install fonts-noto-cjk before packaging.' >&2
fi
if [ ! -s "$stage/noto-core-license.txt" ]; then echo 'Optional script fallback missing: install fonts-noto-core.' >&2; fi
cp "$ca" "$stage/ca-bundle.crt"
# The optional custom relay is local build configuration, not a tracked source setting.
if [[ "${WEBZY_PARTY_RELAY:-}" == *$'\n'* || "${WEBZY_PARTY_RELAY:-}" == *$'\r'* ]]; then die "invalid relay setting"; fi
printf '%s\n' "${WEBZY_PARTY_RELAY:-}" > "$stage/relay.txt"

# Remove the obsolete URI probe asset from reused staging directories.
rm -f "$stage/uri-probe.txt"

# The feed fixture is generated locally and only packaged for an explicit diagnostic.
rm -f "$stage/feed-fixture.bin"
if [ "${WEBZY_FEED_FIXTURE:-0}" = 1 ]; then
  need ffmpeg; need python3
  python3 "$ROOT/tools/make-feed-fixture.py" "$stage/feed-fixture.bin"
fi

if [ "${WEBZY_AV_FIXTURE:-0}" = 1 ]; then
  need ffmpeg; need python3
  python3 "$ROOT/tools/make-av-fixture.py" "$stage/feed-fixture.bin"
fi

rm -f "$stage/demux-fixture.mkv"
if [ "${WEBZY_DEMUX_FIXTURE:-0}" = 1 ]; then
  need ffmpeg; need python3
  python3 "$ROOT/tools/make-av-fixture.py" "$stage/feed-fixture.bin" "$stage/demux-fixture.mkv"
  rm -f "$stage/feed-fixture.bin"
fi

rm -f "$stage"/matrix-*.bin
if [ "${WEBZY_CODEC_MATRIX:-0}" = 1 ]; then
  need ffmpeg; need ffprobe; need python3
  python3 "$ROOT/tools/make-codec-matrix.py" "$stage"
fi

rm -f "$stage"/fallback-*.mkv
if [ "${WEBZY_PCM_MATRIX:-0}" = 1 ]; then
  need ffmpeg; need python3
  python3 "$ROOT/tools/make-pcm-fixtures.py" "$stage"
fi

