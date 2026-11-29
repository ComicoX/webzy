#!/usr/bin/env python3
"""Check that release metadata agrees with the optional Git tag."""
import json
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
version = json.loads((root / 'pkg/appinfo.json').read_text())['version']
cmake = re.search(r'project\(webzy VERSION (\d+\.\d+\.\d+)\b', (root / 'CMakeLists.txt').read_text())
if not re.fullmatch(r'\d+\.\d+\.\d+', version) or not cmake or cmake.group(1) != version:
    sys.exit('CMake and appinfo version mismatch')
identity = re.search(r'std::string version = "(\d+\.\d+\.\d+)"', (root / 'src/plex/models.h').read_text())
if not identity or identity.group(1) != version:
    sys.exit('Plex client identity version mismatch')
if len(sys.argv) > 2 or (len(sys.argv) == 2 and sys.argv[1] != 'v' + version):
    sys.exit(f'Expected tag v{version}')
print(f'Webzy {version}')
