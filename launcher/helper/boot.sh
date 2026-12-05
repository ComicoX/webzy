#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Homebrew Channel run-parts hook. Never block boot or tune Live TV.
D=/var/lib/webzy-launcher
[ -f "$D/service-enabled" ] && [ -f "$D/service.js" ] || exit 0
nohup /usr/bin/node "$D/service.js" boot </dev/null >/dev/null 2>&1 &
exit 0
