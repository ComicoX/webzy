#!/usr/bin/env bash
# Optional per-user desktop launcher for the existing local desktop build.
set -euo pipefail
source "$(dirname "$0")/common.sh"
built="$ROOT/build/desktop/webzy"
[ -x "$built" ] || die 'Build the desktop application first: scripts/dev-desktop.sh run'
mkdir -p "$HOME/.local/bin"
bin="$HOME/.local/bin/webzy"
stage="$(mktemp "$HOME/.local/bin/.webzy-install.XXXXXX")"
trap 'rm -f -- "$stage"' EXIT
install -m 755 "$built" "$stage"
mv -fT -- "$stage" "$bin"
install -m 644 "$ROOT/pkg/webzy.png" "$HOME/.local/bin/largeIcon.png"
share="${XDG_DATA_HOME:-$HOME/.local/share}"
mkdir -p "$share/applications" "$share/icons/hicolor/256x256/apps"
install -m 644 "$ROOT/pkg/webzy.png" "$share/icons/hicolor/256x256/apps/webzy.png"
# Desktop Exec arguments require escaping; reject paths with special desktop-entry characters.
case "$bin" in *'"'*|*'\'*|*'`'*|*'$'*|*'%'*|*$'\n'*) die 'Move the checkout to a path without desktop-entry special characters';; esac
cat > "$share/applications/webzy.desktop" <<ENTRY
[Desktop Entry]
Type=Application
Name=Webzy
Comment=Native Plex client with Watch Together
Exec="$bin"
Icon=webzy
Terminal=false
Categories=AudioVideo;Video;Player;
StartupWMClass=webzy
ENTRY
echo "Installed $share/applications/webzy.desktop"
