#!/usr/bin/env bash
# Build, test and run Webzy on THIS machine. Nothing touches the TV.
#   scripts/dev-desktop.sh             build + unit tests + run (windowed 1600x900)
#   scripts/dev-desktop.sh test        build full app + unit tests only
#   scripts/dev-desktop.sh run         build + run only
#   scripts/dev-desktop.sh core        build + run headless regression tests
#   scripts/dev-desktop.sh conformance build + run regressions and strict party replay
#   scripts/dev-desktop.sh resolvecheck [descriptor.json]  read-only Plex media matching check
#   scripts/dev-desktop.sh demuxcheck [FILE]  test local FFmpeg demux and seek
#   scripts/dev-desktop.sh hlscheck   test HLS reads, refresh, authentication and cancellation
#   scripts/dev-desktop.sh rangecheck  test HTTP ranges and cancellation against a local fixture
#   scripts/dev-desktop.sh wscheck     build the relay diagnostic (requires OpenSSL)
# Env: WEBZY_FULLSCREEN=1, WEBZY_RUN_SECS=10 (auto-exit), WEBZY_JOBS=4
#      WEBZY_PARTY_RELAY=wss://your-relay/v1/ws (optional custom relay)
#      WEBZY_SANITIZER=none|address|thread (separate build directories)
#      WEBZY_TEST_WINDOWS_TOOLING=OFF / WEBZY_TEST_WEBOS_TOOLING=OFF for Linux-only CI (local defaults ON)
set -euo pipefail
source "$(dirname "$0")/common.sh"
mode="${1:-all}"
case "$mode" in
  all|build|install|test|run|core|conformance|wscheck|resolvecheck|demuxcheck|rangecheck|hlscheck) ;;
  *) die "usage: $0 [all|build|install|test|run|core|conformance|wscheck|resolvecheck|demuxcheck|rangecheck|hlscheck]";;
esac
if [[ "$mode" = all || "$mode" = run || "$mode" = test || "$mode" = build || "$mode" = install ]]; then configure_party_relay; fi
need cmake "cmake build-essential"; need g++ build-essential
case "$mode" in
  all|build|install|test|run)
    need pkg-config
    pkg-config --exists sdl2 SDL2_ttf SDL2_image libcurl openssl mpv || die "missing dev packages. Run: sudo apt install libsdl2-dev libsdl2-ttf-dev libsdl2-image-dev libcurl4-openssl-dev libmpv-dev libssl-dev fonts-dejavu-core fonts-noto-core fonts-noto-cjk fontconfig";;
  demuxcheck) need pkg-config; pkg-config --exists libcurl || die "missing libcurl development packages"; pkg-config --exists libavformat libavcodec libswresample libavutil || die "sudo apt install libavformat-dev libavcodec-dev libswresample-dev libavutil-dev";;
  rangecheck|hlscheck) need python3; need pkg-config; pkg-config --exists libcurl || die "missing libcurl development packages";;
  resolvecheck) need pkg-config; pkg-config --exists libcurl || die "missing libcurl development packages";;
  wscheck) need pkg-config; pkg-config --exists openssl || die "missing OpenSSL dev packages (sudo apt install libssl-dev)";;
esac
B="$ROOT/build/desktop"
asan=OFF; tsan=OFF
case "${WEBZY_SANITIZER:-none}" in
  none) ;;
  address) B="$B-asan"; asan=ON; export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}";;
  thread) B="$B-tsan"; tsan=ON; export TSAN_OPTIONS="${TSAN_OPTIONS:-halt_on_error=1}";;
  *) die "WEBZY_SANITIZER must be none, address or thread";;
esac
# Full conformance is a required CTest gate. Core mode runs the unit suite only.
configure_ccache
cmake -S "$ROOT" -B "$B" "${CMAKE_CACHE_ARGS[@]}" -DCMAKE_BUILD_TYPE=Debug -DWEBZY_OFFICIAL_RELEASE=OFF -DWEBZY_BUILD_TESTS=ON \
  -DWEBZY_SANITIZE="$asan" -DWEBZY_TSAN="$tsan" -DWEBZY_STRICT_PARTY_TRACES=ON \
  -DWEBZY_TEST_WINDOWS_TOOLING="${WEBZY_TEST_WINDOWS_TOOLING:-ON}" -DWEBZY_TEST_WEBOS_TOOLING="${WEBZY_TEST_WEBOS_TOOLING:-ON}"
jobs="$(build_jobs)"
case "$mode" in
  core|conformance)
    cmake --build "$B" -j"$jobs" --target webzy_tests webzy_party_traces webzy_native_engine_tests
    if [ "$mode" = conformance ]; then
      ctest --test-dir "$B" -V
    else
      ctest --test-dir "$B" --output-on-failure -R '^webzy_tests$'
    fi
    exit 0;;
  demuxcheck)
    cmake --build "$B" -j"$jobs" --target webzy_demuxcheck
    file="${2:-$B/demux-fixture.mkv}"
    if [ -z "${2:-}" ]; then need ffmpeg; python3 "$ROOT/tools/make-av-fixture.py" "$B/av-fixture.bin" "$file"; fi
    "$B/webzy_demuxcheck" "$file"; exit $?;;
  rangecheck)
    cmake --build "$B" -j"$jobs" --target webzy_rangecheck
    python3 "$ROOT/tools/test-http-range.py" "$B/webzy_rangecheck"; exit $?;;
  hlscheck)
    cmake --build "$B" -j"$jobs" --target webzy_hlscheck
    python3 "$ROOT/tools/test-hls-stream.py" "$B/webzy_hlscheck"; exit $?;;
  resolvecheck)
    cmake --build "$B" -j"$jobs" --target webzy_resolvecheck
    "$B/webzy_resolvecheck" "${2:-$ROOT/tests/fixtures/android-media.json}"
    exit $?;;
  wscheck)
    cmake --build "$B" -j"$jobs" --target webzy_wscheck
    echo "Relay diagnostic: $B/webzy_wscheck"
    exit 0;;
esac
cmake --build "$B" -j"$jobs" --target webzy webzy_tests webzy_party_traces webzy_native_engine_tests
[ -x "$B/webzy" ] || die "the app was not built (see the CMake warning above for missing packages)"
if [ "$mode" = build ]; then exit 0; fi
if [ "$mode" = install ]; then "$ROOT/scripts/install-desktop-launcher.sh"; exit 0; fi
if [ "$mode" != run ]; then
  ctest --test-dir "$B" --output-on-failure
fi
if [ "$mode" != test ]; then
  echo "running (Esc/Backspace quits)"
  status=0
  "$B/webzy" || status=$?
  if (( status > 128 )); then
    echo "Webzy terminated by signal $((status - 128)) ($(kill -l "$((status - 128))" 2>/dev/null || echo unknown)); exit status $status" >&2
  elif (( status != 0 )); then
    echo "Webzy exited with status $status" >&2
  fi
  exit "$status"
fi
