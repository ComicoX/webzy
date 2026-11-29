#!/usr/bin/env bash
# Optional per-user desktop launcher for the existing local desktop build.
set -euo pipefail
source "$(dirname "$0")/common.sh"
bin="$ROOT/build/desktop/webzy"
[ -x "$bin" ] || die 'Build the desktop application first: scripts/dev-desktop.sh run'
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
