#!/usr/bin/env python3
"""Generate the two updater manifests from actual, validated release artifacts."""
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

MAX_PACKAGE = 128 * 1024 * 1024
APP = 'dev.webzy.app'


def digest(path):
    with path.open('rb') as stream:
        h = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
        return h.hexdigest()


def generate(directory, version):
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', version):
        raise ValueError('Invalid stable version')
    tv = directory / f'webzy-{version}-webos-arm.ipk'
    linux = directory / f'webzy-{version}-linux-x86_64'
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
    # Already shipped desktop clients only accept the old executable basename.
    legacy_linux = directory / 'webzy-linux-x86_64'
    shutil.copy2(linux, legacy_linux)
    manifests = {
        f'{APP}-{version}.manifest.json': dict(id=APP, version=version, ipkUrl=tv.name, ipkHash={'sha256': digest(tv)}),
        f'{APP}-{version}.linux-x86_64.manifest.json': dict(id=APP, version=version, platform='linux-x86_64', file=linux.name, sha256=digest(linux)),
        f'{APP}.manifest.json': dict(id=APP, version=version, ipkUrl=tv.name, ipkHash={'sha256': digest(tv)}),
        f'{APP}.linux-x86_64.manifest.json': dict(id=APP, version=version, platform='linux-x86_64', file=legacy_linux.name, sha256=digest(legacy_linux)),
    }
    for name, manifest in manifests.items():
        (directory / name).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    assets = sorted(p for p in directory.iterdir() if p.is_file() and not p.is_symlink() and p.name != f'webzy-{version}-SHA256SUMS.txt')
    (directory / f'webzy-{version}-SHA256SUMS.txt').write_text(''.join(f'{digest(p)}  {p.name}\n' for p in assets), encoding='utf-8')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('Usage: make-release-assets.py DIST VERSION')
    try:
        generate(Path(sys.argv[1]), sys.argv[2])
    except (ValueError, OSError) as e:
        sys.exit(str(e))
