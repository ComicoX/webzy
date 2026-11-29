#!/usr/bin/env python3
"""Generate 240 Annex B access units at 24 fps, without frame reordering."""
import pathlib, re, struct, subprocess, sys
out = pathlib.Path(sys.argv[1])
raw = subprocess.check_output(['ffmpeg','-hide_banner','-loglevel','error','-f','lavfi','-i','testsrc2=size=1280x720:rate=24','-frames:v','240','-an','-c:v','libx264','-threads','2','-preset','ultrafast','-pix_fmt','yuv420p','-x264-params','aud=1:repeat-headers=1:bframes=0:keyint=24:min-keyint=24:scenecut=0','-f','h264','pipe:1'])
starts = [m.start() for m in re.finditer(rb'\x00\x00(?:\x00)?\x01\x09', raw)]
if len(starts) != 240 or starts[0] != 0: raise RuntimeError('unexpected access unit layout')
starts.append(len(raw))
with out.open('wb') as f:
    f.write(b'WZFEED01')
    for a,b in zip(starts,starts[1:]):
        if not 0 < b-a <= 1024*1024: raise RuntimeError('invalid AU size')
        f.write(struct.pack('<I',b-a)); f.write(raw[a:b])
print(f'Generated {len(starts)-1} H264 access units, {out.stat().st_size} bytes')
