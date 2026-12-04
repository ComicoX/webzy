#!/usr/bin/env python3
"""Generate Webzy's original launcher mark; no external dependencies."""
import struct, sys, zlib, math
from pathlib import Path

def raster(n):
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
        for x in range(n):
            samples=[pixel((x+(i+.5)/3)/n,(y+(j+.5)/3)/n) for i in range(3) for j in range(3)]
            a=sum(v[3] for v in samples);raw.extend([int(sum(v[k]*v[3] for v in samples)/a) if a else 0 for k in range(3)]+[a//9])
    return raw

def icon(n):
    pixels=raster(n)
    raw=b"".join(b"\0"+pixels[y*n*4:(y+1)*n*4] for y in range(n))
    def chunk(t,d):return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',n,n,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')

# Windows uses uncompressed 32-bit DIBs for small icons and PNG for 256px.
# All images come from the same original launcher mark; no Pillow dependency.
WINDOWS_ICON_SIZES=(16,24,32,48,64,128,256)

def windows_icon():
    entries=[]; images=[]
    offset=6+16*len(WINDOWS_ICON_SIZES)
    for n in WINDOWS_ICON_SIZES:
        if n==256:
            data=icon(n)
        else:
            pixels=raster(n)
            # ICO DIBs are bottom-up BGRA followed by a row-aligned AND mask.
            bgra=bytearray()
            for y in reversed(range(n)):
                for x in range(n):
                    r,g,b,a=pixels[(y*n+x)*4:(y*n+x+1)*4]
                    bgra.extend((b,g,r,a))
            mask=bytes(((n+31)//32)*4*n)  # Original mark is fully opaque.
            data=struct.pack('<IiiHHIIiiII',40,n,2*n,1,32,0,len(bgra),0,0,0,0)+bgra+mask
        entries.append(struct.pack('<BBBBHHII',n%256,n%256,0,0,1,32,len(data),offset))
        images.append(data); offset+=len(data)
    return struct.pack('<HHH',0,1,len(entries))+b''.join(entries)+b''.join(images)

if __name__=='__main__':
    out=Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=True)
    for name,n in [('icon.png',80),('largeIcon.png',130),('webzy.png',256)]:
        (out/name).write_bytes(icon(n))
    (out/'webzy.ico').write_bytes(windows_icon())
