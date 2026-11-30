#!/usr/bin/env python3
"""Resolve the same numeric version as CMake, optionally using a release tag."""
import os
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
if len(sys.argv) > 2:
    sys.exit('Usage: check-version.py [vMAJOR.MINOR.PATCH]')
env = os.environ.copy()
if len(sys.argv) == 2:
    env['WEBZY_RELEASE_TAG'] = sys.argv[1]
result = subprocess.run(['cmake', f'-DSOURCE={root}', '-P', str(root / 'cmake/print-version.cmake')], env=env, text=True, capture_output=True)
if result.returncode:
    sys.exit(result.stderr)
print('Webzy ' + result.stderr.strip())
