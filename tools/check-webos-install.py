#!/usr/bin/env python3
"""Validate the appInstallService terminal event, not subscription teardown.
GPL-3.0-or-later.
"""
import json
import sys


def installed(lines, app_id):
    complete = False
    for line in lines:
        line = line.strip()
        if not line.startswith('{'):
            continue
        try:
            event = json.loads(line)
        except ValueError:
            return False
        if not isinstance(event, dict):
            return False
        if event.get('returnValue') is False:
            if (complete and event.get('methodName') == 'install'
                    and event.get('errorCode') == -1
                    and event.get('errorText') == 'install has been disconnected.'):
                continue
            return False
        if event.get('status') in ('FAILED', 'failed'):
            return False
        details = event.get('details')
        if event.get('id') == app_id and isinstance(details, dict):
            state = details.get('state')
            if state == 'installed' and event.get('statusValue') == 30:
                complete = True
            elif state in ('failed', 'install failed', 'installation failed'):
                return False
    return complete


if __name__ == '__main__':
    with open(sys.argv[1], encoding='utf-8', errors='replace') as stream:
        if not installed(stream, sys.argv[2]):
            sys.exit('No successful terminal installation event, or installer reported failure.')
