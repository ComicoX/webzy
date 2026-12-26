# Shared helpers. Sourced by the other scripts. GPL-3.0-or-later.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_ID="io.github.comicox.webzy"
WEBOS_SDK="${WEBOS_SDK:-$HOME/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot}"
die() { echo "error: $*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "missing '$1'. On Pop!_OS: sudo apt install ${2:-$1}"; }

# Keep the existing WEBZY_JOBS override; otherwise use the host's available CPUs.
build_jobs() {
  local jobs="${WEBZY_JOBS:-$(nproc)}"
  [[ "$jobs" =~ ^[1-9][0-9]*$ ]] || die 'WEBZY_JOBS must be a positive integer'
  printf '%s\n' "$jobs"
}

# Opt-in by installation, not a required dependency. Clearing the launcher also
# clears a previously cached CMake setting when WEBZY_CCACHE=0 or ccache is absent.
configure_ccache() {
  CMAKE_CACHE_ARGS=(-DCMAKE_CXX_COMPILER_LAUNCHER=)
  if [[ "${WEBZY_CCACHE:-1}" != 0 ]] && command -v ccache >/dev/null 2>&1; then
    export CCACHE_COMPILERCHECK=content
    CMAKE_CACHE_ARGS=("-DCMAKE_CXX_COMPILER_LAUNCHER=$(command -v ccache)")
  fi
}

# The SDK is relocatable. Identify the actual compiler and target libc, not just
# the directory name; changing the SDK in place must invalidate cached outputs.
webos_toolchain_key() {
  local cc="$WEBOS_SDK/bin/arm-webos-linux-gnueabi-gcc" sysroot="$1"
  {
    printf '%s\n' "$WEBOS_SDK" "$sysroot"
    sha256sum "$cc" "$sysroot/lib/libc.so.6"
    if [[ -f "$cc.br_real" ]]; then sha256sum "$cc.br_real"; fi
    local cxx="$WEBOS_SDK/bin/arm-webos-linux-gnueabi-g++"
    sha256sum "$cxx"
    if [[ -f "$cxx.br_real" ]]; then sha256sum "$cxx.br_real"; fi
  } | sha256sum | cut -d' ' -f1
}

# Log each expensive stage separately so CI and local builds reveal bottlenecks.
build_stage() {
  local stage="$1" start=$SECONDS
  shift
  printf '\n== %s ==\n' "$stage" >&2
  "$@"
  printf '== %s completed in %ss ==\n' "$stage" "$((SECONDS-start))" >&2
}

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
  local cfg="${XDG_CONFIG_HOME:-$HOME/.config}/webzy/party-relay" url='' save=1
  if [[ ${WEBZY_PARTY_RELAY+x} ]]; then
    url="$WEBZY_PARTY_RELAY"
  elif [[ -f "$cfg" ]]; then
    IFS= read -r url < "$cfg" || true
    save=0
  elif [[ -t 0 && -t 2 ]]; then
    read -r -p 'Watch Together relay (wss://host/v1/ws; blank disables): ' url || true
  else
    export WEBZY_PARTY_RELAY=''; return
  fi
  [[ -z "$url" || "$url" =~ ^wss://[^[:space:][:cntrl:]/?#]+(/[^[:space:][:cntrl:]?#]*)?/v1/ws$ ]] || die 'relay must be a secure wss:// URL ending in /v1/ws'
  if [[ "$save" = 1 ]]; then
    mkdir -p "$(dirname "$cfg")"
    (umask 077; printf '%s\n' "$url" > "$cfg")
  fi
  export WEBZY_PARTY_RELAY="$url"
}

