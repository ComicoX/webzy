#!/usr/bin/env python3
"""Keep installer downloads separate from the exact dependency build materials."""
import argparse
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def prepare(dist, version, out, repo):
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', version):
        raise ValueError('Invalid release version')
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repo):
        raise ValueError('Invalid GitHub repository')
    if (ROOT / 'VERSION').read_text().strip() != version:
        raise ValueError('VERSION must match the stable tag for automatic source archives')
    prefix = f'webzy-{version}'
    app = f'io.github.comicox.webzy-{version}'
    launcher = f'dev.webzy.launcher-{version}'
    installers = [
        'webzy-linux-x86_64', f'{prefix}-windows-x86_64.zip',
        f'{prefix}-webos-arm.ipk', f'{prefix}-webos-migration.ipk', f'{prefix}-webos-launcher.ipk',
        f'{prefix}-webos-launcher-helper.json', f'{launcher}.manifest.json',
        f'{app}.windows-x86_64.manifest.json',
    ]
    sources = [f'{prefix}-windows-build-materials.tar', f'{prefix}-webos-build-materials.tar.gz']
    # The inventories/notices are already inside the Windows materials archive.
    # Keep the independent build-job checks, but don't upload duplicate reports.
    reports = [f'{prefix}-{suffix}' for suffix in (
        'linux-runtime-dependencies.txt', 'webos-libraries.txt', 'webos-ipk-contents.txt',
        'windows-runtime-dependencies.tsv', 'windows-source-inventory.tsv', 'windows-notices.tar.gz')]
    for name in installers + sources + reports:
        path = dist / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise ValueError(f'Missing or invalid release input: {name}')
    assets = out / 'release-assets'
    materials = out / 'release-sources'
    assets.mkdir()
    materials.mkdir()
    # Use rename when possible and copy only across filesystems (runner temp and
    # workspace may be on different volumes). No giant duplicate source archive.
    for names, target in ((installers, assets), (sources, materials)):
        for name in names:
            shutil.move(str(dist / name), str(target / name))
    subprocess.run([sys.executable, str(ROOT / 'tools/make-release-assets.py'),
                    str(assets), version, '--require-windows'], check=True)
    (materials / f'{prefix}-source-SHA256SUMS.txt').write_text(
        ''.join(f'{digest(materials / name)}  {name}\n' for name in sorted(sources)), encoding='utf-8')
    # Use the normal changelog first, since the in-app updater reads the body.
    base = f'https://github.com/{repo}/releases/download/v{version}'
    source_url = f'https://github.com/{repo}/releases/tag/sources-v{version}'
    notes = subprocess.check_output([sys.executable, str(ROOT / 'tools/release-notes.py'), 'v'+version], text=True)
    (out / 'release-notes.md').write_text(notes + f'''
## Downloads

| Platform | Download |
| --- | --- |
| LG webOS | [{prefix}-webos-arm.ipk]({base}/{prefix}-webos-arm.ipk) |
| Windows x86-64 | [{prefix}-windows-x86_64.zip]({base}/{prefix}-windows-x86_64.zip) |
| Linux x86-64 | [webzy-linux-x86_64]({base}/webzy-linux-x86_64) |

Use the [SHA-256 checksums]({base}/{prefix}-SHA256SUMS.txt) to verify downloads. The remaining assets are used by the in-app updater and optional Webzy Launcher. Existing LG installations under `dev.webzy.app` receive the usable compatibility package through the normal update. Its explicit update installs the new-ID app; keep the old app and private settings until the new app launches and playback works. New installations use the main IPK above. Old-ID manifest aliases are retained solely for previously installed updaters.

Webzy source: GitHub's automatic **Source code (zip)** or **Source code (tar.gz)** below. [Exact bundled dependency sources, notices and relinking materials]({source_url}).
''', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dist', type=Path)
    parser.add_argument('version')
    parser.add_argument('out', type=Path)
    parser.add_argument('repo')
    args = parser.parse_args()
    try:
        prepare(args.dist, args.version, args.out, args.repo)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
