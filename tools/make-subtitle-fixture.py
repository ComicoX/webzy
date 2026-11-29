#!/usr/bin/env python3
"""Generate a tiny original PGS display-set fixture, with a later clear.
No downloaded media or copyrighted subtitle text is used.
"""
import struct
import sys
from pathlib import Path


def segment(pts, kind, data=b''):
    return b'PG' + struct.pack('>IIBH', pts, pts, kind, len(data)) + data


def pcs(number, objects, state=0):
    return struct.pack('>HHBHBBBB', 1920, 1080, 0x10, number, state, 0, 0, len(objects)) + b''.join(objects)


def fixture():
    w, h, x, y = 48, 12, 100, 900
    obj = struct.pack('>HBBHH', 0, 0, 0, x, y)
    window = struct.pack('>BBHHHH', 1, 0, x, y, w, h)
    palette = bytes([0, 0, 0, 16, 128, 128, 0, 1, 235, 128, 128, 255])
    # One opaque run per scanline, followed by the mandatory line terminator.
    rle = bytes([0, 0x80 | w, 1, 0, 0]) * h
    object_data = struct.pack('>HH', w, h) + rle
    ods = struct.pack('>HBB', 0, 0, 0xC0) + len(object_data).to_bytes(3, 'big') + object_data
    return b''.join([segment(90000, 0x16, pcs(0, [obj], 0x80)),
                     segment(90000, 0x17, window), segment(90000, 0x14, palette),
                     segment(90000, 0x15, ods), segment(90000, 0x80),
                     segment(270000, 0x16, pcs(1, [])), segment(270000, 0x80)])


if __name__ == '__main__':
    Path(sys.argv[1]).write_bytes(fixture())
