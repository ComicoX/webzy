"""Host-side tests for private TLS staging, using mocked ARM ELF metadata."""
import importlib.util
import pathlib
import tempfile
import unittest
from unittest.mock import patch

root = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('stage_webos_libs', root/'tools/stage-webos-libs.py')
staging = importlib.util.module_from_spec(spec)
spec.loader.exec_module(staging)

class TestTLSStaging(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        base = pathlib.Path(self.temp.name)
        self.sysroot = base/'sysroot'
        self.tls = base/'tls'
        self.out = base/'stage/lib'
        self.binary = base/'webzy'
        self.binary.write_text('app')
        (self.sysroot/'usr/lib').mkdir(parents=True)
        (self.tls/'lib').mkdir(parents=True)
        self.sdk_curl = self.sysroot/'usr/lib/libcurl.so.4'
        self.sdk_curl.write_text('SDK legacy curl')
        self.curl = self.tls/'lib/libcurl.so.4'
        self.ssl = self.tls/'lib/libssl.so.3'
        self.crypto = self.tls/'lib/libcrypto.so.3'
        for lib in (self.curl, self.ssl, self.crypto):
            lib.write_text('private '+lib.name)
        self.deps = {self.binary: ['libcurl.so.4','libssl.so.3','libcrypto.so.3'],
                     self.curl: ['libssl.so.3','libcrypto.so.3','libc.so.6'],
                     self.ssl: ['libcrypto.so.3'], self.crypto: ['libc.so.6'],
                     self.sdk_curl: ['libssl.so.1.1']}
    def stage(self):
        with patch.object(staging, 'arm32', return_value=True), patch.object(staging, 'needed', side_effect=lambda p:self.deps[p]):
            staging.stage(self.binary,self.sysroot,self.out,self.tls)
    def test_private_tls_overrides_sdk(self):
        self.stage()
        self.assertEqual((self.out/'libcurl.so.4').read_text(), 'private libcurl.so.4')
        self.assertEqual({p.name for p in self.out.iterdir()},{'libcurl.so.4','libssl.so.3','libcrypto.so.3'})
    def test_legacy_dependency_rejected(self):
        self.deps[self.curl].append('libssl.so.1.1')
        with self.assertRaisesRegex(ValueError,'legacy OpenSSL'):
            self.stage()
    def test_missing_private_curl_rejected(self):
        self.curl.unlink()
        with self.assertRaisesRegex(ValueError,'private TLS build'):
            self.stage()
    def test_symlink_outside_target_roots_rejected(self):
        self.curl.unlink()
        self.curl.symlink_to(self.binary)
        with self.assertRaisesRegex(ValueError,'approved target roots'):
            self.stage()

if __name__ == '__main__':
    unittest.main()
