"""Flat Windows updater bundle contract; shared by release packaging and manifest generation."""
import re
import stat
import struct
import zipfile

MARKER = '.webzy-portable-bundle'
MARKER_CONTENTS = b'Webzy portable bundle v1\n'
MAX_ZIP = 512 * 1024 * 1024
MAX_UNPACKED = 1024 * 1024 * 1024
REQUIRED = {'webzy.exe', 'webzy-updater.exe', 'sdl2.dll', 'libass-9.dll',
            'largeicon.png', 'ca-bundle.crt', MARKER}


def valid_name(name):
    if not re.fullmatch(r'[A-Za-z0-9._+\-]{1,120}', name) or name.endswith('.'):
        return False
    lower = name.lower()
    stem = lower.split('.')[0]
    if re.fullmatch(r'con|prn|aux|nul|com[0-9]|lpt[0-9]', stem):
        return False
    return lower in REQUIRED - {MARKER} or name == MARKER or lower == 'appfont.ttf' or bool(stem and lower.endswith('.dll'))


def validate_pe(stream):
    header = stream.read(64)
    if len(header) != 64 or header[:2] != b'MZ':
        raise ValueError('Windows application/helper is not PE')
    offset = struct.unpack_from('<I', header, 60)[0]
    if offset < 64 or offset > 1024 * 1024:
        raise ValueError('Invalid PE header offset')
    stream.seek(offset)
    pe = stream.read(26)
    if len(pe) != 26 or pe[:6] != b'PE\0\0\x64\x86' or pe[24:26] != b'\x0b\x02':
        raise ValueError('Windows application/helper is not x86-64 PE32+')


def validate_zip(path):
    if not path.is_file() or path.is_symlink() or not 0 < path.stat().st_size <= MAX_ZIP:
        raise ValueError('Missing, invalid or oversized Windows ZIP')
    with zipfile.ZipFile(path) as z:
        entries = z.infolist()
        if len(entries) > 512 or sum(e.file_size for e in entries) > MAX_UNPACKED:
            raise ValueError('Windows ZIP extraction limits exceeded')
        seen = set()
        for entry in entries:
            name = entry.filename
            mode = (entry.external_attr >> 16) & 0xFFFF
            if (not valid_name(name) or name.lower() in seen or entry.is_dir() or
                    entry.flag_bits & 1 or entry.file_size <= 0 or
                    stat.S_IFMT(mode) not in (0, stat.S_IFREG)):
                raise ValueError(f'Unsafe Windows ZIP entry: {name}')
            seen.add(name.lower())
        if not REQUIRED <= seen or not {'webzy.exe', 'webzy-updater.exe', MARKER} <= set(z.namelist()):
            raise ValueError('Missing required Windows ZIP members')
        if z.read(MARKER) != MARKER_CONTENTS:
            raise ValueError('Invalid Windows ZIP marker')
        for name in ('webzy.exe', 'webzy-updater.exe'):
            with z.open(name) as stream:
                validate_pe(stream)
        if z.testzip() is not None:
            raise ValueError('Corrupt Windows ZIP')
