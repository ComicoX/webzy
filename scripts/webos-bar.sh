#!/usr/bin/env bash
# GPL-3.0-or-later. Optional overlay, reversible Home route and explicit persistence.
set -euo pipefail
source "$(dirname "$0")/common.sh"
BAR_ID=dev.webzy.launcher
BAR_APPDIR="/media/developer/apps/usr/palm/applications/$BAR_ID"
HELPER=/var/lib/webzy-launcher
OUT="$ROOT/build/launcher"
[[ "$#" == 1 ]] || die 'usage: webos-bar.sh {package|install|bootstrap|manager-stop|manager-local|pause|activate-local|run|home|home-restore|enable|disable|live-disable|service-status|artwork-status|remove}'
case "$1" in package|install|bootstrap|manager-stop|manager-local|pause|activate-local|run|home|home-restore|enable|disable|live-disable|service-status|artwork-status|remove) ;; *) die 'usage: webos-bar.sh {package|install|bootstrap|manager-stop|manager-local|pause|activate-local|run|home|home-restore|enable|disable|live-disable|service-status|artwork-status|remove}';; esac
package() {
  need python3
  python3 "$ROOT/tools/package-webzy-bar.py" "$OUT" --glasshouse-port "${WEBZY_GLASSHOUSE_PORT:-8080}"
}
if [[ "$1" == package ]]; then package; exit; fi
need ssh; need timeout
host="root@$(tv_host)"
remote() { timeout 20s ssh "${SSH_OPTS[@]}" "$host" "$1"; }
case "$1" in
 manager-stop)
  if remote "test -f '$HELPER/manager.js'"; then
    # Older builds coupled Live TV to Home routing. Preserve the old choice once,
    # before stopping the old helper or replacing the native IPK.
    remote "set -e; test ! -L '$HELPER'; test \"\$(stat -c %u:%a '$HELPER')\" = 0:700; if test ! -e '$HELPER/live-tv-preference'; then umask 077; if test -f '$HELPER/service-enabled'; then printf on; else printf off; fi > '$HELPER/live-tv-preference'; fi" || die 'could not preserve launcher preference'
    timeout 30s ssh "${SSH_OPTS[@]}" "$host" "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/manager.js' stop" || die 'launcher manager is busy; retry after its current operation'
  fi ;;
 bootstrap)
  need scp; need sha256sum
  "$0" manager-stop
  remote 'test -x /usr/bin/node && /usr/bin/node -e '\''if(!Buffer.alloc || !require("fs").constants.O_NOFOLLOW || !require("fs").constants.O_DIRECTORY)process.exit(1)'\''' || die 'TV Node runtime does not support launcher management'
  staging="$(remote 'umask 077; mktemp -d /tmp/webzy-manager.XXXXXX')"
  [[ "$staging" =~ ^/tmp/webzy-manager\.[A-Za-z0-9]+$ ]] || die 'invalid remote temporary directory'
  trap 'remote "rm -rf -- $staging" >/dev/null 2>&1 || true' EXIT
  timeout 60s scp "${SSH_OPTS[@]}" "$ROOT/launcher/helper/manager.js" "$ROOT/launcher/helper/manager-boot.sh" "$host:$staging/" || die 'manager upload failed'
  for name in manager.js manager-boot.sh; do
    expected="$(sha256sum "$ROOT/launcher/helper/$name" | cut -d' ' -f1)"
    actual="$(remote "sha256sum '$staging/$name'" | cut -d' ' -f1)"
    [[ "$actual" == "$expected" ]] || die "uploaded $name did not match source"
  done
  remote "set -e; test ! -L '$HELPER'; umask 077; mkdir -p '$HELPER'; test \"\$(stat -c %u '$HELPER')\" = 0; chmod 700 '$HELPER'; /usr/bin/node --check '$staging/manager.js'; mv -f '$staging/manager.js' '$staging/manager-boot.sh' '$HELPER/'; chmod 600 '$HELPER/manager.js'; chmod 700 '$HELPER/manager-boot.sh'" || die 'private manager installation failed'
  remote "exec /usr/bin/node '$HELPER/manager.js' start" || die 'manager startup failed'
  echo 'Launcher management service installed; use Settings → App information → Webzy Launcher.'
  ;;
 manager-local)
  version="$(cat "$ROOT/VERSION")"
  [[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'invalid launcher version'
  "$0" manager-stop
  remote "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/manager.js' record-local '$version'" || die 'could not record locally installed launcher version'
  remote "exec /usr/bin/node '$HELPER/manager.js' start" || die 'manager startup failed'
  ;;
 install)
  "$0" manager-stop
  need scp; need sha256sum
  if remote "test -f '$HELPER/service-enabled' -o -f '$HELPER/service.json'"; then "$0" pause; fi
  if remote "test -f '$HELPER/home-backup.json'"; then die 'Stop the Home-key session and run launcher-home-restore before reinstalling'; fi
  ipk="$(package)"
  # The Node runtime is already present on supported modern Glasshouse TVs.
  # Refuse to enable the overlay if its bounded private bridge cannot run.
  remote 'test -x /usr/bin/node && /usr/bin/node -e '\''if(!Buffer.alloc || !require("crypto").timingSafeEqual || !require("fs").constants.O_NOFOLLOW)process.exit(1)'\''' || die 'TV Node runtime does not support the private launcher bridge'
  staging="$(remote 'umask 077; mktemp -d /tmp/webzy-bar.XXXXXX')"
  [[ "$staging" =~ ^/tmp/webzy-bar\.[A-Za-z0-9]+$ ]] || die 'invalid remote temporary directory'
  trap 'remote "rm -rf -- $staging" >/dev/null 2>&1 || true' EXIT
  timeout 60s scp "${SSH_OPTS[@]}" "$ipk" "$OUT/bar-app.sha256" "$ROOT/launcher/helper/bridge.js" "$ROOT/launcher/helper/server.js" "$ROOT/launcher/helper/home.js" "$ROOT/launcher/helper/lifecycle.js" "$ROOT/launcher/helper/service.js" "$ROOT/launcher/helper/boot.sh" "$host:$staging/" || die 'launcher upload failed'
  for name in bridge.js server.js home.js lifecycle.js service.js boot.sh; do
    expected="$(sha256sum "$ROOT/launcher/helper/$name" | cut -d' ' -f1)"
    actual="$(remote "sha256sum '$staging/$name'" | cut -d' ' -f1)"
    [[ "$actual" == "$expected" ]] || die "uploaded launcher $name did not match source"
  done
  # Separate app identity. Never modify Glasshouse or LG's Home files.
  remote "luna-send -n 1 luna://com.webos.applicationManager/closeByAppId '{\"id\":\"$BAR_ID\"}' >/dev/null 2>&1 || true"
  result="$(mktemp)"
  code=0
  timeout 45s ssh "${SSH_OPTS[@]}" "$host" "script -qc \"luna-send -i -a com.webos.appInstallService luna://com.webos.appInstallService/dev/install '{\\\"id\\\":\\\"$BAR_ID\\\",\\\"ipkUrl\\\":\\\"$staging/$(basename "$ipk")\\\",\\\"subscribe\\\":true}'\" /dev/null" | tee "$result" || code=$?
  if ! python3 "$ROOT/tools/check-webos-install.py" "$result" "$BAR_ID"; then rm -f "$result"; die 'launcher installer reported failure'; fi
  rm -f "$result"
  [[ "$code" == 0 || "$code" == 124 ]] || die "launcher installer transport failed ($code)"
  remote "cd '$BAR_APPDIR' && sha256sum -c '$staging/bar-app.sha256'" || die 'installed overlay files do not match the package'
  # Keep executable helper source in a dedicated root-owned directory, NOT in
  # the web app's potentially sandbox-writable directory. Enable is separate.
  remote "set -e; test ! -L '$HELPER'; umask 077; mkdir -p '$HELPER'; test \"\$(stat -c %u '$HELPER')\" = 0; chmod 700 '$HELPER'; /usr/bin/node --check '$staging/bridge.js'; /usr/bin/node --check '$staging/server.js'; /usr/bin/node --check '$staging/home.js'; /usr/bin/node --check '$staging/service.js'; /usr/bin/node --check '$staging/lifecycle.js'; mv -f '$staging/bridge.js' '$staging/server.js' '$staging/home.js' '$staging/lifecycle.js' '$staging/service.js' '$staging/boot.sh' '$HELPER/'; chmod 600 '$HELPER/bridge.js' '$HELPER/server.js' '$HELPER/home.js' '$HELPER/lifecycle.js' '$HELPER/service.js'; chmod 700 '$HELPER/boot.sh'" || die 'private helper installation failed'
  echo 'Webzy Bar installed.'
  ;;
 run)
  # A single foreground SSH invocation owns the session. The helper exits on
  # Back, successful tile activation, Ctrl-C or a ten-minute hard limit.
  echo "Connecting to TV for manual Webzy Bar test (Back or Ctrl-C stops it)..."
  exec timeout --foreground --preserve-status --kill-after=10s 630s ssh -tt "${SSH_OPTS[@]}" "$host" "test -d '$BAR_APPDIR' && test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && test -f '$HELPER/server.js' || { echo 'Webzy Bar/helper missing or unsafe; run launcher-install.' >&2; exit 1; }; exec /usr/bin/node '$HELPER/server.js'"
  ;;
 home)
  # Temporary Home remap uses the existing Glasshouse JS filter, never changes its files.
  echo "Connecting to TV for Home-key test; wait for routing acknowledgement (Ctrl-C stops it)..."
  exec timeout --foreground --preserve-status --kill-after=10s 1830s ssh -tt "${SSH_OPTS[@]}" "$host" "test -d '$BAR_APPDIR' && test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && test -f '$HELPER/server.js' || { echo 'Webzy Bar/helper missing or unsafe; run launcher-install.' >&2; exit 1; }; exec /usr/bin/node '$HELPER/server.js' --home"
  ;;
 enable|disable|pause|activate-local|service-status)
  action="$1"; [[ "$action" != service-status ]] || action=status
  [[ "$action" != pause ]] || action=disable
  [[ "$action" != activate-local ]] || action=enable
  timeout 60s ssh "${SSH_OPTS[@]}" "$host" "(test -d '$BAR_APPDIR' || test '$action' = disable || test '$action' = status) && test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/service.js' '$action'" || die "launcher service $action failed"
  if [[ "$1" == enable || "$1" == disable ]] && remote "test -f '$HELPER/manager.js'"; then
    remote "exec /usr/bin/node '$HELPER/manager.js' sync-mode" || die 'could not synchronize television mode'
  fi
  if [[ "$1" == service-status ]] && remote "test -f '$HELPER/manager.js'"; then
    remote "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/manager.js' status" || echo 'Launcher manager status unavailable.' >&2
  fi
  ;;
 live-disable)
  timeout 60s ssh "${SSH_OPTS[@]}" "$host" "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/manager.js' live-disable-local" || die 'could not disable Live TV replacement; check launcher-service-status' ;;
 artwork-status)
  remote "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/bridge.js'" ;;
 home-restore)
  if remote "test -f '$HELPER/service-enabled' -o -f '$HELPER/service.json'"; then "$0" disable; fi
  timeout --foreground --kill-after=5s 25s ssh -tt "${SSH_OPTS[@]}" "$host" "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && /usr/bin/node '$HELPER/home.js' restore" || die 'Home restore failed; select Glasshouse Bar again in the dashboard'
  ;;
 remove)
  if remote "test -f '$HELPER/manager.js'"; then
    timeout 30s ssh "${SSH_OPTS[@]}" "$host" "test ! -L '$HELPER' && test \"\$(stat -c %u:%a '$HELPER')\" = 0:700 && exec /usr/bin/node '$HELPER/manager.js' remove" || die 'launcher manager removal failed'
  fi
  if remote "test -f '$HELPER/service-enabled' -o -f '$HELPER/service.json'"; then "$0" pause; fi
  if remote "test -f '$HELPER/home-backup.json'"; then "$0" home-restore; fi
  # Disable/remove only our own overlay and helper. No changes to Glasshouse.
  remote "luna-send -n 1 luna://com.webos.applicationManager/closeByAppId '{\"id\":\"$BAR_ID\"}' >/dev/null 2>&1 || true"
  if remote "test -d '$BAR_APPDIR'"; then
    code=0
    timeout 45s ssh "${SSH_OPTS[@]}" "$host" "script -qc \"luna-send -i -a com.webos.appInstallService luna://com.webos.appInstallService/dev/remove '{\\\"id\\\":\\\"$BAR_ID\\\",\\\"subscribe\\\":true}'\" /dev/null" || code=$?
    [[ "$code" == 0 || "$code" == 124 ]] || die 'overlay removal transport failed'
    remote "test ! -d '$BAR_APPDIR'" || die 'overlay removal not confirmed'
  fi
  remote "test ! -L '$HELPER' && rm -f '$HELPER/bridge.js' '$HELPER/server.js' '$HELPER/home.js' '$HELPER/lifecycle.js' '$HELPER/service.js' '$HELPER/boot.sh' '$HELPER/service.log' '$HELPER/service-ready' '$HELPER/manager.js' '$HELPER/manager-boot.sh' '$HELPER/manager-state.json' '$HELPER/manager-result.json' '$HELPER/manager.log' '$HELPER/manager-ready' '$HELPER/manager.json' '$HELPER/live-tv-preference'; if test -d '$HELPER'; then rmdir '$HELPER'; fi" || die 'could not remove launcher helper'
  echo 'Webzy Bar removed.'
  ;;
esac
