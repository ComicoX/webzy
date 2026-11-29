# Shared helpers. Sourced by the other scripts. GPL-3.0-or-later.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_ID="dev.webzy.app"
WEBOS_SDK="${WEBOS_SDK:-$HOME/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot}"
die() { echo "error: $*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "missing '$1'. On Pop!_OS: sudo apt install ${2:-$1}"; }

# The NDK ships for linux-aarch64 only, so on x86_64 its binaries run under qemu-user.
setup_qemu_env() {
  if [ "$(uname -m)" = "x86_64" ]; then
    if command -v qemu-aarch64-static >/dev/null 2>&1; then
      QEMU_AARCH64="$(command -v qemu-aarch64-static)"
    elif command -v qemu-aarch64 >/dev/null 2>&1; then
      QEMU_AARCH64="$(command -v qemu-aarch64)"
    else
      die "missing AArch64 QEMU. Install qemu-user qemu-user-binfmt (or qemu-user-static on older Ubuntu)."
    fi
    export QEMU_AARCH64
    [ -d /usr/aarch64-linux-gnu ] || die "missing aarch64 libc. sudo apt install libc6-arm64-cross"
    export QEMU_LD_PREFIX=/usr/aarch64-linux-gnu
    # The SDK bundles its own host libs (libisl, libmpc, ...). Hand their directories to the
    # emulated process; QEMU_SET_ENV sets LD_LIBRARY_PATH for the guest only, not for qemu.
    local dirs
    dirs="$(find "$WEBOS_SDK" \( -name 'libisl.so*' -o -name 'libmpc.so*' -o -name 'libmpfr.so*' -o -name 'libgmp.so*' \) \
              -not -path '*/sysroot/*' -printf '%h\n' 2>/dev/null | sort -u | paste -sd:)"
    if [ -n "$dirs" ]; then export QEMU_SET_ENV="LD_LIBRARY_PATH=$dirs"
    else echo "warning: no libisl/libmpc/libmpfr/libgmp found inside $WEBOS_SDK; run scripts/diag-ndk.sh" >&2; fi
  fi
}

# TV address: $TV, else ~/.config/webzy/tv-host (one line). Never hardcoded in the repo.
tv_host() {
  local h="${TV:-}"
  [ -z "$h" ] && [ -f "$HOME/.config/webzy/tv-host" ] && h="$(head -n1 "$HOME/.config/webzy/tv-host" | tr -d '[:space:]')"
  [ -n "$h" ] || die "no TV address. Run: TV=<ip> $0 ...   or   mkdir -p ~/.config/webzy && echo <ip> > ~/.config/webzy/tv-host"
  echo "$h"
}
# Trust first contact; reject changed host keys on subsequent connections.
SSH_OPTS=(-o StrictHostKeyChecking=accept-new -o LogLevel=ERROR -o ConnectTimeout=8)
tv_ssh() { local h; h="$(tv_host)"; ssh "${SSH_OPTS[@]}" "root@$h" "$@"; }

# Relay is a local deployment preference, never committed into the repository.
configure_party_relay() {
  local cfg="${XDG_CONFIG_HOME:-$HOME/.config}/webzy/party-relay" url=''
  if [[ ${WEBZY_PARTY_RELAY+x} ]]; then
    url="$WEBZY_PARTY_RELAY"
  elif [[ -f "$cfg" ]]; then
    IFS= read -r url < "$cfg" || true
  elif [[ -t 0 && -t 2 ]]; then
    read -r -p 'Watch Together relay (wss://host/v1/ws; blank disables): ' url || true
  else
    export WEBZY_PARTY_RELAY=''; return
  fi
  [[ -z "$url" || "$url" =~ ^wss://[^[:space:][:cntrl:]/?#]+(/[^[:space:][:cntrl:]?#]*)?/v1/ws$ ]] || die 'relay must be a secure wss:// URL ending in /v1/ws'
  mkdir -p "$(dirname "$cfg")"
  (umask 077; printf '%s\n' "$url" > "$cfg")
  export WEBZY_PARTY_RELAY="$url"
}

