#!/usr/bin/env python3
"""Generate elementary packet fixtures on the build host."""
import json, pathlib, struct, subprocess, sys, tempfile
out=pathlib.Path(sys.argv[1]); out.mkdir(parents=True,exist_ok=True)
CASES=[('h264-ac3','libx264','h264','ac3','ac3'),('hevc-eac3','libx265','hevc','eac3','eac3'),('h264-aac','libx264','h264','aac','adts'),('hevc-dts','libx265','hevc','dca','dts'),('vp9-ac3','libvpx-vp9','ivf','ac3','ac3'),('av1-ac3','libaom-av1','ivf','ac3','ac3'),('h264-opus','libx264','h264','libopus','ogg'),('h264-pcm','libx264','h264','pcm_s16le','s16le')]
def run(*args): subprocess.run(['ffmpeg','-nostdin','-hide_banner','-loglevel','error','-y',*args],check=True)
def packets(path):
    data=json.loads(subprocess.check_output(['ffprobe','-v','error','-show_packets','-show_data','-show_entries','packet=data,size','-of','json',str(path)]))
    result=[]
    for p in data['packets']:
        b=b''.join(bytes.fromhex(line.split(':',1)[1].split('  ',1)[0].strip()) for line in p['data'].splitlines() if ':' in line)
        assert len(b)==int(p['size'])
        result.append(b)
    return result
with tempfile.TemporaryDirectory() as tmp:
    tmp=pathlib.Path(tmp)
    for name,vc,vfmt,ac,afmt in CASES:
        v=tmp/('video.'+vfmt); a=tmp/('audio.'+afmt)
        vopts={'libx264':['-preset','ultrafast','-x264-params','bframes=0:keyint=24:scenecut=0:repeat-headers=1'], 'libx265':['-preset','ultrafast','-x265-params','pools=2:frame-threads=1:bframes=0:keyint=24:scenecut=0:repeat-headers=1'], 'libvpx-vp9':['-deadline','realtime','-cpu-used','8','-lag-in-frames','0'], 'libaom-av1':['-cpu-used','8','-usage','realtime','-lag-in-frames','0']}[vc]
        run('-f','lavfi','-i','testsrc2=size=1280x720:rate=24','-t','10','-an','-c:v',vc,'-threads','2','-pix_fmt','yuv420p','-g','24',*vopts,'-f',vfmt,str(v))
        run('-f','lavfi','-i','sine=frequency=440:sample_rate=48000','-t','10','-c:a',ac,'-strict','-2','-ac','2','-b:a','192k' if ac!='dca' else '768k','-f',afmt,str(a))
        vp=packets(v)
        if ac=='pcm_s16le':
            raw=a.read_bytes(); ap=[raw[i:i+3840] for i in range(0,len(raw),3840)]
        else: ap=packets(a)
        if vc=='libaom-av1': vp=[p if (p[0]>>3)&15==2 else b'\x12\x00'+p for p in vp]
        if len(vp)!=240 or not ap or any(not p for p in vp+ap): raise RuntimeError(f'{name}: invalid packet counts {len(vp)}/{len(ap)}')
        samples={'ac3':1536,'eac3':1536,'aac':1024,'dca':512,'libopus':960,'pcm_s16le':960}[ac]
        rows=[(i*1000000000//24,1,p) for i,p in enumerate(vp)]+[(i*samples*1000000000//48000,2,p) for i,p in enumerate(ap)]
        with (out/f'matrix-{name}.bin').open('wb') as f:
            f.write(b'WZFEED02')
            for pts,es,p in sorted(rows): f.write(struct.pack('<BQI',es,pts,len(p))); f.write(p)
        print(f'{name}: {len(vp)} video, {len(ap)} audio',flush=True)
