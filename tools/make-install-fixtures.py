#!/usr/bin/env python3
"""Original short media for noninteractive decoder checks. No external media or TV needed to generate."""
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

def ffmpeg(*args):
    subprocess.run(['ffmpeg', '-nostdin', '-hide_banner', '-loglevel', 'error', '-y', *map(str, args)], check=True, timeout=30)


def main(out):
    out.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory() as td:
        video = Path(td) / 'video.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'color=c=black:s=320x180:r=24', '-t', '4', '-an',
               '-c:v', 'libx264', '-threads', '1', '-preset', 'ultrafast',
               '-x264-params', 'bframes=0:keyint=24:min-keyint=24:scenecut=0:repeat-headers=1', video)
        # FFmpeg's TrueHD encoder does not offer 7.1 on all hosts. Test a real
        # 5.1 bitstream, plus 96 kHz stereo to exercise the resampler. DTS here
        # is a core stream, not a DTS-HD MA encoder.
        for name, enc, rate, channels in [
            ('truehd-51', 'truehd', 48000, 6),
            ('truehd-96k', 'truehd', 96000, 2),
            ('dts-51', 'dca', 48000, 6),
            ('eac3-51', 'eac3', 48000, 6),
            ('ac3-51', 'ac3', 48000, 6),
            ('aac-20', 'aac', 48000, 2),
        ]:
            ffmpeg('-i', video, '-f', 'lavfi', '-i', f'sine=frequency=440:sample_rate={rate}',
                   '-t', '2', '-map', '0:v:0', '-map', '1:a:0', '-c:v', 'copy',
                   '-c:a', enc, '-strict', '-2', '-ac', channels, out / (name + '.mkv'))
    print('Generated headless test media: ' + ', '.join(p.name for p in sorted(out.iterdir())), flush=True)


if __name__ == '__main__':
    main(Path(sys.argv[1]))
