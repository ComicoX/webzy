#!/usr/bin/env bash
# Rooted LG webOS TV deployment. TV=<ip> or ~/.config/webzy/tv-host.
set -euo pipefail
source "$(dirname "$0")/common.sh"
APPDIR="/media/developer/apps/usr/palm/applications/$APP_ID"
RUNDIR="/tmp/$APP_ID"
BIN="$ROOT/build/webos/webzy.stripped"
STAGE="$ROOT/build/webos/stage"
# The optional launcher is a command, like install; plain install is unchanged.
[[ "$#" -le 1 ]] || die 'deploy-tv.sh accepts one command'
build() { "$ROOT/scripts/build-webos.sh"; }
ipk() {
  mkdir -p "$ROOT/build/pkg"
  cp "$ROOT/build/webos/appinfo.json" "$ROOT/build/pkg/"
  cp "$ROOT/pkg/"{icon.png,largeIcon.png,webzy.png} "$ROOT/build/pkg/"
  python3 "$ROOT/tools/mkipk.py" "$BIN" "$ROOT/build/pkg" "$ROOT/build/ipk" "$STAGE"
}
close_app() { timeout 15s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "luna-send -n 1 luna://com.webos.applicationManager/closeByAppId '{\"id\":\"$APP_ID\"}' >/dev/null 2>&1; true"; }
install() {
  build; local f; f="$(ipk)"; echo "package: $f"
  if [[ "${1:-}" == launcher ]]; then
    # Stop an existing manager and lifecycle helper before replacing native Webzy.
    "$ROOT/scripts/webos-bar.sh" manager-stop
    if timeout 20s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "test -f /var/lib/webzy-launcher/service-enabled -o -f /var/lib/webzy-launcher/service.json"; then
      "$ROOT/scripts/webos-bar.sh" pause
    fi
  fi
  echo 'Closing existing application...' 
  close_app || die 'could not close existing application'
  echo 'Uploading IPK...'
  timeout 90s scp "${SSH_OPTS[@]}" "$f" "root@$(tv_host):/tmp/$(basename "$f")" || die 'IPK upload failed'
  echo 'Installing IPK (installer subscription is limited to 45 seconds)...'
  local result status=0 expected actual asset local_file
  # The subscription may stay open indefinitely after its final notification.
  # Keep output visible and bound the SSH process, rather than waiting for 20 lines.
  result="$(mktemp)"
  timeout 45s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "script -qc \"luna-send -i -a com.webos.appInstallService luna://com.webos.appInstallService/dev/install '{\\\"id\\\":\\\"$APP_ID\\\",\\\"ipkUrl\\\":\\\"/tmp/$(basename "$f")\\\",\\\"subscribe\\\":true}'\" /dev/null" | tee "$result" || status=$?
  if grep -Eq '"returnValue"[[:space:]]*:[[:space:]]*false|"status"[[:space:]]*:[[:space:]]*"(FAILED|failed)"' "$result"; then
    rm -f "$result"; die 'installer reported failure'
  fi
  rm -f "$result"
  if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then die "installer transport failed ($status)"; fi
  echo 'Verifying installed package...'
  tv_ssh "test -x $APPDIR/webzy && test -s $APPDIR/appfont.ttf && test -s $APPDIR/ca-bundle.crt && test -d $APPDIR/lib" || die 'full application installation failed'
  # Verify executable and application assets against the local package.
  for asset in webzy appinfo.json icon.png largeIcon.png webzy.png relay.txt; do
    case "$asset" in webzy) local_file="$BIN";; appinfo.json|icon.png|largeIcon.png|webzy.png) local_file="$ROOT/build/pkg/$asset";; *) local_file="$STAGE/$asset";; esac
    expected="$(sha256sum "$local_file" | cut -d' ' -f1)"
    actual="$(tv_ssh "sha256sum $APPDIR/$asset" | cut -d' ' -f1)"
    [ "$expected" = "$actual" ] || die "installed $asset does not match the build"
  done
  if [ -f "$STAGE/feed-fixture.bin" ]; then
    expected="$(sha256sum "$STAGE/feed-fixture.bin" | cut -d' ' -f1)"
    actual="$(tv_ssh "sha256sum $APPDIR/feed-fixture.bin" | cut -d' ' -f1)"
    [ "$expected" = "$actual" ] || die 'installed feed fixture does not match the build'
  else
    tv_ssh "rm -f $APPDIR/feed-fixture.bin"
  fi
  if [ -f "$STAGE/demux-fixture.mkv" ]; then
    expected="$(sha256sum "$STAGE/demux-fixture.mkv" | cut -d' ' -f1)"
    actual="$(tv_ssh "sha256sum $APPDIR/demux-fixture.mkv" | cut -d' ' -f1)"
    [ "$expected" = "$actual" ] || die 'installed demux fixture does not match the build'
  else
    tv_ssh "rm -f $APPDIR/demux-fixture.mkv"
  fi
  for local_file in "$STAGE"/matrix-*.bin "$STAGE"/fallback-*.mkv; do
    [ -f "$local_file" ] || continue
    asset="$(basename "$local_file")"
    expected="$(sha256sum "$local_file" | cut -d' ' -f1)"
    actual="$(tv_ssh "sha256sum $APPDIR/$asset" | cut -d' ' -f1)"
    [ "$expected" = "$actual" ] || die "installed $asset does not match"
  done
  tv_ssh "rm -f /tmp/$(basename "$f"); mkdir -p $RUNDIR; chmod 1777 $RUNDIR"
  echo "[PASS] Installed package integrity"
  "$0" install-tests
}
case "${1:-all}" in
  info) tv_ssh 'uname -a; cat /etc/os-release 2>/dev/null; nyx-cmd OSInfo query webos_release webos_build_id webos_name 2>/dev/null; ls /usr/lib/libSDL2* 2>/dev/null' ;;
  compatibility)
    # Read-only: never launch/close Webzy, modify the sandbox or collect account data.
    timeout 25s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" 'echo "=== Firmware ==="; uname -m; nyx-cmd OSInfo query webos_release webos_build_id webos_name 2>/dev/null || true; if test -r /usr/lib/os-release; then grep -E "^(NAME|VERSION|VERSION_ID)=" /usr/lib/os-release; elif test -r /etc/os-release; then grep -E "^(NAME|VERSION|VERSION_ID)=" /etc/os-release; fi; echo "=== Native libraries ==="; for f in /usr/lib/libplayerAPIs.so* /usr/lib/libAcbAPI.so* /usr/lib/libSDL2* /usr/lib/libNDL_media.so*; do test ! -e "$f" || ls -ld "$f"; done; echo "=== Installed app and current configuration metadata ==="; ls -ld /media/developer/apps/usr/palm/applications/io.github.comicox.webzy /media/developer/temp/io.github.comicox.webzy-config /tmp/io.github.comicox.webzy 2>/dev/null || true; if test -r /media/developer/apps/usr/palm/applications/io.github.comicox.webzy/appinfo.json; then grep -E "(id|version)\"[[:space:]]*:" /media/developer/apps/usr/palm/applications/io.github.comicox.webzy/appinfo.json; fi; echo "=== Startup / playback milestones (latest / previous app log) ==="; for f in /tmp/io.github.comicox.webzy/webzy.log /tmp/io.github.comicox.webzy/webzy.log.1; do if test -r "$f" && test ! -L "$f"; then echo "$f"; grep -E "TV startup:|TV configuration directory unavailable or not private|Webzy starting;|SDL_Init:|TTF_Init:|SDL_CreateWindow:|SDL_CreateRenderer:|No font found|JPEG/PNG initialization failed|Native compat:|Native playback source |Native playback pipeline error=|Native lifecycle (destroyed|unload=)" "$f" | tail -n 100; fi; done; echo "=== Kernel crash messages (if available) ==="; dmesg 2>/dev/null | grep -Ei "webzy.*(segfault|fault|trap|killed process)|(segfault|fault|trap|killed process).*webzy" | tail -n 15; true' ;;
  package) build; ipk ;;
  build) build ;;
  conformance) "$ROOT/scripts/test-webos-tooling.sh" ;;
  install|deploy) install ;;
  launcher) install launcher; "$0" launcher-install ;;
  launcher-package|launcher-bootstrap|launcher-run|launcher-home|launcher-home-restore|launcher-enable|launcher-disable|launcher-live-disable|launcher-service-status|launcher-artwork-status|launcher-install|launcher-status|launcher-remove|input-register|input-remove)
    [[ "$#" == 1 ]] || die 'launcher commands take no extra arguments'
    case "$1" in
      launcher-package) "$ROOT/scripts/webos-bar.sh" package ;;
      launcher-bootstrap) "$ROOT/scripts/webos-bar.sh" bootstrap ;;
      launcher-run) exec "$ROOT/scripts/webos-bar.sh" run ;;
      launcher-home) exec "$ROOT/scripts/webos-bar.sh" home ;;
      launcher-enable) "$ROOT/scripts/webos-bar.sh" enable ;;
      launcher-disable) "$ROOT/scripts/webos-bar.sh" disable ;;
      launcher-live-disable) "$ROOT/scripts/webos-bar.sh" live-disable ;;
      launcher-service-status) "$ROOT/scripts/webos-bar.sh" service-status ;;
      launcher-artwork-status) "$ROOT/scripts/webos-bar.sh" artwork-status ;;
      launcher-home-restore) "$ROOT/scripts/webos-bar.sh" home-restore ;;
      launcher-install) "$ROOT/scripts/webos-bar.sh" install; "$ROOT/scripts/webos-bar.sh" activate-local; "$ROOT/scripts/webos-bar.sh" bootstrap; "$ROOT/scripts/webos-bar.sh" manager-local ;;
      input-register) "$ROOT/scripts/webos-input.sh" register ;;
      launcher-status) "$ROOT/scripts/webos-input.sh" status ;;
      input-remove) "$ROOT/scripts/webos-input.sh" remove ;;
      launcher-remove) "$ROOT/scripts/webos-bar.sh" remove; "$ROOT/scripts/webos-input.sh" remove ;;
    esac ;;
  test|install-tests)
    echo "=== Webzy on-device install tests (headless) ==="
    "$0" check
    expected_version="$(cat "$ROOT/build/webos/webzy-version.txt")"
    [[ "$expected_version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'invalid package version'
    host="root@$(tv_host)"
    [ "$#" -eq 1 ] || die 'usage: deploy-tv.sh install-tests'
    need ffmpeg; need python3
    local_dir="$(mktemp -d)"
    trap 'rm -rf -- "$local_dir"' EXIT
    python3 "$ROOT/tools/make-install-fixtures.py" "$local_dir"
    remote="$(timeout 15s ssh "${SSH_OPTS[@]}" "$host" 'mktemp -d /tmp/webzy-install-check.XXXXXX')"
    [[ "$remote" =~ ^/tmp/webzy-install-check\.[a-zA-Z0-9]+$ ]] || die 'invalid remote temporary directory'
    trap 'rm -rf -- "$local_dir"; timeout 10s ssh "${SSH_OPTS[@]}" "$host" "rm -rf -- $remote" || true' EXIT
    timeout 30s scp "${SSH_OPTS[@]}" "$local_dir"/* "$host:$remote/" || die 'test fixture upload failed'
    timeout 90s ssh "${SSH_OPTS[@]}" "$host" "LD_LIBRARY_PATH=$APPDIR/lib WEBZY_INSTALL_EXPECT_VERSION=$expected_version WEBZY_INSTALL_CHECK=$remote $APPDIR/webzy" || die 'headless install tests failed'
    echo '[PASS] Headless install tests complete' ;;
  check)
    result="$(timeout 20s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "if command -v ldd >/dev/null 2>&1; then LD_LIBRARY_PATH=$APPDIR/lib ldd $APPDIR/webzy; elif test -x /lib/ld-linux.so.3; then LD_LIBRARY_PATH=$APPDIR/lib /lib/ld-linux.so.3 --list $APPDIR/webzy; else echo 'No dependency listing utility; headless executable check verifies runtime loading'; fi")" || die 'runtime dependency inspection failed'; if [ "${WEBZY_VERBOSE:-0}" = 1 ]; then printf '%s\n' "$result"; fi
    if grep -Ei 'not found|undefined symbol' <<< "$result"; then die 'missing firmware dependency'; fi
    echo '[PASS] Dependency inspection' ;;
  logs) tv_ssh "if test -f $RUNDIR/webzy.log; then cat $RUNDIR/webzy.log; else echo No application log; fi" ;;
  run)
    close_app || die 'could not close existing application'
    tv_ssh "mkdir -p $RUNDIR && chmod 1777 $RUNDIR; rm -f $RUNDIR/webzy.log $RUNDIR/probe-request"
    if [ "${WEBZY_RUN_PROBE:-0}" = starfish ]; then
      tv_ssh "printf 'starfish-preflight\\n' > $RUNDIR/probe-request && chmod 666 $RUNDIR/probe-request" || die 'cannot arm Starfish preflight'
    elif [ "${WEBZY_RUN_PROBE:-0}" = demux ]; then
      tv_ssh "test -s $APPDIR/demux-fixture.mkv && printf 'starfish-demux\n' > $RUNDIR/probe-request && chmod 666 $RUNDIR/probe-request" || die 'cannot arm demux probe'
    elif [ "${WEBZY_RUN_PROBE:-0}" = feed ]; then
      tv_ssh "test -s $APPDIR/feed-fixture.bin && printf 'starfish-feed\n' > $RUNDIR/probe-request && chmod 666 $RUNDIR/probe-request" || die 'cannot arm feed probe'
    fi
    tv_ssh "luna-send -n 1 luna://com.webos.applicationManager/launch '{\"id\":\"$APP_ID\"}'"
    echo "streaming $RUNDIR/webzy.log (Ctrl-C stops streaming)"
    tv_ssh "i=0; while ! test -f $RUNDIR/webzy.log && test \$i -lt 15; do sleep 1; i=\$((i+1)); done; if test -f $RUNDIR/webzy.log; then tail -F -n +1 $RUNDIR/webzy.log; else echo 'No application log after 15s; check launch response and dependencies'; exit 1; fi" ;;
  matrix|pcm-matrix|native-suite)
    cases=(h264-ac3 hevc-eac3 h264-aac hevc-dts vp9-ac3 av1-ac3 h264-opus h264-pcm)
    if [ "$1" = pcm-matrix ] || [ "$1" = native-suite ]; then
      WEBZY_PCM_MATRIX=1 "$0" install
      cases=(fallback-dts fallback-truehd fallback-flac fallback-opus)
    elif [ "${WEBZY_MATRIX_DEMUX:-1}" = 1 ]; then
      WEBZY_CODEC_MATRIX=1 WEBZY_DEMUX_FIXTURE=1 "$0" install
      cases+=(demux)
    else
      WEBZY_CODEC_MATRIX=1 "$0" install
    fi
    report="$ROOT/build/webos/$([ "$1" = matrix ] && echo codec-matrix || echo pcm-matrix).log"; : > "$report"
    failures=0
    for codec in "${cases[@]}"; do
      echo "=== $codec ===" | tee -a "$report"
      request="matrix-$codec"; if [ "$codec" = demux ]; then request=starfish-demux; elif [[ "$codec" = fallback-* ]]; then request="$codec"; fi
      close_app
      sleep 1
      timeout 20s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "rm -f $RUNDIR/webzy.log $RUNDIR/probe-request; printf '$request\n' > $RUNDIR/probe-request; chmod 666 $RUNDIR/probe-request; luna-send -n 1 luna://com.webos.applicationManager/launch '{\"id\":\"$APP_ID\"}'" || { echo "FAIL/LAUNCH: $codec" | tee -a "$report"; failures=$((failures+1)); continue; }
      # Deadline bounds the entire case, including SSH failures and native hangs.
      deadline=$((SECONDS+85))
      while (( SECONDS < deadline )); do
        if timeout 5s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "grep -q 'Native diagnostic finished' $RUNDIR/webzy.log 2>/dev/null"; then break; fi
        sleep 1
      done
      case_log="$(timeout 10s ssh "${SSH_OPTS[@]}" "root@$(tv_host)" "cat $RUNDIR/webzy.log 2>/dev/null" || true)"
      printf '%s\n' "$case_log" | tee -a "$report"
      if grep -q 'Native diagnostic finished rc=0' <<< "$case_log"; then
        echo "API PASS: $codec" | tee -a "$report"
      else
        echo "FAIL/TIMEOUT: $codec" | tee -a "$report"; failures=$((failures+1))
      fi
    done
    echo "Matrix report: $report"; grep -E '^(API PASS|FAIL/)' "$report" || true
    if [ "$1" = native-suite ]; then
      # Do not start production playback in a process that has used a diagnostic object.
      close_app; sleep 1
      tv_ssh "rm -f $RUNDIR/webzy.log $RUNDIR/probe-request; luna-send -n 1 luna://com.webos.applicationManager/launch '{\"id\":\"$APP_ID\"}'" || die 'normal launch after suite failed'
      echo "Webzy now has native Direct Play available. Select a Plex movie on the TV; use $0 logs for the playback log."
    fi
    [ "$failures" = 0 ] ;;
  demux) WEBZY_DEMUX_FIXTURE=1 "$0" install; WEBZY_RUN_PROBE=demux "$0" run ;;
  av) WEBZY_AV_FIXTURE=1 "$0" install; WEBZY_RUN_PROBE=feed "$0" run ;;
  feed) WEBZY_FEED_FIXTURE=1 "$0" install; WEBZY_RUN_PROBE=feed "$0" run ;;
  starfish) "$0" install; WEBZY_RUN_PROBE=starfish "$0" run ;;
  native|m7) "$0" install; "$0" run ;;
  all) "$0" install ;;
  uninstall) tv_ssh "script -qc \"luna-send -i -a com.webos.appInstallService luna://com.webos.appInstallService/dev/remove '{\\\"id\\\":\\\"$APP_ID\\\",\\\"subscribe\\\":true}'\" /dev/null | head -20" ;;
  *) echo "usage: $0 {all|build|test|install|run|conformance|info|compatibility|package|deploy|launcher|launcher-package|launcher-bootstrap|launcher-run|launcher-home|launcher-home-restore|launcher-enable|launcher-disable|launcher-live-disable|launcher-service-status|launcher-artwork-status|launcher-install|launcher-status|launcher-remove|input-register|input-remove|install-tests|check|logs|starfish|feed|av|demux|matrix|pcm-matrix|native|m7|native-suite|uninstall}"; exit 1 ;;
esac
