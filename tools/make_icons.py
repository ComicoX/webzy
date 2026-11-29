#!/usr/bin/env python3
"""Generate Webzy's original launcher mark; no external dependencies."""
import struct, sys, zlib, math
from pathlib import Path

def icon(n):
    def polygon(x,y,pts):
        return all((b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0])>=0 for a,b in zip(pts,pts[1:]+pts[:1]))
    def segment(x,y,a,b):
        dx,dy=b[0]-a[0],b[1]-a[1]; t=max(0,min(1,((x-a[0])*dx+(y-a[1])*dy)/(dx*dx+dy*dy)))
        return math.hypot(x-a[0]-t*dx,y-a[1]-t*dy)
    def pixel(x,y):
        d=math.hypot(max(abs(x-.5)-.35,0),max(abs(y-.5)-.35,0))
        if d>.135:return (11,16,32,255)
        col=(int(18+20*(1-y)),int(20+20*(1-y)),int(27+25*(1-y)),255)
        # Angular W, warm gradient, with forward-play cutout.
        points=[(.20,.32),(.34,.70),(.48,.42),(.62,.70),(.79,.32)]
        if min(segment(x,y,a,b) for a,b in zip(points,points[1:]))<.052:
            col=(255,int(202-55*y),int(107-35*y),255)
        if polygon(x,y,[(.61,.20),(.82,.31),(.61,.42)]):col=(255,242,214,255)
        return col
    raw=bytearray()
    for y in range(n):
        raw.append(0)
        for x in range(n):
            samples=[pixel((x+(i+.5)/3)/n,(y+(j+.5)/3)/n) for i in range(3) for j in range(3)]
            a=sum(v[3] for v in samples);raw.extend([int(sum(v[k]*v[3] for v in samples)/a) if a else 0 for k in range(3)]+[a//9])
    def chunk(t,d):return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',n,n,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')
out=Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=True)
for name,n in [('icon.png',80),('largeIcon.png',130),('webzy.png',256)]: (out/name).write_bytes(icon(n))
