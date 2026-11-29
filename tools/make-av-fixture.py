#!/usr/bin/env python3
"""Build a muxed H264/AC3 sample and extract the elementary access units.
The packet fixture tests the native sink independently of the target demuxer.
"""
import pathlib, re, struct, subprocess, sys, tempfile
out = pathlib.Path(sys.argv[1])
with tempfile.TemporaryDirectory() as tmp:
    media = pathlib.Path(tmp) / 'sample.mkv'
    def run(*args):
        return subprocess.check_output(['ffmpeg','-hide_banner','-loglevel','error',*args])
    run('-f','lavfi','-i','testsrc2=size=1280x720:rate=24','-f','lavfi','-i','sine=frequency=440:sample_rate=48000','-t','10','-c:v','libx264','-threads','2','-preset','ultrafast','-pix_fmt','yuv420p','-x264-params','aud=1:repeat-headers=1:bframes=0:keyint=24:min-keyint=24:scenecut=0','-c:a','ac3','-b:a','192k','-ac','2',str(media))
    video = run('-i',str(media),'-map','0:v:0','-c','copy','-bsf:v','h264_mp4toannexb','-f','h264','pipe:1')
    audio = run('-i',str(media),'-map','0:a:0','-c','copy','-f','ac3','pipe:1')
    starts = [m.start() for m in re.finditer(rb'\x00\x00(?:\x00)?\x01\x09',video)]
    # An Annex B bitstream filter may put SPS/PPS before the first AUD.
    if len(starts)!=240: raise ValueError(f'expected 240 access units, got {len(starts)}')
    starts[0]=0; starts.append(len(video))
    if len(audio)!=313*768: raise ValueError(f'unexpected AC3 size {len(audio)}')
    packets = [(i*1000000000//24,1,video[a:b]) for i,(a,b) in enumerate(zip(starts,starts[1:]))]
    for i in range(313):
        frame=audio[i*768:(i+1)*768]
        if frame[:2]!=b'\x0b\x77': raise ValueError('bad AC3 sync')
        packets.append((i*32000000,2,frame))
    with out.open('wb') as f:
        f.write(b'WZFEED02')
        for pts,es,data in sorted(packets,key=lambda p:(p[0],p[1])):
            f.write(struct.pack('<BQI',es,pts,len(data))); f.write(data)
    if len(sys.argv)>2: pathlib.Path(sys.argv[2]).write_bytes(media.read_bytes())
print(f'Generated {len(packets)} muxed-source packets ({out.stat().st_size} bytes)')
