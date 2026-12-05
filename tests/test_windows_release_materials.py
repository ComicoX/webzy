#!/usr/bin/env python3
"""Exercise the release material collector with simulated MSYS2 package ownership."""
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PREFIX = 'mingw-w64-ucrt-x86_64-'


class MaterialsTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.project = self.root / 'webzy'
        self.project.mkdir()
        self.sdk = self.root / 'ucrt64'
        self.db = self.root / 'db'
        self.keyring = self.root / 'installed-keyring'
        self.keyring.mkdir()
        (self.keyring / 'pubring.gpg').write_bytes(b'fixture public keys')
        (self.keyring / 'trustdb.gpg').write_bytes(b'fixture trusted keys')
        (self.keyring / 'gpg.conf').write_text('# no lock-never setting\n')
        (self.keyring / 'secring.gpg').write_bytes(b'fixture private material; never copy')
        self.bin = self.root / 'mock-bin'
        self.bin.mkdir()
        self.build = self.project / 'build/windows-native'
        self.portable = self.build / 'portable'
        self.portable.mkdir(parents=True)
        (self.portable / '.webzy-portable-bundle').write_text('Webzy portable bundle v1\n')
        (self.portable / 'ca-bundle.crt').write_text('fixture CA')
        (self.build / 'webzy-version.txt').write_text('1.0.7\n')
        (self.build / 'CMakeCache.txt').write_text('fixture')
        (self.build / 'libwebzy_core.a').write_text('fixture')
        for exe in ('webzy', 'webzy-updater'):
            path = self.build / f'CMakeFiles/{exe}.dir'
            path.mkdir(parents=True)
            (path / 'test.obj').write_text('fixture')
        (self.project / 'scripts').mkdir()
        for name in ('common.sh', 'collect-windows-release-materials.sh'):
            shutil.copy2(ROOT / 'scripts' / name, self.project / 'scripts' / name)
        for name in ('LICENSE', 'THIRD_PARTY_NOTICES.md'):
            shutil.copy2(ROOT / name, self.project / name)
        self.packages = {'sdl2-compat': ('sdl2-compat', '1:2.0-3'),
                         'libstdc++': ('gcc', '16.2.0-7'), 'gcc': ('gcc', '16.2.0-7'),
                         'headers': ('headers', '14.0-1'), 'crt': ('crt', '14.0-1'),
                         'winpthreads': ('winpthreads', '14.0-1'), 'ca-certificates': ('ca-certificates', '20261123-2'),
                         'p11-kit': ('p11-kit', '0.26-2'),
                         'spirv-cross': ('spirv-cross', '1~1.4.363.0-1'),
                         'spirv-tools': ('spirv-tools', '3~1.4.363.0-1')}
        self.owners = {}
        for name, pkg in [('bin/SDL2.dll', 'sdl2-compat'), ('bin/libstdc++-6.dll', 'libstdc++'),
                          ('bin/libspirv-cross-c-shared.dll', 'spirv-cross'), ('bin/libSPIRV-Tools.dll', 'spirv-tools'),
                          ('lib/libstdc++.a', 'libstdc++'), ('lib/libgcc.a', 'gcc'),
                          ('lib/crt2.o', 'crt'), ('lib/libucrt.a', 'crt'), ('lib/libwinpthread.a', 'winpthreads')]:
            path = self.sdk / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'fixture runtime')
            self.owners[str(path)] = PREFIX + pkg
            if path.suffix == '.dll':
                shutil.copy2(path, self.portable / path.name)
        for pkg, (base, version) in self.packages.items():
            name = PREFIX + pkg
            path = self.db / 'local' / (name + '-' + version.replace(':', '_'))
            path.mkdir(parents=True)
            (path / 'desc').write_text(f'%NAME%\n{name}\n\n%VERSION%\n{version}\n\n%BASE%\nmingw-w64-{base}\n')
        (self.root / 'packages.tsv').write_text(''.join(f'{PREFIX+k} {v[1]}\n' for k,v in self.packages.items()))
        (self.root / 'owners.tsv').write_text(''.join(f'{k}\t{v}\n' for k,v in self.owners.items()))
        with tarfile.open(self.root / 'fixture.tar', 'w') as archive:
            archive.add(self.root / 'packages.tsv', arcname='PKGBUILD')
        self.env = dict(os.environ, MSYSTEM='UCRT64', MINGW_PREFIX=str(self.sdk),
                        MOCK_ROOT=str(self.root), PATH=str(self.bin)+os.pathsep+os.environ['PATH'])
        # Fake the platform-specific tools only; archive, file and hashing
        # operations and the material collector are real host operations.
        self.mock('pacman', r'''case "$1" in
-Qoq) awk -F '\t' -v path="$2" '$1==path {print $2; found=1} END{if(!found) exit 1}' "$MOCK_ROOT/owners.tsv";;
-Q) if [[ $# == 2 ]]; then awk -v pkg="$2" '$1==pkg {print; found=1} END{if(!found) exit 1}' "$MOCK_ROOT/packages.tsv"; else cat "$MOCK_ROOT/packages.tsv"; fi;;
-Qi) printf 'Name: %s\nLicenses: fixture\n' "$2";;
-Ql) :;;
*) exit 2;;
esac
''')
        self.mock('pacman-conf', 'case "$1" in DBPath) echo "$MOCK_ROOT/db";; GPGDir) echo "$MOCK_ROOT/installed-keyring";; *) exit 2;; esac\n')
        self.mock('cygpath', 'printf "%s\\n" "${@: -1}"\n')
        self.mock('g++', 'echo "$MINGW_PREFIX/lib/${1#*=}"\n')
        self.mock('ninja', 'echo "fixture compiler/link command"\n')
        self.mock('curl', r'''while [[ $# -gt 1 ]]; do
  if [[ "$1" == --output ]]; then out="$2"; shift; fi
  shift
done
if [[ -n "${MOCK_MISSING_SOURCE:-}" && "$1" == *sdl2-compat* ]]; then exit 22; fi
if [[ "$out" == *.sig ]]; then echo 'fixture signature' > "$out"; else cp "$MOCK_ROOT/fixture.tar" "$out"; fi
''')
        # Reproduce the original runner failure if anyone tries the wrapper.
        self.mock('pacman-key', 'echo "You do not have sufficient permissions to run this command." >&2; exit 1\n')
        self.mock('gpg', r'''[[ "$1" == --no-options && "$2" == --homedir ]]
keyring="$3"
[[ "$keyring" != "$MOCK_ROOT/installed-keyring" ]]
cmp -s "$keyring/pubring.gpg" "$MOCK_ROOT/installed-keyring/pubring.gpg"
cmp -s "$keyring/trustdb.gpg" "$MOCK_ROOT/installed-keyring/trustdb.gpg"
[[ ! -e "$keyring/secring.gpg" && ! -e "$keyring/gpg.conf" ]]
shift 3
[[ "$*" == '--batch --no-autostart --no-auto-key-retrieve --no-auto-key-import --trust-model pgp --status-fd 1 --verify '* ]]
[[ "${@: -2:1}" == "${@: -1}.sig" && -s "${@: -1}" && -s "${@: -2:1}" ]]
printf '%s\n' '[GNUPG:] VALIDSIG fixture'
printf '[GNUPG:] %s 0 pgp\n' "${MOCK_TRUST:-TRUST_FULLY}"
if [[ -n "${MOCK_SIGNATURE_STATUS:-}" ]]; then printf '[GNUPG:] %s fixture\n' "$MOCK_SIGNATURE_STATUS"; fi
[[ -z "${MOCK_BAD_SIGNATURE:-}" ]]
''')

    def mock(self, name, code):
        path = self.bin / name
        path.write_text('#!/usr/bin/env bash\nset -euo pipefail\n'+code)
        path.chmod(0o755)

    def run_collector(self, **env):
        return subprocess.run(['bash', str(self.project/'scripts/collect-windows-release-materials.sh'), '1.0.7'],
                              cwd=self.project, env=dict(self.env, **env), text=True, capture_output=True)

    def test_exact_package_sources_and_deduplication(self):
        result = self.run_collector()
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        dist = self.project/'dist'
        manifest = (dist/'webzy-1.0.7-windows-source-inventory.tsv').read_text()
        self.assertIn('mingw-w64-sdl2-compat-2.0-3.src.tar.zst', manifest)
        self.assertIn('1:2.0-3', manifest)
        self.assertIn('mingw-w64-spirv-cross-1~1.4.363.0-1.src.tar.zst', manifest)
        self.assertIn('mingw-w64-spirv-tools-3~1.4.363.0-1.src.tar.zst', manifest)
        self.assertIn('Validated exact source names for', result.stdout)
        with tarfile.open(dist/'webzy-1.0.7-windows-build-materials.tar') as archive:
            names = archive.getnames()
            self.assertEqual(names.count('./sources/mingw-w64-gcc-16.2.0-7.src.tar.zst'),1)
            self.assertIn('./sources/mingw-w64-gcc-16.2.0-7.src.tar.zst.sig',names)
            self.assertIn('./sources/mingw-w64-spirv-cross-1~1.4.363.0-1.src.tar.zst.sig', names)
            self.assertIn('./sources/mingw-w64-spirv-tools-3~1.4.363.0-1.src.tar.zst', names)
            self.assertIn('./relink/webzy-updater.dir/test.obj',names)
            self.assertFalse(any('verify-keyring' in name or name.endswith(('/pubring.gpg', '/trustdb.gpg', '/secring.gpg', '/gpg.conf')) for name in names))
        self.assertEqual((self.keyring / 'gpg.conf').read_text(), '# no lock-never setting\n')
        self.assertEqual((self.keyring / 'trustdb.gpg').read_bytes(), b'fixture trusted keys')
        with tarfile.open(dist/'webzy-1.0.7-windows-notices.tar.gz') as archive:
            self.assertIn('LICENSE',archive.getnames())
            self.assertIn('THIRD_PARTY_NOTICES.md',archive.getnames())

    def test_invalid_late_source_name_fails_before_downloads(self):
        # winpthreads sorts last; all earlier valid packages must remain untouched.
        desc = self.db / 'local' / (PREFIX + 'winpthreads-14.0-1') / 'desc'
        desc.write_text(desc.read_text().replace('mingw-w64-winpthreads', 'mingw-w64-../winpthreads'))
        self.mock('curl', 'echo "unexpected download" >&2; exit 99\n')
        result = self.run_collector()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Invalid source archive name', result.stderr)
        self.assertNotIn('Fetching exact source', result.stdout)
        self.assertNotIn('unexpected download', result.stderr)
        self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_msys_acl_mode_changes_are_not_required(self):
        # A Windows runner can create ordinary files and directories but refuse
        # explicit POSIX mode changes. Exercise that failure without weakening
        # the source-signature assertions in the GPG fixture.
        self.mock('mkdir', r'''for arg in "$@"; do
  case "$arg" in -m|-m[0-9]*|--mode|--mode=*) echo 'mkdir: cannot change permissions: Permission denied' >&2; exit 1;; esac
done
exec /usr/bin/mkdir "$@"
''')
        self.mock('chmod', 'echo "chmod: Permission denied" >&2; exit 1\n')
        result = self.run_collector()
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        self.assertTrue((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').is_file())
        self.assertEqual((self.keyring / 'trustdb.gpg').read_bytes(), b'fixture trusted keys')
        # A valid mathematical signature from an untrusted key remains fatal.
        shutil.rmtree(self.project / 'dist')
        result = self.run_collector(MOCK_TRUST='TRUST_MARGINAL')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('MSYS2 source signature not fully trusted', result.stderr)
        self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_comparison_tool_failure_is_not_a_dll_mismatch(self):
        for status in (2, 127):
            with self.subTest(status=status):
                self.mock('cmp', f'exit {status}\n')
                result = self.run_collector()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('Cannot compare staged DLL with SDK:', result.stderr)
                self.assertIn(f'(cmp exit {status})', result.stderr)
                self.assertNotIn('Staged DLL differs from SDK', result.stderr)
                self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_missing_sdk_dll_blocks_release(self):
        (self.sdk/'bin/SDL2.dll').unlink()
        result = self.run_collector()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Missing SDK DLL: SDL2.dll', result.stderr)
        self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_source_or_signature_failure_blocks_release(self):
        for setting in ('MOCK_MISSING_SOURCE', 'MOCK_BAD_SIGNATURE'):
            with self.subTest(setting=setting):
                result = self.run_collector(**{setting:'1'})
                self.assertNotEqual(result.returncode,0)
                self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_untrusted_or_invalid_signature_status_blocks_release(self):
        cases = [('MOCK_TRUST', 'TRUST_UNDEFINED'), ('MOCK_TRUST', 'TRUST_MARGINAL'),
                 ('MOCK_TRUST', 'TRUST_NEVER'), ('MOCK_TRUST', 'UNEXPECTED'),
                 ('MOCK_SIGNATURE_STATUS', 'EXPKEYSIG'), ('MOCK_SIGNATURE_STATUS', 'REVKEYSIG'),
                 ('MOCK_SIGNATURE_STATUS', 'BADSIG'), ('MOCK_SIGNATURE_STATUS', 'VALIDSIG')]
        for setting, value in cases:
            with self.subTest(setting=setting, value=value):
                result = self.run_collector(**{setting: value})
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('MSYS2 source signature not fully trusted', result.stderr)
                self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_missing_installed_trust_database_blocks_before_download(self):
        (self.keyring / 'trustdb.gpg').unlink()
        result = self.run_collector()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('MSYS2 signing trust database missing or empty', result.stderr)
        self.assertNotIn('Fetching exact source', result.stdout)

    def test_real_gpg_trusted_untrusted_and_tampered_source(self):
        # Only the public key and detached signature are shipped. The test
        # trust database is generated locally; no real MSYS2 keys are changed.
        fixtures = ROOT / 'tests/fixtures'
        gpg = shutil.which('gpg')
        self.assertIsNotNone(gpg, 'Install GnuPG for the Windows material verification regression.')
        (self.bin / 'gpg').unlink()
        (self.keyring / 'trustdb.gpg').unlink()
        shutil.copyfile(fixtures / 'windows-release-test-public.gpg', self.keyring / 'pubring.gpg')
        shutil.copyfile(fixtures / 'windows-release-test-source.sig', self.root / 'fixture.sig')
        with tarfile.open(self.root / 'fixture.tar', 'w', format=tarfile.USTAR_FORMAT) as archive:
            payload = b'Webzy test-only release source fixture\n'
            info = tarfile.TarInfo('PKGBUILD')
            info.size = len(payload)
            archive.addfile(info, io.BytesIO(payload))
        self.mock('curl', r'''while [[ $# -gt 1 ]]; do
  if [[ "$1" == --output ]]; then out="$2"; shift; fi
  shift
done
if [[ "$out" == *.sig ]]; then cp "$MOCK_ROOT/fixture.sig" "$out"; else cp "$MOCK_ROOT/fixture.tar" "$out"; fi
''')
        def ownertrust(value):
            result = subprocess.run([gpg, '--no-options', '--homedir', str(self.keyring), '--batch',
                                     '--no-autostart', '--trust-model', 'pgp', '--import-ownertrust'],
                                    input=f'CD0108E1596C6A351E07B20EC2FD56678394CC1C:{value}:\n',
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        ownertrust(6)
        result = self.run_collector()
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        shutil.rmtree(self.project / 'dist')
        ownertrust(2)
        result = self.run_collector()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('MSYS2 source signature not fully trusted', result.stderr)
        self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())
        ownertrust(6)
        with (self.root / 'fixture.tar').open('ab') as archive:
            archive.write(b'tampered')
        result = self.run_collector()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('MSYS2 source signature verification failed', result.stderr)
        self.assertFalse((self.project/'dist/webzy-1.0.7-windows-build-materials.tar').exists())

    def test_staged_dll_mismatch_blocks_release(self):
        (self.portable/'SDL2.dll').write_bytes(b'altered')
        result=self.run_collector()
        self.assertNotEqual(result.returncode,0)
        self.assertIn('Staged DLL differs from SDK',result.stderr)


if __name__ == '__main__':
    unittest.main()
