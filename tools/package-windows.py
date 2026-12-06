#!/usr/bin/env python3
"""Create a Windows release candidate ZIP and platform-specific SHA-256 manifest.
Run only after native/Wine acceptance and dependency redistribution review.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import tempfile
import zipfile
from windows_release import validate_zip, valid_name, MAX_UNPACKED, MAX_ZIP, MARKER, MARKER_CONTENTS


def package(build, output, version):
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', version):
        raise ValueError('Invalid stable version')
    if (build / 'webzy-version.txt').read_text().strip() != version or (build / 'webzy_build_id.h').read_text().strip() != f'#pragma once\n#define WEBZY_BUILD_ID "{version}"':
        raise ValueError('Build must use the requested stable release identity')
    portable = build / 'portable'
    if (portable / '.webzy-development-bundle').exists() or (portable / MARKER).read_bytes() != MARKER_CONTENTS:
        raise ValueError('Use explicitly audited release staging, not a local development bundle')
    files = sorted(portable.iterdir())
    if len(files) > 512 or any(not p.is_file() or p.is_symlink() or not valid_name(p.name) for p in files) or sum(p.stat().st_size for p in files) > MAX_UNPACKED:
        raise ValueError('Invalid portable release files')
    output.mkdir(parents=True, exist_ok=True)
    name = f'webzy-{version}-windows-x86_64.zip'
    with tempfile.TemporaryDirectory(dir=output) as temp:
        tmp = Path(temp) / name
        with zipfile.ZipFile(tmp, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for path in files:
                z.write(path, path.name)
        validate_zip(tmp)
        h = hashlib.sha256()
        with tmp.open('rb') as f:
            for block in iter(lambda: f.read(1024 * 1024), b''):
                h.update(block)
        manifest = dict(id='io.github.comicox.webzy', version=version, platform='windows-x86_64', file=name, sha256=h.hexdigest())
        manifest_name = f'io.github.comicox.webzy-{version}.windows-x86_64.manifest.json'
        (Path(temp) / manifest_name).write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf-8')
        tmp.replace(output / name)
        (Path(temp) / manifest_name).replace(output / manifest_name)
    print(f'Windows release candidate: {output / name}')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--version', required=True)
    args = p.parse_args()
    try:
        package(args.build, args.output, args.version)
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        p.exit(1, f'{exc}\n')
