#!/usr/bin/env python3
"""Verify package identity across ar, control, packageinfo and installed files."""
import io
import json
from pathlib import Path, PurePosixPath
import sys
import tarfile

APP = 'io.github.comicox.webzy'
LEGACY_APP = 'dev.webzy.app'


def ar_members(path):
    with path.open('rb') as f:
        if f.read(8) != b'!<arch>\n':
            raise ValueError('Not an IPK ar archive')
        members = {}
        while header := f.read(60):
            if len(header) != 60 or header[58:] != b'`\n':
                raise ValueError('Malformed IPK ar header')
            name = header[:16].decode('ascii').strip().rstrip('/')
            size = int(header[48:58].decode('ascii').strip())
            if name in members or size < 0 or size > 128 * 1024 * 1024:
                raise ValueError('Invalid IPK ar member')
            data = f.read(size)
            if len(data) != size or (size % 2 and f.read(1) != b'\n'):
                raise ValueError('Truncated IPK ar member')
            members[name] = data
        if set(members) != {'debian-binary', 'control.tar.gz', 'data.tar.gz'} or members['debian-binary'] != b'2.0\n':
            raise ValueError('Unexpected IPK ar members')
        return members


def verify(path, app_id, version):
    if app_id not in (APP, LEGACY_APP):
        raise ValueError('Unknown Webzy app identity')
    members = ar_members(path)
    with tarfile.open(fileobj=io.BytesIO(members['control.tar.gz']), mode='r:gz') as tf:
        control = tf.extractfile('control').read(65537).decode('utf-8')
        fields = {}
        for line in control.splitlines():
            key, _, val = line.partition(': ')
            if key in fields:
                raise ValueError('Duplicate IPK control field')
            fields[key] = val
        if len(control) > 65536 or fields.get('Package') != app_id or fields.get('Version') != version or fields.get('Architecture') != 'arm':
            raise ValueError('IPK control identity/version/architecture mismatch')
    app = f'usr/palm/applications/{app_id}'
    package = f'usr/palm/packages/{app_id}'
    parents = {'usr', 'usr/palm', 'usr/palm/applications', 'usr/palm/packages'}
    with tarfile.open(fileobj=io.BytesIO(members['data.tar.gz']), mode='r:gz') as tf:
        files = {}
        for member in tf:
            name = member.name
            if name in files or name != str(PurePosixPath(name)) or '..' in PurePosixPath(name).parts or not (member.isdir() or member.isfile()):
                raise ValueError('Unexpected or unsafe IPK member')
            if not ((name in parents and member.isdir()) or name == app or name.startswith(app + '/') or name == package or name == package + '/packageinfo.json'):
                raise ValueError(f'IPK contains an unexpected application/package path: {name}')
            files[name] = member
        def read_json(name):
            member = files.get(name)
            if member is None or not member.isfile() or not 0 < member.size <= 65536:
                raise ValueError(f'Missing or invalid IPK metadata: {name}')
            return json.load(tf.extractfile(member))
        info = read_json(app + '/appinfo.json')
        pkg = read_json(package + '/packageinfo.json')
        if info.get('id') != app_id or info.get('version') != version or info.get('type') != 'native' or info.get('main') != 'webzy' or info.get('supportGIP') is not True:
            raise ValueError('IPK appinfo identity or native launch mismatch')
        if pkg.get('id') != app_id or pkg.get('app') != app_id or pkg.get('version') != version or pkg.get('loc_name') != info.get('title') or pkg.get('package_format_version') != 2:
            raise ValueError('IPK packageinfo identity/version mismatch')
        expected_title = 'Webzy (migration)' if app_id == LEGACY_APP else 'Webzy'
        if info.get('title') != expected_title:
            raise ValueError('IPK role/title mismatch')
        for name in ('webzy', 'appfont.ttf', 'ca-bundle.crt', 'icon.png', 'largeIcon.png', 'webzy.png', 'lib/libass-plx.so.0', 'lib/libcurl.so.4', 'lib/libssl.so.3', 'lib/libcrypto.so.3'):
            m = files.get(app + '/' + name)
            if m is None or not m.isfile() or m.size <= 0 or (name == 'webzy' and not m.mode & 0o111):
                raise ValueError(f'Missing or invalid native IPK file: {name}')
        # The host fixture and real package both carry an ARM ELF header.
        elf = tf.extractfile(files[app + '/webzy']).read(20)
        if len(elf) != 20 or elf[:6] != b'\x7fELF\x01\x01' or elf[18:20] != b'\x28\x00':
            raise ValueError('IPK main executable is not ARM ELF32')


if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit('Usage: validate-webos-ipk.py IPK APP_ID VERSION')
    try:
        verify(Path(sys.argv[1]), sys.argv[2], sys.argv[3])
    except (ValueError, OSError, tarfile.TarError, KeyError) as error:
        sys.exit(str(error))
