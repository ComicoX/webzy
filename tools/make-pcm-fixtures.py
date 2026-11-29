#!/usr/bin/env python3
"""Generate compressed source audio, NOT predecoded PCM, for on-TV decoder tests."""
import pathlib, subprocess, sys, tempfile
out=pathlib.Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=True)
def run(*args): subprocess.run(['ffmpeg','-nostdin','-hide_banner','-loglevel','error','-y',*args],check=True)
with tempfile.TemporaryDirectory() as td:
    video=pathlib.Path(td)/'video.mkv'
    run('-f','lavfi','-i','testsrc2=size=1280x720:rate=24','-t','10','-an','-c:v','libx264','-threads','2','-preset','ultrafast','-x264-params','bframes=0:keyint=24:min-keyint=24:scenecut=0:repeat-headers=1',str(video))
    for name,enc,rate,channels in [('dts','dca',48000,6),('truehd','truehd',48000,2),('flac','flac',96000,2),('opus','libopus',48000,2)]:
        dest=out/f'fallback-{name}.mkv'
        run('-i',str(video),'-f','lavfi','-i',f'sine=frequency=440:sample_rate={rate}','-t','10','-map','0:v:0','-map','1:a:0','-c:v','copy','-c:a',enc,'-strict','-2','-ac',str(channels),str(dest))
        print(f'{name}: {dest.stat().st_size} bytes',flush=True)
