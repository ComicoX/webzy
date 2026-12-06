#!/usr/bin/env bash
# GPL-3.0-or-later. Optional webOS virtual-input acceptance probe.
# No persistent TV helper, firmware patch, tuner spoof or global key remapping.
set -euo pipefail
source "$(dirname "$0")/common.sh"
[[ "$#" == 1 ]] || die 'usage: webos-input.sh {register|status|remove}'
case "$1" in register|status|remove) ;; *) die 'usage: webos-input.sh {register|status|remove}';; esac
need python3; need timeout; need ssh
host="root@$(tv_host)"
appdir="/media/developer/apps/usr/palm/applications/$APP_ID"
remote() { timeout 20s ssh "${SSH_OPTS[@]}" "$host" "$1"; }
# Use the normal available Luna client; never pass a fabricated service identity.
# The API path and payload are fixed, not interpolated from user input.
eim() {
  local method="$1" payload="$2" result
  result="$(remote "if command -v luna-send-pub >/dev/null 2>&1; then exec luna-send-pub -n 1 luna://com.webos.service.eim/$method '$payload'; else exec luna-send -n 1 luna://com.webos.service.eim/$method '$payload'; fi")" || die "EIM $method transport failed; use launcher-status to inspect the TV before retrying"
  printf '%s\n' "$result" | python3 -c '
import json, sys
try:
    response = json.load(sys.stdin)
except (ValueError, UnicodeError):
    sys.exit("Invalid EIM response (no successful acknowledgement)")
if not isinstance(response, dict) or response.get("returnValue") is not True:
    print(json.dumps(response, ensure_ascii=True), file=sys.stderr)
    sys.exit("EIM did not acknowledge the request")
print(json.dumps(response, ensure_ascii=True, indent=2))
' || die "EIM $method was not confirmed"
}
case "$1" in
  register)
    manifest="$(remote "test -x '$appdir/webzy' && cat '$appdir/appinfo.json'")" || die 'Install the updated Webzy application first'
    printf '%s\n' "$manifest" | python3 -c '
import json, sys
try:
    app = json.load(sys.stdin)
except (ValueError, UnicodeError):
    sys.exit("Invalid installed appinfo.json")
if not isinstance(app, dict) or app.get("id") != "io.github.comicox.webzy" or app.get("type") != "native" or app.get("main") != "webzy" or app.get("supportGIP") is not True:
    sys.exit("Installed Webzy manifest does not advertise virtual input support; rebuild/install Webzy first")
' || die 'virtual input registration refused'
    # Preserve the already-confirmed input and its firmware-selected state.
    status="$(eim getAllInputStatus '{}')"
    registration="$(printf '%s\n' "$status" | python3 -c '
import json, sys
value = json.load(sys.stdin).get("devices")
if not isinstance(value, list):
    sys.exit("EIM status did not include a device list")
print("present" if any(isinstance(d, dict) and d.get("id") == "MVPD_IP-io.github.comicox.webzy" and d.get("appId") == "io.github.comicox.webzy" for d in value) else "absent")
')" || die 'Could not inspect existing Webzy registration'
    if [[ "$registration" == present ]]; then
      echo 'Webzy IP application input already registered; preserving it.'
    else
      echo 'Registering Webzy as an IP application input (not the LG tuner)...'
      eim addDevice '{"appId":"io.github.comicox.webzy","pigImage":"","mvpdIcon":"","type":"MVPD_IP","showPopup":false,"label":"Webzy","description":"Webzy network media"}'
    fi
    echo 'Registration acknowledged. This diagnostic does not enable dedicated television mode.'
    ;;
  status)
    echo 'Current EIM input status (firmware-defined fields):'
    eim getAllInputStatus '{}'
    ;;
  remove)
    status="$(eim getAllInputStatus '{}')"
    registration="$(printf '%s\n' "$status" | python3 -c '
import json, sys
value = json.load(sys.stdin).get("devices")
if not isinstance(value, list): sys.exit("EIM status did not include a device list")
print("present" if any(isinstance(d, dict) and d.get("id") == "MVPD_IP-io.github.comicox.webzy" and d.get("appId") == "io.github.comicox.webzy" for d in value) else "absent")
')" || die 'Could not inspect existing Webzy registration'
    if [[ "$registration" == present ]]; then eim deleteDevice '{"appId":"io.github.comicox.webzy"}'; fi
    remote "rm -f '$appdir/live-service.enabled'" || die 'Input removed but television mode marker could not be removed'
    echo 'Webzy input removal acknowledged. Manage dedicated mode in Webzy Settings.'
    ;;
esac
