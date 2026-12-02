#!/usr/bin/env python3
"""Extract the tagged release's notes from CHANGELOG.md."""
import re
import sys
from pathlib import Path


def extract_notes(changelog, tag):
    if not re.fullmatch(r'v(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', tag):
        raise ValueError('Expected a stable vMAJOR.MINOR.PATCH tag')
    version = tag[1:]
    headings = list(re.finditer(r'^##[ \t]+([^\r\n]+)', changelog, re.MULTILINE))
    matches = [i for i, heading in enumerate(headings)
               if heading[1].strip() in (version, f'{version} (in development)')]
    if len(matches) != 1:
        raise ValueError(f'Expected exactly one CHANGELOG.md section for {version}')
    i = matches[0]
    end = headings[i + 1].start() if i + 1 < len(headings) else len(changelog)
    notes = changelog[headings[i].end():end].strip()
    if not notes:
        raise ValueError(f'Empty release notes for {version}')
    return notes + '\n'


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3):
        sys.exit('Usage: release-notes.py TAG [CHANGELOG]')
    path = Path(sys.argv[2]) if len(sys.argv) == 3 else Path(__file__).resolve().parents[1] / 'CHANGELOG.md'
    try:
        sys.stdout.write(extract_notes(path.read_text(encoding='utf-8'), sys.argv[1]))
    except (ValueError, OSError) as exc:
        sys.exit(str(exc))
