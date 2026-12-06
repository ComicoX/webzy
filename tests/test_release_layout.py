#!/usr/bin/env python3
"""Exercise the shared publication layout without platform builds or network access."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from ipk_fixture import make_ipks

ROOT = Path(__file__).resolve().parents[1]
VERSION = (ROOT / 'VERSION').read_text().strip()
PREFIX = f'webzy-{VERSION}'
APP = f'io.github.comicox.webzy-{VERSION}'
LAUNCHER = f'dev.webzy.launcher-{VERSION}'


def run(tool, *args, check=True):
    return subprocess.run([sys.executable, str(ROOT / 'tools' / tool), *map(str, args)],
                          capture_output=True, text=True, check=check)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    build = root / 'build'
    portable = build / 'portable'
    portable.mkdir(parents=True)
    dist = root / 'dist'
    out = root / 'out'
    out.mkdir()
    (build / 'webzy-version.txt').write_text(VERSION + '\n')
    (build / 'webzy_build_id.h').write_text(f'#pragma once\n#define WEBZY_BUILD_ID "{VERSION}"\n')
    pe = bytearray(90)
    pe[:2] = b'MZ'
    struct.pack_into('<I', pe, 60, 64)
    pe[64:70] = b'PE\0\0\x64\x86'
    pe[88:90] = b'\x0b\x02'
    for name in ('webzy.exe', 'webzy-updater.exe'):
        (portable / name).write_bytes(pe)
    for name in ('SDL2.dll', 'libass-9.dll', 'ca-bundle.crt', 'largeIcon.png'):
        (portable / name).write_bytes(b'fixture')
    sys.path.insert(0, str(ROOT / 'tools'))
    from windows_release import MARKER, MARKER_CONTENTS
    (portable / MARKER).write_bytes(MARKER_CONTENTS)
    run('package-windows.py', '--build', build, '--output', dist, '--version', VERSION)
    run('package-webzy-bar.py', dist, '--release')
    elf = bytearray(20)
    elf[:6] = b'\x7fELF\x02\x01'
    elf[18:20] = b'\x3e\x00'
    (dist / 'webzy-linux-x86_64').write_bytes(elf)
    # Exercise the actual packager and both independent package identities.
    main, bridge = make_ipks(root, VERSION)
    run('webos_ipk.py', main, 'io.github.comicox.webzy', VERSION)
    run('webos_ipk.py', bridge, 'dev.webzy.app', VERSION)
    assert run('webos_ipk.py', bridge, 'io.github.comicox.webzy', VERSION, check=False).returncode
    assert run('webos_ipk.py', main, 'dev.webzy.app', VERSION, check=False).returncode
    appinfo = root / 'pkg' / 'appinfo.json'
    original_appinfo = appinfo.read_text()
    appinfo.write_text(original_appinfo.replace('io.github.comicox.webzy', 'dev.webzy.app'))
    assert run('mkipk.py', root / 'webzy', root / 'pkg', root / 'ipks', root / 'stage', check=False).returncode
    appinfo.write_text(original_appinfo)
    (dist / f'{PREFIX}-webos-arm.ipk').write_bytes(main.read_bytes())
    (dist / f'{PREFIX}-webos-migration.ipk').write_bytes(bridge.read_bytes())
    sources = {f'{PREFIX}-windows-build-materials.tar', f'{PREFIX}-webos-build-materials.tar.gz'}
    reports = {f'{PREFIX}-{suffix}' for suffix in (
        'linux-runtime-dependencies.txt', 'webos-libraries.txt', 'webos-ipk-contents.txt',
        'windows-runtime-dependencies.tsv', 'windows-source-inventory.tsv', 'windows-notices.tar.gz')}
    for name in reports | sources:
        (dist / name).write_bytes(b'fixture')
    # Missing inputs must block publication before any staging directory is made.
    source = dist / f'{PREFIX}-windows-build-materials.tar'
    source.unlink()
    result = run('prepare-release.py', dist, VERSION, out, 'Example/webzy', check=False)
    assert result.returncode and 'Missing or invalid release input' in result.stderr, result
    assert not list(out.iterdir())
    source.write_bytes(b'fixture')
    # Stray reports/duplicate archives from an earlier build cannot leak into public downloads.
    (dist / f'{PREFIX}-source.tar.gz').write_bytes(b'old source duplicate')
    (dist / f'{PREFIX}-linux-x86_64').write_bytes(b'old Linux duplicate')
    run('prepare-release.py', dist, VERSION, out, 'Example/webzy')
    assets = out / 'release-assets'
    materials = out / 'release-sources'
    assert {p.name for p in assets.iterdir()} == {
        'webzy-linux-x86_64', f'{PREFIX}-windows-x86_64.zip', f'{PREFIX}-webos-arm.ipk',
        f'{PREFIX}-webos-launcher.ipk', f'{PREFIX}-webos-launcher-helper.json', f'{LAUNCHER}.manifest.json',
        f'{APP}.manifest.json', f'{APP}.linux-x86_64.manifest.json', f'{APP}.windows-x86_64.manifest.json',
        'io.github.comicox.webzy.manifest.json', 'io.github.comicox.webzy.linux-x86_64.manifest.json', f'{PREFIX}-SHA256SUMS.txt',
        f'{PREFIX}-webos-migration.ipk', f'dev.webzy.app-{VERSION}.manifest.json', 'dev.webzy.app.manifest.json',
        f'dev.webzy.app-{VERSION}.linux-x86_64.manifest.json', 'dev.webzy.app.linux-x86_64.manifest.json',
        f'dev.webzy.app-{VERSION}.windows-x86_64.manifest.json',
    }
    assert {p.name for p in materials.iterdir()} == sources | {f'{PREFIX}-source-SHA256SUMS.txt'}
    for directory, checksum in ((assets, f'{PREFIX}-SHA256SUMS.txt'),
                                (materials, f'{PREFIX}-source-SHA256SUMS.txt')):
        seen = set()
        for line in (directory / checksum).read_text().splitlines():
            digest, name = line.split('  ', 1)
            assert digest == hashlib.sha256((directory / name).read_bytes()).hexdigest()
            seen.add(name)
        assert seen == {p.name for p in directory.iterdir()} - {checksum}
    for name in (f'{APP}.linux-x86_64.manifest.json', 'io.github.comicox.webzy.linux-x86_64.manifest.json'):
        data = json.loads((assets / name).read_text())
        assert data['file'] == 'webzy-linux-x86_64'
        assert data['sha256'] == hashlib.sha256(elf).hexdigest()
    legacy = json.loads((assets / f'dev.webzy.app-{VERSION}.manifest.json').read_text())
    assert legacy['id'] == 'dev.webzy.app' and legacy['ipkUrl'] == f'{PREFIX}-webos-migration.ipk'
    current = json.loads((assets / f'{APP}.manifest.json').read_text())
    assert current['id'] == 'io.github.comicox.webzy' and current['ipkUrl'] == f'{PREFIX}-webos-arm.ipk'
    assert current['ipkHash']['sha256'] == hashlib.sha256(main.read_bytes()).hexdigest()
    assert legacy['ipkHash']['sha256'] == hashlib.sha256(bridge.read_bytes()).hexdigest()
    # A renamed legacy package cannot be published as the new-ID package.
    (assets / f'{PREFIX}-webos-arm.ipk').write_bytes(bridge.read_bytes())
    assert run('make-release-assets.py', assets, VERSION, '--require-windows', check=False).returncode
    notes = (out / 'release-notes.md').read_text()
    assert f'https://github.com/Example/webzy/releases/tag/sources-v{VERSION}' in notes
    assert f'https://github.com/Example/webzy/releases/download/v{VERSION}/webzy-linux-x86_64' in notes
print('Release layout tests passed')
