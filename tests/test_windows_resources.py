#!/usr/bin/env python3
"""Check Windows icon/metadata sources, or inspect actual staged native binaries."""
import argparse
import ctypes
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SIZES = (16, 24, 32, 48, 64, 128, 256)
DESCRIPTIONS = {'webzy': 'Webzy - Plex and Emby client', 'webzy-updater': 'Webzy Updater'}
COPYRIGHT = 'ComicoX (Raileanu Cosmin)'


class ResourceSources(unittest.TestCase):
    def test_icon_directory_and_original_art(self):
        data = (ROOT / 'pkg/webzy.ico').read_bytes()
        self.assertEqual(struct.unpack_from('<HHH', data), (0, 1, len(SIZES)))
        offset = 6 + 16 * len(SIZES)
        for i, size in enumerate(SIZES):
            width, height, colors, reserved, planes, depth, length, start = struct.unpack_from('<BBBBHHII', data, 6 + 16*i)
            self.assertEqual((width or 256, height or 256, colors, reserved, planes, depth), (size, size, 0, 0, 1, 32))
            self.assertEqual(start, offset)
            image = data[start:start+length]
            self.assertEqual(len(image), length)
            if size == 256:
                self.assertEqual(image, (ROOT / 'pkg/webzy.png').read_bytes())
            else:
                self.assertEqual(struct.unpack_from('<IiiHHI', image), (40, size, 2*size, 1, 32, 0))
                self.assertEqual(length, 40 + size*size*4 + ((size+31)//32)*4*size)
            offset += length
        self.assertEqual(offset, len(data))

    @unittest.skipUnless(shutil.which('cmake'), 'CMake required')
    def test_version_template_current_and_future(self):
        with tempfile.TemporaryDirectory(prefix='webzy resources ') as temp:
            folder = Path(temp)
            # Exercise absolute resource paths with spaces, not just the repository path.
            (folder/'cmake').mkdir()
            (folder/'pkg').mkdir()
            for f in ('cmake/windows-resources.cmake', 'cmake/version.cmake', 'pkg/windows-version.rc.in', 'pkg/webzy.ico', 'VERSION'):
                shutil.copyfile(ROOT/f, folder/f)
            script = folder/'configure.cmake'
            script.write_text('''cmake_minimum_required(VERSION 3.20)
set(SOURCE "${CMAKE_CURRENT_LIST_DIR}")
include("${SOURCE}/cmake/version.cmake")
set(PROJECT_VERSION "${WEBZY_VERSION}")
string(REPLACE "." ";" parts "${PROJECT_VERSION}")
list(GET parts 0 PROJECT_VERSION_MAJOR)
list(GET parts 1 PROJECT_VERSION_MINOR)
list(GET parts 2 PROJECT_VERSION_PATCH)
include("${SOURCE}/cmake/windows-resources.cmake")
webzy_configure_windows_resource("${SOURCE}/webzy.rc" webzy "Webzy - Plex and Emby client")
webzy_configure_windows_resource("${SOURCE}/webzy-updater.rc" webzy-updater "Webzy Updater")
''')
            for version in ((ROOT/'VERSION').read_text().strip(), '12.34.56'):
                env = dict(os.environ, WEBZY_RELEASE_TAG='v'+version)
                result = subprocess.run(['cmake', '-P', str(script)], env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
                for name, description in DESCRIPTIONS.items():
                    rc = (folder/(name+'.rc')).read_text()
                    self.assertIn(f'1 ICON "{(folder/"pkg/webzy.ico").as_posix()}"', rc)
                    for key in ('FILEVERSION', 'PRODUCTVERSION'):
                        self.assertIn(f'{key} {version.replace(".", ",")},0', rc)
                    for key, value in {'FileDescription': description, 'ProductName': 'Webzy', 'FileVersion': version,
                                       'ProductVersion': version, 'LegalCopyright': COPYRIGHT,
                                       'InternalName': name, 'OriginalFilename': name+'.exe'}.items():
                        self.assertIn(f'VALUE "{key}", "{value}\\0"', rc)
                    self.assertNotIn('@PROJECT_VERSION', rc)
            env = dict(os.environ, WEBZY_RELEASE_TAG='v65536.0.0')
            result = subprocess.run(['cmake', '-P', str(script)], env=env, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('16 bits', result.stderr)


def verify_native(path, version, name):
    """Use Windows' own resource APIs; load the image as data, never execute it."""
    from ctypes import wintypes as w
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    versions = ctypes.WinDLL('version', use_last_error=True)
    def api(dll, name, result, *args):
        fn = getattr(dll, name)
        fn.restype = result
        fn.argtypes = args
        return fn
    handle = api(kernel, 'LoadLibraryExW', w.HMODULE, w.LPCWSTR, w.HANDLE, w.DWORD)(str(path), None, 0x22)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    find = api(kernel, 'FindResourceW', w.HRSRC, w.HMODULE, ctypes.c_void_p, ctypes.c_void_p)
    load = api(kernel, 'LoadResource', w.HGLOBAL, w.HMODULE, w.HRSRC)
    size = api(kernel, 'SizeofResource', w.DWORD, w.HMODULE, w.HRSRC)
    lock = api(kernel, 'LockResource', ctypes.c_void_p, w.HGLOBAL)
    free = api(kernel, 'FreeLibrary', w.BOOL, w.HMODULE)
    def resource(identifier, kind):
        res = find(handle, identifier, kind)
        if not res:
            raise AssertionError(f'{path}: missing resource {kind}/{identifier}')
        ptr = lock(load(handle, res))
        length = size(handle, res)
        if not ptr or not length:
            raise AssertionError(f'{path}: empty resource {kind}/{identifier}')
        return ctypes.string_at(ptr, length)
    try:
        group = resource(1, 14)  # RT_GROUP_ICON
        assert struct.unpack_from('<HHH', group) == (0, 1, len(SIZES)), path
        found = []
        for i in range(len(SIZES)):
            width, height, _, _, planes, depth, length, identifier = struct.unpack_from('<BBBBHHIH', group, 6+14*i)
            assert (width or 256) == (height or 256) and planes == 1 and depth == 32, path
            assert len(resource(identifier, 3)) == length, path  # RT_ICON
            found.append(width or 256)
        assert sorted(found) == list(SIZES), path
        resource(1, 16)  # RT_VERSION
    finally:
        free(handle)
    getsize = api(versions, 'GetFileVersionInfoSizeW', w.DWORD, w.LPCWSTR, ctypes.POINTER(w.DWORD))
    getinfo = api(versions, 'GetFileVersionInfoW', w.BOOL, w.LPCWSTR, w.DWORD, w.DWORD, ctypes.c_void_p)
    query = api(versions, 'VerQueryValueW', w.BOOL, ctypes.c_void_p, w.LPCWSTR, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(w.UINT))
    unused = w.DWORD()
    size = getsize(str(path), ctypes.byref(unused))
    assert size, path
    buf = ctypes.create_string_buffer(size)
    assert getinfo(str(path), 0, size, buf), path
    def value(key):
        ptr, count = ctypes.c_void_p(), w.UINT()
        assert query(buf, key, ctypes.byref(ptr), ctypes.byref(count)), (path, key)
        return ptr, count.value
    ptr, count = value('\\')
    assert count >= 52, path
    signature, _, file_ms, file_ls, product_ms, product_ls = struct.unpack_from('<6I', ctypes.string_at(ptr, count))
    major, minor, patch = map(int, version.split('.'))
    assert signature == 0xFEEF04BD and (file_ms, file_ls, product_ms, product_ls) == ((major<<16)|minor, patch<<16, (major<<16)|minor, patch<<16), path
    expected = {'FileDescription': DESCRIPTIONS[name], 'ProductName': 'Webzy', 'FileVersion': version,
                'ProductVersion': version, 'LegalCopyright': COPYRIGHT, 'InternalName': name,
                'OriginalFilename': name+'.exe'}
    for key, expected_value in expected.items():
        ptr, count = value('\\StringFileInfo\\040904b0\\'+key)
        actual = ctypes.wstring_at(ptr, count).rstrip('\0')
        assert actual == expected_value, (path, key, actual, expected_value)
    print(f'{path.name}: icon and version resources verified ({version})')


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--native-build':
        parser = argparse.ArgumentParser()
        parser.add_argument('--native-build', type=Path, required=True)
        args = parser.parse_args()
        if sys.platform != 'win32':
            parser.error('native resource checks require Windows Python')
        build = args.native_build.resolve()
        version = (build/'webzy-version.txt').read_text().strip()
        for name in DESCRIPTIONS:
            verify_native(build/'portable'/(name+'.exe'), version, name)
    else:
        unittest.main()
