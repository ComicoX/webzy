#!/usr/bin/env python3
"""Version resolver regression tests, independent of the current release number."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ENV = dict(os.environ)
ENV.pop('WEBZY_RELEASE_TAG', None)

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / 'VERSION').write_text('2.3.4\n')
    shutil.copytree(ROOT / 'cmake', root / 'cmake')
    def resolve(tag=None, expected=None):
        env = dict(ENV)
        if tag is not None:
            env['WEBZY_RELEASE_TAG'] = tag
        p = subprocess.run(['cmake', f'-DSOURCE={root}', '-P', str(root / 'cmake/print-version.cmake')], env=env, capture_output=True, text=True)
        if expected is None:
            assert p.returncode != 0, p.stderr
        else:
            assert p.returncode == 0 and p.stderr.strip() == expected, p.stderr
    resolve(expected='2.3.4')
    resolve('v8.9.10', '8.9.10')
    for bad in ('8.9.10', 'v8.9', 'v08.9.10', 'v8.9.10-rc1', 'v8.9.10.1'):
        resolve(bad)
    def git(*args):
        subprocess.run(['git', '-C', str(root), *args], check=True, capture_output=True, env=ENV)
    git('init'); git('config', 'user.name', 'Test'); git('config', 'user.email', 'test@example.invalid')
    git('add', '.'); git('commit', '-m', 'baseline'); git('tag', 'v2.3.3')
    resolve(expected='2.3.4')
    git('tag', 'v2.10.0'); git('tag', 'v9.0.0-rc1')
    resolve(expected='2.10.0')
    resolve('v2.3.4', '2.3.4')
print('Version resolver tests passed')
