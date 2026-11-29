#!/usr/bin/env python3
"""Verify build-time IDs without needing SDL or an ARM SDK."""
import pathlib
import subprocess
import tempfile

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / 'cmake/build-id.cmake'

def run(*args, cwd=None):
    return subprocess.check_output(args, cwd=cwd, text=True).strip()

with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    src = root / 'source'
    src.mkdir()
    out = root / 'version.h'
    def build(release='OFF'):
        run('cmake', '-DBASE=1.0.1', f'-DRELEASE={release}', f'-DSOURCE={src}', f'-DOUTPUT={out}', '-P', str(SCRIPT))
        return out.read_text().split('"')[1]
    assert build() == '1.0.1-local'
    run('git', 'init', '-q', cwd=src)
    (src / 'tracked').write_text('first')
    run('git', 'add', 'tracked', cwd=src)
    run('git', '-c', 'user.name=Test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'first', cwd=src)
    sha = run('git', 'rev-parse', '--short=12', 'HEAD', cwd=src)
    assert build() == f'1.0.1-g{sha}'
    mtime = out.stat().st_mtime_ns
    assert build() == f'1.0.1-g{sha}' and out.stat().st_mtime_ns == mtime
    (src / 'tracked').write_text('changed')
    assert build() == f'1.0.1-g{sha}-dirty'
    run('git', 'checkout', '--', 'tracked', cwd=src)
    (src / 'untracked').write_text('new')
    assert build() == f'1.0.1-g{sha}-dirty'
    assert build('ON') == '1.0.1'
    (src / 'untracked').unlink()
    assert build() == f'1.0.1-g{sha}'
print('Build ID regression checks passed')
