#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
D=/var/lib/webzy-launcher
[ -f "$D/manager.js" ] || exit 0
nohup /usr/bin/node "$D/manager.js" boot </dev/null >/dev/null 2>&1 &
exit 0
