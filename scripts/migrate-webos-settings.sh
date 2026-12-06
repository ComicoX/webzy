#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit rooted-TV recovery, never called by the app or updater. Keep the
# allowlist aligned with the native migration implementation.
set -eu
umask 077
fail() { echo "$*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || fail 'Explicit settings migration requires an authorized root SSH session.'
base=/media/developer/temp
old=$base/dev.webzy.app-config
new=$base/io.github.comicox.webzy-config
for p in "$old" "$new"; do
    [ -d "$p" ] && [ ! -L "$p" ] && [ "$(stat -c %a "$p")" = 700 ] || fail 'Both apps must have initialized their own private configuration directory.'
done
old_uid=$(stat -c %u "$old")
new_owner=$(stat -c %u:%g "$new")
[ "${new_owner%%:*}" != 0 ] || fail 'New configuration must be initialized by the native app, not root.'
# Do not move files under a running app or copy from a mutable live session.
for app in dev.webzy.app io.github.comicox.webzy; do
    luna-send -n 1 -w 5000 luna://com.webos.applicationManager/closeByAppId "{\"id\":\"$app\"}" >/dev/null 2>&1 || true
done
running() {
    for exe in /proc/[0-9]*/exe; do
        p=$(readlink "$exe" 2>/dev/null || true)
        case "$p" in */dev.webzy.app/webzy|*/io.github.comicox.webzy/webzy|*/dev.webzy.app/webzy\ \(deleted\)|*/io.github.comicox.webzy/webzy\ \(deleted\)) return 0;; esac
    done
    return 1
}
i=0
while running; do
    [ "$i" -lt 15 ] || fail 'Webzy is still running; stop the launcher and both apps, then retry.'
    sleep 1; i=$((i+1))
done
stage=$(mktemp -d "$base/webzy-settings-import.XXXXXX")
backup=''
restore() {
    if [ -n "$backup" ] && [ -d "$backup/config" ] && [ ! -e "$new" ]; then mv "$backup/config" "$new" || true; fi
    if [ -n "$stage" ] && [ -d "$stage" ]; then rm -rf -- "$stage"; fi
}
trap restore EXIT
trap 'exit 1' HUP INT TERM
# Fixed allowlist. No root-owned launcher requests or temporary/cache files.
for name in auth.json emby-auth.json settings.json profile-settings.json library-preferences.json preferred-versions.json preferred-providers.json server-quality.json progress-sync.json emby-playback-choices.json channel-favorites.json last-live-channel.json party-relay; do
    src=$old/$name
    [ ! -L "$src" ] || fail 'Legacy configuration contains a symbolic link; migration refused.'
    [ -e "$src" ] || continue
    [ -f "$src" ] && [ "$(stat -c %u "$src")" = "$old_uid" ] && [ "$(stat -c %h "$src")" = 1 ] && [ "$(stat -c %a "$src")" = 600 ] && [ "$(stat -c %s "$src")" -le 16777216 ] || fail 'Unexpected legacy configuration file type, owner, mode or size; migration refused.'
    cp -P "$src" "$stage/$name"
    [ -f "$stage/$name" ] && [ ! -L "$stage/$name" ] || fail 'Invalid copied settings file.'
    chmod 600 "$stage/$name"; chown "$new_owner" "$stage/$name"
done
printf 1 > "$stage/package-migration-pending"
chmod 600 "$stage/package-migration-pending"
chown "$new_owner" "$stage/package-migration-pending"
# Retain a root-private backup of the entire existing new-ID configuration.
# Neither the old directory nor its owner/mode is changed.
running && fail 'Webzy restarted during migration; stop the launcher and retry.'
[ "$(stat -c %u:%g "$new")" = "$new_owner" ] && [ ! -L "$new" ] || fail 'New configuration changed during migration.'
backup=$(mktemp -d "$base/webzy-new-config-backup.XXXXXX")
mv "$new" "$backup/config"
chown "$new_owner" "$stage"
mv "$stage" "$new"
stage=''
echo "Private settings copied. Previous new-ID configuration retained in $backup/config; old-ID configuration unchanged."
echo 'Open the new Webzy app and verify both accounts and playback before removing the old app.'
