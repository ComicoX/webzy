#!/usr/bin/env python3
"""Package the optional transparent webOS app, with no executable or privileges.
The root-only, short-lived test helper is installed separately by the SSH script.
GPL-3.0-or-later.
"""
import argparse
import base64
import shutil
import tempfile
import gzip
import hashlib
import io
import json
from pathlib import Path
import re
import tarfile

ROOT = Path(__file__).resolve().parents[1]
APP = 'dev.webzy.launcher'
EPOCH = 1262304000
HELPERS = ("bridge.js", "server.js", "home.js", "lifecycle.js", "service.js", "boot.sh", "manager.js", "manager-boot.sh")


def tar_gz(entries):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode='w', format=tarfile.GNU_FORMAT) as tar:
        for name, blob in entries:
            info = tarfile.TarInfo(name)
            info.mtime = EPOCH
            info.mode = 0o755 if blob is None else 0o644
            if blob is None:
                info.type = tarfile.DIRTYPE
                tar.addfile(info)
            else:
                info.size = len(blob)
                tar.addfile(info, io.BytesIO(blob))
    return gzip.compress(raw.getvalue(), compresslevel=9, mtime=0)


def build(out, port):
    version = (ROOT / 'VERSION').read_text().strip()
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', version) or not 1 <= port <= 65535:
        raise ValueError('Invalid version or Glasshouse port')
    source = ROOT / 'launcher/app'
    manifest = json.loads((source / 'appinfo.json').read_text())
    if manifest['id'] != APP or manifest['type'] != 'web' or manifest['defaultWindowType'] != 'overlay':
        raise ValueError('Invalid launcher manifest')
    manifest['version'] = version
    files = {name: (source / name).read_bytes() for name in ('index.html', 'bar.css', 'bar.js', 'model.js')}
    files['appinfo.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    files['config.js'] = f'window.WEBZY_GLASSHOUSE_PORT = {port};\n'.encode()
    for name in ('icon.png', 'largeIcon.png'):
        files[name] = (ROOT / 'pkg' / name).read_bytes()
    files['LICENSE'] = (ROOT / 'LICENSE').read_bytes()
    app_dir = f'usr/palm/applications/{APP}'
    pkg_dir = f'usr/palm/packages/{APP}'
    entries = [(p, None) for p in ('usr', 'usr/palm', 'usr/palm/applications', app_dir, 'usr/palm/packages', pkg_dir)]
    entries += [(f'{app_dir}/{name}', blob) for name, blob in sorted(files.items())]
    package = {'app': APP, 'id': APP, 'loc_name': manifest['title'], 'vendor': 'Webzy', 'version': version, 'package_format_version': 2}
    entries.append((f'{pkg_dir}/packageinfo.json', json.dumps(package).encode()))
    size = sum(len(blob) for _, blob in entries if blob is not None)//1024+1
    control = (f'Package: {APP}\nVersion: {version}\nSection: misc\nPriority: optional\nArchitecture: all\nInstalled-Size: {size}\nMaintainer: Webzy\nLicense: GPL-3.0-or-later\nDescription: Optional Webzy Bar overlay\nwebOS-Package-Format-Version: 2\nwebOS-Packager-Version: webzy-bar/1\n').encode()
    out.mkdir(parents=True, exist_ok=True)
    ipk = out / f'{APP}_{version}_all.ipk'
    with ipk.open('wb') as f:
        f.write(b'!<arch>\n')
        for name, blob in [('debian-binary', b'2.0\n'), ('control.tar.gz', tar_gz([('control', control)])), ('data.tar.gz', tar_gz(entries))]:
            f.write(f'{name:<16}{EPOCH:<12}{0:<6}{0:<6}{"100644":<8}{len(blob):<10}'.encode() + b'`\n' + blob)
            if len(blob) % 2:
                f.write(b'\n')
    (out / 'bar-app.sha256').write_text(''.join(f'{hashlib.sha256(blob).hexdigest()}  {name}\n' for name, blob in sorted(files.items())))
    return ipk


def release(out):
    version = (ROOT / 'VERSION').read_text().strip()
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        ipk = build(stage, 8080)
        out.mkdir(parents=True, exist_ok=True)
        asset = out / f'webzy-{version}-webos-launcher.ipk'
        shutil.copyfile(ipk, asset)
        app_hashes = dict((name, digest) for digest, name in
                          (line.split('  ') for line in (stage / 'bar-app.sha256').read_text().splitlines()))
    helper = out / f'webzy-{version}-webos-launcher-helper.json'
    helper.write_text(json.dumps({'protocol': 1, 'version': version, 'files': {
        name: base64.b64encode((ROOT / 'launcher/helper' / name).read_bytes()).decode('ascii')
        for name in HELPERS}}, sort_keys=True) + '\n')
    if asset.stat().st_size > 8 * 1024 * 1024 or helper.stat().st_size > 2 * 1024 * 1024:
        raise ValueError('Launcher release exceeds the manager download limit')
    manifest = {'id': APP, 'version': version, 'protocol': 1,
                'ipk': {'file': asset.name, 'sha256': hashlib.sha256(asset.read_bytes()).hexdigest()},
                'helper': {'file': helper.name, 'sha256': hashlib.sha256(helper.read_bytes()).hexdigest()},
                'appFiles': app_hashes}
    target = out / f'{APP}-{version}.manifest.json'
    target.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n')
    return target


def verify_release(out):
    # Compare against a deterministic build of the tagged source, including
    # the complete helper and manifest, rather than trusting a supplied hash.
    with tempfile.TemporaryDirectory() as tmp:
        expected = Path(tmp)
        release(expected)
        for path in expected.iterdir():
            actual = out / path.name
            if actual.is_symlink() or not actual.is_file() or actual.read_bytes() != path.read_bytes():
                raise ValueError(f'Invalid or missing launcher release asset: {path.name}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--glasshouse-port', type=int, default=8080)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--release', action='store_true')
    mode.add_argument('--verify-release', action='store_true')
    args = parser.parse_args()
    if args.verify_release:
        verify_release(args.out)
    elif args.release:
        print(release(args.out))
    else:
        print(build(args.out, args.glasshouse_port))
