#!/usr/bin/env python3
"""Host-side coverage of the optional EIM probe; no TV access."""
import json
import os
from pathlib import Path
import subprocess
import shutil
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DEPLOY = ROOT / 'scripts/deploy-tv.sh'
MANIFEST = ROOT / 'pkg/appinfo.json.in'


class VirtualInputTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        directory = Path(self.temp.name)
        self.calls = directory / 'calls.jsonl'
        self.env = dict(os.environ, TV='fixture.invalid', PATH=str(directory) + os.pathsep + os.environ['PATH'],
                        CALLS=str(self.calls), MANIFEST=MANIFEST.read_text(), REPLY='{"returnValue":true}', STATUS_REPLY='{"returnValue":true,"devices":[]}', SSH_FAIL='')
        mock = directory / 'ssh'
        mock.write_text('''#!/usr/bin/env python3
import json, os, sys
with open(os.environ['CALLS'], 'a') as f: f.write(json.dumps(sys.argv[1:]) + '\\n')
command = sys.argv[-1]
if 'cat ' in command:
    print(os.environ['MANIFEST'])
elif os.environ['SSH_FAIL']:
    sys.exit(255)
elif 'getAllInputStatus' in command:
    print(os.environ['STATUS_REPLY'])
else:
    print(os.environ['REPLY'])
''')
        mock.chmod(0o755)

    def run_deploy(self, *args):
        return subprocess.run(['bash', str(DEPLOY), *args], env=self.env, capture_output=True, text=True, timeout=10)

    def commands(self):
        if not self.calls.exists():
            return []
        calls = [json.loads(line) for line in self.calls.read_text().splitlines()]
        for call in calls:
            self.assertIn('root@fixture.invalid', call)
            self.assertNotIn(' -a ', call[-1])
        return [call[-1] for call in calls]

    def test_explicit_migration_command_uses_authorized_ssh_only(self):
        result = self.run_deploy('migrate-settings')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.commands(), ['sh -s'])
        self.assertIn('back up the new settings', result.stdout)

    def test_registration_uses_installed_manifest_and_exact_input(self):
        result = self.run_deploy('input-register')
        self.assertEqual(result.returncode, 0, result.stderr)
        commands = self.commands()
        self.assertEqual(len(commands), 3)
        self.assertFalse(any("live-service.enabled" in c for c in commands))
        self.assertIn('io.github.comicox.webzy/appinfo.json', commands[0])
        self.assertIn('com.webos.service.eim/getAllInputStatus', commands[1])
        self.assertIn('com.webos.service.eim/addDevice', commands[2])
        self.assertIn('"appId":"io.github.comicox.webzy"', commands[2])
        self.assertIn('"type":"MVPD_IP"', commands[2])
        self.assertIn('"pigImage":""', commands[2])
        self.assertIn('"mvpdIcon":""', commands[2])
        self.assertIn('Registration acknowledged', result.stdout)

    def test_already_registered_preserves_input(self):
        self.env['STATUS_REPLY'] = json.dumps({'returnValue': True, 'devices': [{'id': 'MVPD_IP-io.github.comicox.webzy', 'appId': 'io.github.comicox.webzy', 'chosen': True}]})
        result = self.run_deploy('input-register')
        self.assertEqual(result.returncode, 0, result.stderr)
        commands = self.commands()
        self.assertEqual(len(commands), 2)
        self.assertIn('getAllInputStatus', commands[1])
        self.assertFalse(any('addDevice' in c for c in commands))

    def test_old_manifest_refuses_mutation(self):
        for value in (False, 'true', None):
            with self.subTest(value=value):
                self.calls.unlink(missing_ok=True)
                manifest = json.loads(MANIFEST.read_text())
                manifest['supportGIP'] = value
                self.env['MANIFEST'] = json.dumps(manifest)
                self.assertNotEqual(self.run_deploy('input-register').returncode, 0)
                self.assertEqual(len(self.commands()), 1)

    def test_eim_failure_not_success(self):
        for reply in ('{"returnValue":false,"errorText":"Denied"}', '{}', 'true', '{bad', '{"returnValue":1}'):
            with self.subTest(reply=reply):
                self.env['REPLY'] = reply
                result = self.run_deploy('input-register')
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn('Registration acknowledged', result.stdout)
        self.env['SSH_FAIL'] = '1'
        self.assertNotEqual(self.run_deploy('input-register').returncode, 0)

    def test_status_is_read_only_and_removal_targets_only_webzy(self):
        self.assertEqual(self.run_deploy('launcher-status').returncode, 0)
        self.env['STATUS_REPLY'] = json.dumps({'returnValue': True, 'devices': [{'id': 'MVPD_IP-io.github.comicox.webzy', 'appId': 'io.github.comicox.webzy'}]})
        self.assertEqual(self.run_deploy('input-remove').returncode, 0)
        status, inspect, remove, disable = self.commands()
        self.assertIn('getAllInputStatus', inspect)
        self.assertIn("rm -f ", disable)
        self.assertIn("live-service.enabled", disable)
        self.assertIn('com.webos.service.eim/getAllInputStatus', status)
        self.assertNotIn('addDevice', status)
        self.assertIn('com.webos.service.eim/deleteDevice', remove)
        self.assertIn('{"appId":"io.github.comicox.webzy"}', remove)

    def test_launcher_install_order_and_failed_registration(self):
        # Exercise the actual command dispatcher without packaging or a TV.
        fixture = Path(self.temp.name) / 'dispatch' / 'scripts'
        fixture.mkdir(parents=True)
        for name in ('deploy-tv.sh', 'common.sh'):
            shutil.copy2(ROOT / 'scripts' / name, fixture / name)
        for name, tag in (('webos-bar.sh', 'bar'), ('webos-input.sh', 'input')):
            script = fixture / name
            script.write_text('#!/bin/sh\nprintf "%s %s\\n" ' + tag + ' "$1" >> "$ORDER"\n'
                              'if [ "$1" = activate-local ] && [ "$FAIL_REGISTER" = 1 ]; then exit 1; fi\n')
            script.chmod(0o755)
        order = fixture / 'order'
        for failure, expected in (('0', ['bar install', 'bar activate-local', 'bar bootstrap', 'bar manager-local']),
                                  ('1', ['bar install', 'bar activate-local'])):
            order.unlink(missing_ok=True)
            result = subprocess.run(['bash', str(fixture / 'deploy-tv.sh'), 'launcher-install'],
                                    env=dict(self.env, ORDER=str(order), FAIL_REGISTER=failure),
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode == 0, failure == '0', result.stderr)
            self.assertEqual(order.read_text().splitlines(), expected)
        order.unlink(missing_ok=True)
        result = subprocess.run(['bash', str(fixture / 'deploy-tv.sh'), 'launcher-live-disable'],
                                env=dict(self.env, ORDER=str(order), FAIL_REGISTER='0'),
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(order.read_text().splitlines(), ['bar live-disable'])

    def test_invalid_flag_combinations_do_not_contact_tv(self):
        for args in (('--launcher', 'build'), ('--launcher', 'run'), ('--launcher', '--launcher'),
                     ('--launcher', 'install', 'extra'), ('--launcher',), ('launcher', 'extra'), ('input-remove', 'extra')):
            self.assertNotEqual(self.run_deploy(*args).returncode, 0)
        self.assertEqual(self.commands(), [])


if __name__ == '__main__':
    unittest.main()
