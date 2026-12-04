"""Configure-only coverage of the shared native/cross UCRT64 SDK selection."""
import pathlib
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

MODULE = pathlib.Path(__file__).resolve().parents[1] / 'cmake/windows-cross-deps.cmake'
HEADERS = ('SDL2/SDL.h', 'SDL2/SDL_ttf.h', 'SDL2/SDL_image.h', 'curl/curl.h',
           'mpv/client.h', 'openssl/ssl.h', 'archive.h')
LIBS = ('SDL2', 'SDL2_ttf', 'SDL2_image', 'curl', 'mpv', 'ssl', 'crypto', 'archive')


@unittest.skipUnless(shutil.which('cmake'), 'CMake required')
class TestWindowsSdk(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = pathlib.Path(temp.name)
        self.sdk = self.root / 'SDK with spaces' / 'ucrt64'
        for relative in [f'include/{h}' for h in HEADERS] + [f'lib/lib{x}.dll.a' for x in LIBS]:
            path = self.sdk / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        self.source = self.root / 'source'
        self.source.mkdir()
        (self.source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(sdk_fixture LANGUAGES NONE)
# Simulate platform selection only, not a compiler or Windows runtime.
set(WIN32 TRUE)
set(CMAKE_CROSSCOMPILING ${SIM_CROSS})
set(CMAKE_HOST_SYSTEM_NAME ${SIM_HOST})
set(PkgConfig_FOUND TRUE)
include("''' + MODULE.as_posix() + '''")
if(PkgConfig_FOUND)
  message(FATAL_ERROR "pkg-config should be bypassed")
endif()
foreach(dep SDL2 SDL2_TTF SDL2_IMAGE LIBCURL MPV OPENSSL ARCHIVE)
  if(NOT ${dep}_OK OR NOT TARGET PkgConfig::${dep})
    message(FATAL_ERROR "Missing target ${dep}")
  endif()
endforeach()
get_target_property(mpv PkgConfig::MPV INTERFACE_LINK_LIBRARIES)
get_target_property(ssl PkgConfig::OPENSSL INTERFACE_LINK_LIBRARIES)
get_target_property(inc PkgConfig::MPV INTERFACE_INCLUDE_DIRECTORIES)
file(WRITE "${CMAKE_BINARY_DIR}/resolved.txt" "${mpv}\\n${ssl}\\n${inc}\\n")
''')

    def configure(self, native=True, **extra):
        args = {'SIM_CROSS': 'OFF' if native else 'ON',
                'SIM_HOST': 'Windows' if native else 'Linux',
                'WEBZY_WINDOWS_NATIVE_PREFIX' if native else 'WEBZY_WINDOWS_CROSS_PREFIX': self.sdk.as_posix()}
        args.update(extra)
        generator = ['-G', 'Ninja'] if sys.platform == 'win32' else []
        return subprocess.run(['cmake', *generator, '-S', str(self.source), '-B', str(self.root / 'build'),
                               *[f'-D{k}={v}' for k, v in args.items()]],
                              capture_output=True, text=True)

    def check_success(self, native):
        r = self.configure(native)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        expected = self.sdk.resolve().as_posix()
        actual = (self.root / 'build/resolved.txt').read_text().splitlines()
        wanted = [expected + '/lib/libmpv.dll.a', expected + '/lib/libssl.dll.a;' + expected + '/lib/libcrypto.dll.a',
                  expected + '/include']
        self.assertEqual([os.path.normcase(line) for line in actual], [os.path.normcase(line) for line in wanted])

    def test_native_paths_with_spaces(self):
        self.check_success(True)

    def test_cross_paths_with_spaces(self):
        self.check_success(False)

    def test_missing_native_library_reports_native_deps(self):
        (self.sdk / 'lib/libmpv.dll.a').unlink()
        r = self.configure()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('libmpv.dll.a', r.stderr)
        self.assertIn('scripts/dev-windows.sh deps', r.stderr)

    def test_wrong_host_rejected(self):
        r = self.configure(SIM_HOST='Linux')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('only for native Windows builds', r.stderr)

    def test_both_prefixes_rejected(self):
        r = self.configure(WEBZY_WINDOWS_CROSS_PREFIX=self.sdk.as_posix())
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('Select exactly one Windows SDK prefix', r.stderr)

    def test_escape_rejected(self):
        path = self.sdk / 'lib/libmpv.dll.a'
        path.unlink()
        outside = self.root / 'foreign.dll.a'
        outside.touch()
        try:
            path.symlink_to(outside)
        except OSError:
            self.skipTest('symlinks unavailable')
        r = self.configure()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('escapes target prefix', r.stderr)


if __name__ == '__main__':
    unittest.main()
