#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Local synthetic media only. No account or media server is required.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/build/desktop}"
cmake --build "$build" --target webzy_desktop_playback_check -j"${WEBZY_JOBS:-2}"
dir="$(mktemp -d)"
trap 'rm -rf -- "$dir"' EXIT
printf '1\n00:00:00,000 --> 00:00:03,700\nTest caption\n' > "$dir/captions.srt"
ffmpeg -loglevel error -f lavfi -i testsrc2=size=480x270:rate=24 -f lavfi -i anullsrc \
    -i "$dir/captions.srt" -t 4 -map 0:v -map 1:a -map 1:a -map 2:s \
    -c:v libx264 -preset ultrafast -g 24 -c:a aac -c:s srt "$dir/test.mkv"
ffmpeg -loglevel error -i "$dir/test.mkv" -map 0:v -map 0:a:0 -c copy \
    -f hls -hls_time 1 -hls_playlist_type vod "$dir/test.m3u8"
XDG_CONFIG_HOME="$dir" timeout 60 "$build/webzy_desktop_playback_check" "$dir/test.mkv" "$dir/test.m3u8"
