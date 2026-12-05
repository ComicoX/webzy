#!/usr/bin/env python3
"""Offline optional launcher package and private bridge regressions."""
import hashlib
import io
import importlib.util
import json
import os
import pty
import select
import signal
import time
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class TestBar(unittest.TestCase):
    def test_installer_subscription_disconnect(self):
        spec = importlib.util.spec_from_file_location('install_result', ROOT/'tools/check-webos-install.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        app = 'dev.webzy.launcher'
        progress = {'id': app, 'statusValue': 17, 'details': {'state': 'installing : installing'}}
        done = {'id': app, 'statusValue': 30, 'details': {'state': 'installed'}}
        disconnect = {'methodName': 'install', 'returnValue': False, 'errorCode': -1, 'errorText': 'install has been disconnected.'}
        failure = {'returnValue': False, 'errorCode': -1, 'errorText': 'installation failed'}
        def result(*events):
            return module.installed([json.dumps(e) for e in events], app)
        self.assertTrue(result({'returnValue': True, 'subscribed': True}, progress, done, disconnect))
        self.assertTrue(result(done))
        self.assertFalse(result(progress, disconnect))
        self.assertFalse(result(progress))
        self.assertFalse(result(disconnect, done))
        self.assertFalse(result(done, failure))
        self.assertFalse(result(dict(done, id='other.app'), disconnect))
        self.assertFalse(result(dict(done, statusValue=17)))
        self.assertFalse(result(done, {'status': 'FAILED'}))
        self.assertFalse(module.installed(['{bad json'], app))


    def test_native_updater_terminal_event(self):
        # Execute the exact parser embedded in the detached native updater.
        source = (ROOT/'src/platform/webos/update_install.cpp').read_text()
        parser = source.split('        installer_state() {', 1)[1].split('        i=0', 1)[0]
        shell = 'installer_state() {'+parser+'\ninstaller_state "$1"'
        done = {'id':'dev.webzy.app','statusValue':30,'details':{'state':'installed'}}
        disconnect = {'methodName':'install','returnValue':False,'errorCode':-1,'errorText':'install has been disconnected.'}
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp)/'installer.log'
            def result(*events):
                log.write_text(''.join(json.dumps(e)+'\n' for e in events))
                return subprocess.check_output(['/bin/sh','-c',shell,'fixture',str(log)],text=True).strip()
            self.assertEqual(result(done,disconnect),'installed')
            self.assertEqual(result(disconnect,done),'failed')
            self.assertEqual(result(done,{'returnValue':False,'errorText':'install failed'}),'failed')
            self.assertEqual(result(dict(done,id='dev.webzy.launcher')),'pending')
            self.assertEqual(result(dict(done,statusValue=17)),'pending')

    def test_interactive_ssh_foreground_and_interrupt(self):
        # Execute the real deploy path under a controlling PTY with an offline
        # ssh double. GNU timeout without --foreground stops terminal readers.
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp)/'ssh'
            fake.write_text("""#!/usr/bin/env python3
import os, signal, sys
assert '-tt' in sys.argv
assert os.isatty(0) and os.tcgetpgrp(0) == os.getpgrp()
def stop(sig, frame):
    # The terminal and GNU timeout can both deliver SIGINT. Model an SSH
    # process that has already started shutting down, without re-entering
    # Python's stream flush or interpreter shutdown on a second interrupt.
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    os.write(1, b'mock SSH interrupted\\n')
    os._exit(130)
signal.signal(signal.SIGINT, stop)
print('mock SSH foreground', flush=True)
while True: os.read(0, 1)
""")
            fake.chmod(0o755)
            env = dict(os.environ, PATH=tmp+os.pathsep+os.environ['PATH'], TV='test-tv.invalid')
            for command in ('launcher-home', 'launcher-run'):
                with self.subTest(command=command):
                    pid, fd = pty.fork()
                    if pid == 0:
                        os.execve('/bin/bash', ['bash', str(ROOT/'scripts/deploy-tv.sh'), command], env)
                    output = b''
                    try:
                        def until(marker):
                            nonlocal output
                            end = time.monotonic()+5
                            while marker not in output and time.monotonic() < end:
                                if select.select([fd], [], [], max(0, end-time.monotonic()))[0]:
                                    try: chunk = os.read(fd, 4096)
                                    except OSError: break
                                    if not chunk: break
                                    output += chunk
                            self.assertIn(marker, output)
                        until(b'mock SSH foreground')
                        os.write(fd, b'\x03')
                        until(b'mock SSH interrupted')
                        end = time.monotonic()+5
                        while time.monotonic() < end:
                            done, status = os.waitpid(pid, os.WNOHANG)
                            if done:
                                pid = 0
                                self.assertIn(os.waitstatus_to_exitcode(status), (130, -signal.SIGINT))
                                break
                            time.sleep(.02)
                        self.assertEqual(pid, 0, 'interactive command did not stop')
                    finally:
                        if pid:
                            try: os.killpg(pid, signal.SIGKILL)
                            except ProcessLookupError: pass
                            os.waitpid(pid, 0)
                        os.close(fd)

    def test_package(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            cmd = ['python3', str(ROOT/'tools/package-webzy-bar.py'), tmp, '--glasshouse-port', '8081']
            ipk = Path(subprocess.check_output(cmd, text=True).strip())
            data = ipk.read_bytes()
            self.assertEqual(data[:8], b'!<arch>\n')
            parts = {}
            pos = 8
            while pos < len(data):
                name = data[pos:pos+16].decode().strip()
                size = int(data[pos+48:pos+58])
                self.assertEqual(data[pos+58:pos+60], b'`\n')
                parts[name] = data[pos+60:pos+60+size]
                pos += 60+size+(size%2)
            self.assertEqual(set(parts), {'debian-binary','control.tar.gz','data.tar.gz'})
            with tarfile.open(fileobj=io.BytesIO(parts['data.tar.gz'])) as tar:
                prefix = 'usr/palm/applications/dev.webzy.launcher/'
                files = {i.name[len(prefix):]:tar.extractfile(i).read() for i in tar if i.isfile() and i.name.startswith(prefix)}
                self.assertEqual(set(files), {'appinfo.json','index.html','bar.css','bar.js','model.js','config.js','icon.png','largeIcon.png','LICENSE'})
                manifest = json.loads(files['appinfo.json'])
                self.assertEqual(manifest['version'], (ROOT/'VERSION').read_text().strip())
                self.assertEqual(manifest['defaultWindowType'],'overlay')
                self.assertTrue(manifest['transparent'])
                self.assertIn(b'8081', files['config.js'])
                for line in (out/'bar-app.sha256').read_text().splitlines():
                    digest,name = line.split('  ')
                    self.assertEqual(hashlib.sha256(files[name]).hexdigest(),digest)
            subprocess.check_output(cmd)
            self.assertEqual(ipk.read_bytes(),data)
    def test_release_bundle_and_manifest(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            cmd = ['python3', str(ROOT/'tools/package-webzy-bar.py'), tmp]
            manifest = Path(subprocess.check_output(cmd+['--release'], text=True).strip())
            value = json.loads(manifest.read_text())
            self.assertEqual(value['id'], 'dev.webzy.launcher')
            self.assertEqual(value['protocol'], 1)
            for key in ('ipk', 'helper'):
                self.assertEqual(hashlib.sha256((out/value[key]['file']).read_bytes()).hexdigest(), value[key]['sha256'])
            import base64
            bundle = json.loads((out/value['helper']['file']).read_text())
            self.assertEqual(bundle['version'], value['version'])
            self.assertEqual(set(bundle['files']), {'bridge.js','server.js','home.js','lifecycle.js','service.js','boot.sh','manager.js','manager-boot.sh'})
            for name, encoded in bundle['files'].items():
                self.assertEqual(base64.b64decode(encoded, validate=True), (ROOT/'launcher/helper'/name).read_bytes())
            subprocess.check_call(cmd+['--verify-release'])
            (out/value['helper']['file']).write_text('{}')
            self.assertNotEqual(subprocess.run(cmd+['--verify-release'], capture_output=True).returncode, 0)

    def test_bridge_and_model(self):
        subprocess.run(['node',str(ROOT/'tests/test_webos_bar.js')],check=True,timeout=30)

if __name__ == '__main__':
    unittest.main()
