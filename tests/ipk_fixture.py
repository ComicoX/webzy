"""Synthetic ARM IPKs built by the production packager for release tests."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def make_ipks(root, version):
    pkg = root / 'pkg'
    stage = root / 'stage'
    ipks = root / 'ipks'
    pkg.mkdir(); stage.mkdir(); (stage / 'lib').mkdir()
    (pkg / 'appinfo.json').write_text((ROOT / 'pkg/appinfo.json.in').read_text().replace('@PROJECT_VERSION@', version))
    for name in ('icon.png', 'largeIcon.png', 'webzy.png'):
        (pkg / name).write_bytes(b'fixture')
    for name in ('appfont.ttf', 'font-license.txt', 'ca-bundle.crt', 'relay.txt', 'libraries.txt'):
        (stage / name).write_bytes(b'fixture')
    for name in ('libass-plx.so.0', 'libcurl.so.4', 'libssl.so.3', 'libcrypto.so.3'):
        (stage / 'lib' / name).write_bytes(b'fixture')
    arm = bytearray(20); arm[:6] = b'\x7fELF\x01\x01'; arm[18:20] = b'\x28\x00'
    binary = root / 'webzy'; binary.write_bytes(arm)
    def package(*args):
        return Path(subprocess.check_output([sys.executable, str(ROOT / 'tools/mkipk.py'),
                    str(binary), str(pkg), str(ipks), str(stage), *args], text=True).strip())
    return package(), package('--migration-bridge')
