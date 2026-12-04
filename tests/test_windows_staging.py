"""Regression tests for the Windows PE import staging parser (GPL-3.0-or-later)."""
import importlib.util
import pathlib
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('stage_windows', ROOT / 'tools/stage-windows.py')
staging = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(staging)

LLVM_DOVI = '''The Import Tables:
    DLL Name: KERNEL32.dll
    Hint/Ord  Name
       1234  GetLastError
    DLL Name: libgcc_s_seh-1.dll
    Hint/Ord  Name

Export Table:
 DLL name: dovi.dll
 Ordinal base: 1
 Ordinal      RVA  Name
'''
GNU_IMPORT = '''The Import Tables (interpreted .idata section contents)
        DLL Name: libdovi.dll
        DLL Name: gdiplus.dll
The Export Tables (interpreted .edata section contents)
Name                 00000000 dovi.dll
'''


class TestWindowsStaging(unittest.TestCase):
    def test_llvm_imports_not_export_name(self):
        self.assertEqual(staging.parse_imports(LLVM_DOVI),
                         ['KERNEL32.dll', 'libgcc_s_seh-1.dll'])

    def test_gnu_imports_and_crlf(self):
        self.assertEqual(staging.parse_imports(GNU_IMPORT.replace('\n', '\r\n')),
                         ['libdovi.dll', 'gdiplus.dll'])

    def test_export_only_and_truncated_import_line(self):
        self.assertEqual(staging.parse_imports('DLL Name:\nExport Table:\n DLL name: dovi.dll\n'), [])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = pathlib.Path(temp.name)
        self.build = base / 'build'
        self.prefix = base / 'ucrt64'
        self.build.mkdir()
        (self.prefix / 'bin').mkdir(parents=True)
        (self.prefix / 'etc/ssl').mkdir(parents=True)
        self.fixture_ca = ROOT / 'tests/fixtures/windows-staging-test-ca.pem'
        self.sdk_ca = self.prefix / 'etc/ssl/cert.pem'
        shutil.copyfile(self.fixture_ca, self.sdk_ca)
        for name in ('webzy.exe', 'webzy-updater.exe', 'largeIcon.png'):
            (self.build / name).write_bytes(b'fixture')
        for name in ('libass-9.dll', 'libdovi.dll', 'libgcc_s_seh-1.dll'):
            (self.prefix / 'bin' / name).write_bytes(b'fixture')
        self.dumps = {
            'webzy-updater.exe': ' DLL Name: kernel32.dll\n',
            'webzy.exe': 'The Import Tables:\n    DLL Name: LIBDOVI.DLL\n',
            'libass-9.dll': 'Export Table:\n DLL name: ass.dll\n',
            'libdovi.dll': LLVM_DOVI,
            'libgcc_s_seh-1.dll': '',
        }

    def stage(self, release=False):
        def dump(args, **kwargs):
            if pathlib.Path(args[0]).name == 'p11-kit.exe':
                return self.extract(args, **kwargs)
            name = pathlib.Path(args[-1]).name
            return subprocess.CompletedProcess(args, 0, stdout=self.dumps[name], stderr='')
        with patch.object(staging.subprocess, 'run', side_effect=dump), \
             patch.dict(staging.os.environ, {'WEBZY_WINDOWS_FONT': '',
                                            'WEBZY_WINDOWS_HOST_CA_FALLBACK': '',
                                            'WEBZY_WINDOWS_CA_BUNDLE': self.ca_override if hasattr(self, 'ca_override') else ''}):
            staging.stage(self.build, self.prefix, 'objdump', release)

    def test_stages_real_imports_without_export_alias(self):
        self.stage()
        out = self.build / 'portable'
        self.assertTrue((out / 'libdovi.dll').is_file())
        self.assertTrue((out / 'libgcc_s_seh-1.dll').is_file())
        self.assertFalse((out / 'dovi.dll').exists())
        self.assertFalse((out / 'kernel32.dll').exists())

    def test_genuine_missing_import_is_fatal(self):
        self.dumps['libdovi.dll'] = 'The Import Tables:\n DLL Name: dovi.dll\n' + LLVM_DOVI
        with self.assertRaisesRegex(RuntimeError, r'libdovi\.dll: missing target runtime dovi\.dll'):
            self.stage()
        self.assertFalse((self.build / 'portable').exists())


    def test_ffmpeg_windows_system_import(self):
        (self.prefix / 'bin' / 'avdevice-63.dll').write_bytes(b'fixture')
        self.dumps['webzy.exe'] += ' DLL Name: avdevice-63.dll\n'
        self.dumps['avdevice-63.dll'] = ' DLL Name: AVICAP32.dll\n DLL Name: gdiplus.dll\n'
        # Even if the SDK contains a copy, do not redistribute system DLLs.
        (self.prefix / 'bin' / 'avicap32.dll').write_bytes(b'not redistributable')
        self.stage()
        out = self.build / 'portable'
        self.assertTrue((out / 'avdevice-63.dll').is_file())
        self.assertFalse((out / 'avicap32.dll').exists())
        self.assertFalse((out / 'gdiplus.dll').exists())

    def test_libarchive_windows_xmllite_import(self):
        (self.prefix / 'bin' / 'libarchive-13.dll').write_bytes(b'fixture')
        self.dumps['webzy.exe'] += ' DLL Name: libarchive-13.dll\n'
        self.dumps['libarchive-13.dll'] = ' DLL Name: XmLLite.DLL\n'
        self.stage()
        out = self.build / 'portable'
        self.assertTrue((out / 'libarchive-13.dll').is_file())
        self.assertFalse(any(p.name.lower() == 'xmllite.dll' for p in out.iterdir()))
        # System DLLs must not be copied even if a copy is present in the SDK.
        (self.prefix / 'bin' / 'xmllite.dll').write_bytes(b'not redistributable')
        self.stage()
        self.assertFalse(any(p.name.lower() == 'xmllite.dll' for p in out.iterdir()))

    def test_reports_all_unresolved_imports_and_preserves_existing_bundle(self):
        self.stage()
        out = self.build / 'portable'
        marker = out / '.webzy-development-bundle'
        marker.write_text('existing bundle')
        self.dumps['webzy.exe'] += ' DLL Name: missing-a.dll\n DLL Name: missing-b.dll\n'
        self.dumps['libdovi.dll'] += ' DLL Name: MISSING-A.DLL\n DLL Name: missing-c.dll\n'
        with self.assertRaises(RuntimeError) as error:
            self.stage()
        message = str(error.exception)
        self.assertIn('3 distinct DLLs', message)
        self.assertIn('libdovi.dll, webzy.exe: missing target runtime missing-a.dll', message)
        self.assertIn('webzy.exe: missing target runtime missing-b.dll', message)
        self.assertIn('libdovi.dll: missing target runtime missing-c.dll', message)
        self.assertEqual(marker.read_text(), 'existing bundle')

    def add_sdl2(self, compat=True):
        (self.prefix / 'bin/SDL2.dll').write_bytes(
            b'fixture SDL3.dll\0 SDL2COMPAT_DEBUG_LOGGING\0' if compat else b'classic SDL2')
        self.dumps['webzy.exe'] += ' DLL Name: SDL2.dll\n'
        self.dumps['SDL2.dll'] = ' DLL Name: kernel32.dll\n'

    def test_sdl2_compat_stages_dynamic_sdl3_and_transitive_imports(self):
        self.add_sdl2()
        for name in ('SDL3.dll', 'libextra.dll'):
            (self.prefix / 'bin' / name).write_bytes(b'fixture')
        self.dumps['SDL3.dll'] = ' DLL Name: libextra.dll\n DLL Name: user32.dll\n'
        self.dumps['libextra.dll'] = ''
        self.stage()
        out = self.build / 'portable'
        for name in ('SDL2.dll', 'SDL3.dll', 'libextra.dll'):
            self.assertTrue((out / name).is_file())
        self.assertFalse((out / 'user32.dll').exists())

    def test_sdl2_compat_missing_dynamic_sdl3_is_fatal(self):
        self.stage()
        marker = self.build / 'portable/.webzy-development-bundle'
        marker.write_text('existing bundle')
        self.add_sdl2()
        with self.assertRaisesRegex(RuntimeError, r'SDL2\.dll: missing target runtime sdl3\.dll'):
            self.stage()
        self.assertEqual(marker.read_text(), 'existing bundle')

    def test_sdl3_transitive_missing_import_is_fatal(self):
        self.add_sdl2()
        (self.prefix / 'bin/SDL3.dll').write_bytes(b'fixture')
        self.dumps['SDL3.dll'] = ' DLL Name: missing-sdl3-dependency.dll\n'
        with self.assertRaisesRegex(RuntimeError, r'SDL3\.dll: missing target runtime missing-sdl3-dependency\.dll'):
            self.stage()

    def test_classic_sdl2_does_not_require_sdl3(self):
        self.add_sdl2(compat=False)
        (self.prefix / 'bin/SDL3.dll').write_bytes(b'unrelated SDK DLL')
        self.stage()
        out = self.build / 'portable'
        self.assertTrue((out / 'SDL2.dll').is_file())
        self.assertFalse((out / 'SDL3.dll').exists())

    def test_skip_empty_and_invalid_sdk_candidates(self):
        extracted = self.prefix / 'etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem'
        extracted.parent.mkdir(parents=True)
        extracted.touch()
        second = self.prefix / 'etc/ssl/certs/ca-bundle.crt'
        second.parent.mkdir()
        second.write_text('-----BEGIN CERTIFICATE-----\ninvalid\n-----END CERTIFICATE-----\n')
        self.stage()
        self.assertEqual((self.build / 'portable/ca-bundle.crt').read_bytes(), self.fixture_ca.read_bytes())

    def test_explicit_ca_override_with_empty_sdk(self):
        self.sdk_ca.write_bytes(b'')
        self.ca_override = str(self.fixture_ca)
        self.stage()
        self.assertEqual((self.build / 'portable/ca-bundle.crt').read_bytes(), self.fixture_ca.read_bytes())

    def test_bad_override_fails_even_with_valid_sdk(self):
        bad = self.build / 'invalid.pem'
        bad.write_text('-----BEGIN CERTIFICATE-----\ninvalid\n')
        self.ca_override = str(bad)
        with self.assertRaisesRegex(RuntimeError, 'Invalid WEBZY_WINDOWS_CA_BUNDLE'):
            self.stage()
        self.assertFalse((self.build / 'portable').exists())

    def set_up_native_extractor(self):
        self.sdk_ca.write_bytes(b'')
        (self.prefix / 'bin/p11-kit.exe').write_bytes(b'fixture')
        native = patch.object(staging, 'is_native_windows', return_value=True)
        native.start()
        self.addCleanup(native.stop)

    def test_native_ca_extracted_privately_and_staged(self):
        self.set_up_native_extractor()
        paths = []

        def extract(args, **kwargs):
            self.assertEqual(args[:-1], [str(self.prefix / 'bin/p11-kit.exe'), 'extract',
                '--format=pem-bundle', '--filter=ca-anchors', '--overwrite', '--comment',
                '--purpose', 'server-auth'])
            self.assertTrue(kwargs['check'])
            self.assertEqual(kwargs['timeout'], 60)
            destination = pathlib.Path(args[-1])
            self.assertEqual(destination.parent.parent, self.build)
            paths.append(destination)
            shutil.copyfile(self.fixture_ca, destination)
            return subprocess.CompletedProcess(args, 0, stdout='', stderr='')

        self.extract = extract
        self.stage()
        self.assertEqual((self.build / 'portable/ca-bundle.crt').read_bytes(), self.fixture_ca.read_bytes())
        self.assertEqual(self.sdk_ca.read_bytes(), b'')
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].exists())

    def test_native_valid_sdk_skips_extraction(self):
        self.set_up_native_extractor()
        shutil.copyfile(self.fixture_ca, self.sdk_ca)
        self.stage()  # No extractor callback installed: invoking it would fail.

    def test_native_override_skips_extraction(self):
        self.set_up_native_extractor()
        self.ca_override = str(self.fixture_ca)
        self.stage()

    def test_native_release_requires_override_not_extraction(self):
        self.set_up_native_extractor()
        with self.assertRaisesRegex(RuntimeError, 'explicitly audited'):
            self.stage(release=True)
        self.ca_override = str(self.fixture_ca)
        self.stage(release=True)
        self.assertFalse((self.build / 'portable/.webzy-development-bundle').exists())

    def test_native_extractor_failure_preserves_existing_bundle(self):
        self.stage()
        marker = self.build / 'portable/.webzy-development-bundle'
        marker.write_text('existing bundle')
        self.set_up_native_extractor()

        def fail(args, **kwargs):
            raise subprocess.CalledProcessError(1, args, stderr='trust module unavailable')

        self.extract = fail
        with self.assertRaisesRegex(RuntimeError, 'trust module unavailable'):
            self.stage()
        self.assertEqual(marker.read_text(), 'existing bundle')
        self.assertEqual(list(self.build.glob('stage-*')), [])

    def test_native_empty_extraction_fails_closed(self):
        self.set_up_native_extractor()

        def extract(args, **kwargs):
            pathlib.Path(args[-1]).touch()
            return subprocess.CompletedProcess(args, 0, stdout='', stderr='')

        self.extract = extract
        with self.assertRaisesRegex(RuntimeError, 'produced no usable TLS CA bundle'):
            self.stage()
        self.assertFalse((self.build / 'portable').exists())

    def test_cross_build_never_executes_native_extractor(self):
        self.set_up_native_extractor()
        with patch.object(staging, 'is_native_windows', return_value=False):
            with self.assertRaisesRegex(RuntimeError, 'No usable target TLS CA bundle'):
                self.stage()

    def test_reject_bundle_containing_private_key(self):
        candidate = self.build / 'private.pem'
        candidate.write_bytes(self.fixture_ca.read_bytes() + b'\n-----BEGIN PRIVATE KEY-----\n')
        self.ca_override = str(candidate)
        with self.assertRaisesRegex(RuntimeError, 'Invalid WEBZY_WINDOWS_CA_BUNDLE'):
            self.stage()

    def test_helper_must_be_independent(self):
        self.dumps['webzy-updater.exe'] = ' DLL Name: libgcc_s_seh-1.dll\n'
        with self.assertRaisesRegex(RuntimeError, 'helper must be independent'):
            self.stage()

    def test_host_ca_fallback(self):
        self.sdk_ca.write_bytes(b'')
        with patch.dict(staging.os.environ, {'WEBZY_WINDOWS_CA_BUNDLE': '', 'WEBZY_WINDOWS_HOST_CA_FALLBACK': '1'}), \
             patch.object(staging, 'usable_ca_bundle', side_effect=lambda p: str(p) == '/etc/ssl/certs/ca-certificates.crt'):
            if staging.os.name != 'nt':
                self.assertEqual(str(staging.select_ca_bundle(self.prefix)), '/etc/ssl/certs/ca-certificates.crt')
            with self.assertRaisesRegex(RuntimeError, 'explicitly audited'):
                staging.select_ca_bundle(self.prefix, release=True)

    def test_missing_ca_preserves_existing_bundle(self):
        self.stage()
        marker = self.build / 'portable/.webzy-development-bundle'
        marker.write_text('existing bundle')
        self.sdk_ca.write_bytes(b'')
        with self.assertRaisesRegex(RuntimeError, 'No usable target TLS CA bundle'):
            self.stage()
        self.assertEqual(marker.read_text(), 'existing bundle')


if __name__ == '__main__':
    unittest.main()
