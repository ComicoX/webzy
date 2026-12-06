#!/usr/bin/env python3
"""Exercise the Windows release ZIP/manifest contract using synthetic PE headers."""
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from ipk_fixture import make_ipks

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from windows_release import validate_zip, MARKER, MARKER_CONTENTS
SPEC = importlib.util.spec_from_file_location('package_windows', ROOT / 'tools/package-windows.py')
packager = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(packager)


def pe():
    data = bytearray(90)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 60, 64)
    data[64:70] = b'PE\0\0\x64\x86'
    data[88:90] = b'\x0b\x02'
    return bytes(data)


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.build = self.root / 'build'
        self.portable = self.build / 'portable'
        self.portable.mkdir(parents=True)
        self.out = self.root / 'dist'
        self.version = '1.2.3'
        (self.build / 'webzy-version.txt').write_text(self.version + '\n')
        (self.build / 'webzy_build_id.h').write_text(f'#pragma once\n#define WEBZY_BUILD_ID "{self.version}"\n')
        for name in ('webzy.exe', 'webzy-updater.exe'):
            (self.portable / name).write_bytes(pe())
        for name in ('SDL2.dll', 'libass-9.dll', 'ca-bundle.crt', 'largeIcon.png'):
            (self.portable / name).write_bytes(b'fixture')
        (self.portable / MARKER).write_bytes(MARKER_CONTENTS)

    def package(self):
        packager.package(self.build, self.out, self.version)
        return self.out / f'webzy-{self.version}-windows-x86_64.zip'

    def test_manifest_digest(self):
        path = self.package()
        validate_zip(path)
        manifest = json.loads((self.out / f'io.github.comicox.webzy-{self.version}.windows-x86_64.manifest.json').read_text())
        self.assertEqual(manifest, dict(id='io.github.comicox.webzy', version=self.version, platform='windows-x86_64', file=path.name, sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
        # Optional Windows asset never replaces mandatory TV/Linux artifacts.
        main, bridge = make_ipks(self.root, self.version)
        (self.out / f'webzy-{self.version}-webos-arm.ipk').write_bytes(main.read_bytes())
        (self.out / f'webzy-{self.version}-webos-migration.ipk').write_bytes(bridge.read_bytes())
        elf = bytearray(20); elf[:6] = b'\x7fELF\x02\x01'; elf[18:20] = b'\x3e\x00'
        (self.out / 'webzy-linux-x86_64').write_bytes(elf)
        subprocess.run([sys.executable, str(ROOT / 'tools/make-release-assets.py'), str(self.out), self.version], check=True)
        self.assertIn(path.name, (self.out / f'webzy-{self.version}-SHA256SUMS.txt').read_text())
        for name in (f'io.github.comicox.webzy-{self.version}.linux-x86_64.manifest.json',
                     'io.github.comicox.webzy.linux-x86_64.manifest.json'):
            self.assertEqual(json.loads((self.out / name).read_text())['file'], 'webzy-linux-x86_64')
        self.assertFalse((self.out / f'webzy-{self.version}-linux-x86_64').exists())

    def test_required_windows_release_gate(self):
        self.out.mkdir()
        main, bridge = make_ipks(self.root, self.version)
        (self.out / f'webzy-{self.version}-webos-arm.ipk').write_bytes(main.read_bytes())
        (self.out / f'webzy-{self.version}-webos-migration.ipk').write_bytes(bridge.read_bytes())
        elf = bytearray(20); elf[:6] = b'\x7fELF\x02\x01'; elf[18:20] = b'\x3e\x00'
        (self.out / 'webzy-linux-x86_64').write_bytes(elf)
        cmd = [sys.executable, str(ROOT / 'tools/make-release-assets.py'), str(self.out), self.version, '--require-windows']
        def reject(message):
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(message, result.stderr)
            self.assertFalse((self.out / f'webzy-{self.version}-SHA256SUMS.txt').exists())
        reject('Missing required Windows ZIP')
        path = self.package()
        manifest = self.out / f'io.github.comicox.webzy-{self.version}.windows-x86_64.manifest.json'
        original = manifest.read_bytes()
        manifest.unlink()
        reject('Missing or inconsistent Windows build manifest')
        manifest.write_text('{}')
        reject('Missing or inconsistent Windows build manifest')
        manifest.write_bytes(original)
        subprocess.run(cmd, check=True)
        self.assertIn(path.name, (self.out / f'webzy-{self.version}-SHA256SUMS.txt').read_text())
        self.assertIn(manifest.name, (self.out / f'webzy-{self.version}-SHA256SUMS.txt').read_text())

    def test_development_rejected(self):
        (self.portable / '.webzy-development-bundle').write_text('local')
        with self.assertRaisesRegex(ValueError, 'development bundle'):
            self.package()

    def test_wrong_version_rejected(self):
        (self.build / 'webzy_build_id.h').write_text('#pragma once\n#define WEBZY_BUILD_ID "1.2.3-local"\n')
        with self.assertRaisesRegex(ValueError, 'stable release identity'):
            self.package()

    def test_missing_and_wrong_machine(self):
        (self.portable / 'SDL2.dll').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing required'):
            self.package()
        (self.portable / 'SDL2.dll').write_bytes(b'fixture')
        (self.portable / 'webzy.exe').write_bytes(b'not PE')
        with self.assertRaisesRegex(ValueError, 'not PE'):
            self.package()

    def test_traversal_and_case_collision(self):
        path = self.package()
        with zipfile.ZipFile(path, 'a') as z:
            z.writestr('../escape.dll', 'bad')
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            validate_zip(path)
        path = self.package()
        with zipfile.ZipFile(path, 'a') as z:
            z.writestr('sdl2.DLL', 'bad')
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            validate_zip(path)


if __name__ == '__main__':
    unittest.main()
