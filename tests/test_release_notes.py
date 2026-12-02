#!/usr/bin/env python3
"""Check release note extraction without contacting GitHub."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/release-notes.py'


def run(tag, path=None):
    args = [sys.executable, str(TOOL), tag]
    if path is not None:
        args.append(str(path))
    return subprocess.run(args, capture_output=True, text=True)


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'CHANGELOG.md'
    path.write_bytes(b'# Changelog\r\n\r\n## 2.0.10 (in development)\r\n- Newer\r\n## 2.0.1\r\n- First\r\n- Second\r\n## 1.9.9\r\n- Older\r\n')
    for tag, expected in [('v2.0.10', '- Newer\n'), ('v2.0.1', '- First\n- Second\n'), ('v1.9.9', '- Older\n')]:
        result = run(tag, path)
        assert result.returncode == 0 and result.stdout == expected, result
    for tag in ('v2.0.0', '2.0.1', 'v02.0.1', 'v2.0.1-rc1'):
        result = run(tag, path)
        assert result.returncode != 0 and not result.stdout, result
    for text in ('## 2.0.1\n\n## 1.0.0\n- Older\n',
                 '## 2.0.1\n- First\n## 2.0.1 (in development)\n- Duplicate\n'):
        path.write_text(text, encoding='utf-8')
        result = run('v2.0.1', path)
        assert result.returncode != 0 and not result.stdout, result

version = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
result = run('v' + version)
assert result.returncode == 0 and result.stdout.strip(), result
print('Release note extraction tests passed')
