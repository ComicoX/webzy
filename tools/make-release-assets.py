#!/usr/bin/env python3
"""Generate updater manifests from actual, validated release artifacts."""
import hashlib
import json
import re
import sys
import zipfile
from windows_release import validate_zip
from pathlib import Path

MAX_PACKAGE = 128 * 1024 * 1024
APP = 'io.github.comicox.webzy'
LEGACY_APP = 'dev.webzy.app'


def digest(path):
    with path.open('rb') as stream:
        h = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
        return h.hexdigest()


def generate(directory, version, *, require_windows=False):
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', version):
        raise ValueError('Invalid stable version')
    tv = directory / f'webzy-{version}-webos-arm.ipk'
    # Use the basename accepted by both current and older Linux updaters.
    linux = directory / 'webzy-linux-x86_64'
    for path in (tv, linux):
        if not path.is_file() or path.is_symlink() or not 0 < path.stat().st_size <= MAX_PACKAGE:
            raise ValueError(f'Missing, invalid or oversized update asset: {path}')
    with tv.open('rb') as stream:
        if stream.read(8) != b'!<arch>\n':
            raise ValueError('TV asset is not an IPK archive')
    with linux.open('rb') as stream:
        header = stream.read(20)
        if len(header) != 20 or header[:6] != b'\x7fELF\x02\x01' or header[18:20] != b'\x3e\x00':
            raise ValueError('Linux asset is not an x86-64 ELF')
    manifests = {
        f'{APP}-{version}.manifest.json': dict(id=APP, version=version, ipkUrl=tv.name, ipkHash={'sha256': digest(tv)}),
        f'{APP}-{version}.linux-x86_64.manifest.json': dict(id=APP, version=version, platform='linux-x86_64', file=linux.name, sha256=digest(linux)),
        f'{APP}.manifest.json': dict(id=APP, version=version, ipkUrl=tv.name, ipkHash={'sha256': digest(tv)}),
        f'{APP}.linux-x86_64.manifest.json': dict(id=APP, version=version, platform='linux-x86_64', file=linux.name, sha256=digest(linux)),
    }
    # Tagged publication requires Windows as well. Local candidate generation
    # can still validate a Linux/TV-only directory.
    windows = directory / f'webzy-{version}-windows-x86_64.zip'
    if windows.exists() or windows.is_symlink():
        validate_zip(windows)
        manifest_name = f'{APP}-{version}.windows-x86_64.manifest.json'
        expected = dict(id=APP, version=version, platform='windows-x86_64', file=windows.name, sha256=digest(windows))
        if require_windows:
            manifest = directory / manifest_name
            if not manifest.is_file() or manifest.is_symlink() or json.loads(manifest.read_text(encoding='utf-8')) != expected:
                raise ValueError('Missing or inconsistent Windows build manifest')
        manifests[manifest_name] = expected
    elif require_windows:
        raise ValueError("Missing required Windows ZIP")
    elif (directory / f'{APP}-{version}.windows-x86_64.manifest.json').exists():
        raise ValueError('Windows manifest present without its ZIP')
    # Older desktop releases validate their original manifest identity.
    for name, manifest in list(manifests.items()):
        if manifest.get('platform'):
            manifests[name.replace(APP, LEGACY_APP, 1)] = dict(manifest, id=LEGACY_APP)
    # Old TV updaters can only replace their own application. Give them a real
    # old-ID bridge, never an old-ID manifest pointing at the new-ID IPK.
    bridge = directory / f'webzy-{version}-webos-migration.ipk'
    if bridge.exists() or bridge.is_symlink():
        if bridge.is_symlink() or not bridge.is_file() or not 0 < bridge.stat().st_size <= MAX_PACKAGE:
            raise ValueError('Invalid migration IPK')
        with bridge.open('rb') as stream:
            if stream.read(8) != b'!<arch>\n':
                raise ValueError('Migration asset is not an IPK archive')
        legacy = dict(id=LEGACY_APP, version=version, ipkUrl=bridge.name, ipkHash={'sha256': digest(bridge)})
        manifests[f'{LEGACY_APP}-{version}.manifest.json'] = legacy
        manifests[f'{LEGACY_APP}.manifest.json'] = legacy
    elif require_windows:
        raise ValueError('Missing required webOS migration IPK')
    for name, manifest in manifests.items():
        (directory / name).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    assets = sorted(p for p in directory.iterdir() if p.is_file() and not p.is_symlink() and p.name != f'webzy-{version}-SHA256SUMS.txt')
    (directory / f'webzy-{version}-SHA256SUMS.txt').write_text(''.join(f'{digest(p)}  {p.name}\n' for p in assets), encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or (len(sys.argv) == 4 and sys.argv[3] != '--require-windows'):
        sys.exit('Usage: make-release-assets.py DIST VERSION [--require-windows]')
    try:
        generate(Path(sys.argv[1]), sys.argv[2], require_windows=len(sys.argv) == 4)
    except (ValueError, OSError, zipfile.BadZipFile) as e:
        sys.exit(str(e))
