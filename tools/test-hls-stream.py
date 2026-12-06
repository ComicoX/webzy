#!/usr/bin/env python3
"""Bounded HLS transport tests using a local HTTP server and synthetic TS packets."""
import http.server, pathlib, subprocess, sys, tempfile, threading
from urllib.parse import urlsplit, parse_qs
segments = [bytes([0x47, i])+bytes([i])*186 for i in range(1,4)]
# Make multiple TS packets per segment and test reads across nonaligned boundaries.
segments = [s * 137 for s in segments]
refreshes = 0
leaks = []
retries = {}
class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        global refreshes
        url = urlsplit(self.path)
        path=url.path
        if path == '/leak':
            leaks.append(self.path); self.send_error(403);return
        if parse_qs(url.query).get('X-Plex-Token') != ['test-token']:
            self.send_error(401);return
        if path=='/retry.m3u8':
            body='#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nretry0.ts\n#EXTINF:1,\nretry1.ts\n#EXTINF:1,\nretry2.ts\n#EXT-X-ENDLIST\n'
        elif path.startswith('/retry') and path.endswith('.ts'):
            retries[path]=retries.get(path,0)+1
            if retries[path]==1:
                self.send_response(503);self.send_header('Content-Length','0');self.end_headers();return
            body=segments[int(path[6])]
        elif path=='/master.m3u8':
            body='#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000000\nmedia/list.m3u8\n'
        elif path=='/media/list.m3u8':
            body='#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:20\n#EXTINF:1,\n../seg0.ts\n#EXTINF:1,\n/seg1.ts\n#EXTINF:1,\n/seg2.ts\n#EXT-X-ENDLIST\n'
        elif path=='/live.m3u8':
            refreshes += 1
            if refreshes==1: body='#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:10\n#EXTINF:1,\nseg0.ts\n'
            else: body='#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:11\n#EXTINF:1,\nseg1.ts\n#EXTINF:1,\nseg2.ts\n#EXT-X-ENDLIST\n'
        elif path=='/waiting.m3u8': body='#EXTM3U\n#EXT-X-TARGETDURATION:1\n'
        elif path=='/cross.m3u8': body=f'#EXTM3U\n#EXTINF:1,\nhttp://localhost:{self.server.server_port}/leak\n#EXT-X-ENDLIST\n'
        elif path=='/redirect.m3u8': body='#EXTM3U\n#EXTINF:1,\nredirect.ts\n#EXT-X-ENDLIST\n'
        elif path=='/redirect.ts':
            self.send_response(302);self.send_header('Location','/leak');self.end_headers();return
        elif path=='/encrypted.m3u8': body='#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI="/leak"\n#EXTINF:1,\nseg0.ts\n'
        elif path=='/range.m3u8': body='#EXTM3U\n#EXTINF:1,\n#EXT-X-BYTERANGE:188@0\nseg0.ts\n'
        elif path=='/invalid.m3u8': body='#EXTM3U\n#EXTINF:1,\ninvalid.ts\n#EXT-X-ENDLIST\n'
        elif path=='/invalid.ts': body=b'not transport stream'
        elif path in ('/seg0.ts','/seg1.ts','/seg2.ts'): body=segments[int(path[4])]
        else: self.send_error(404);return
        if isinstance(body,str):body=body.encode()
        self.send_response(200);self.send_header('Content-Length',str(len(body)));self.end_headers()
        try:self.wfile.write(body)
        except (BrokenPipeError,ConnectionResetError):pass
server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
t=threading.Thread(target=server.serve_forever,daemon=True);t.start()
try:
    with tempfile.TemporaryDirectory() as directory:
        expected=pathlib.Path(directory)/'expected.ts';expected.write_bytes(b''.join(segments))
        for case,success in [('master',True),('retry',True),('live',True),('waiting',True),('cross',False),('redirect',False),('encrypted',False),('range',False),('invalid',False)]:
            url=f'http://127.0.0.1:{server.server_port}/{case}.m3u8?X-Plex-Token=test-token'
            r=subprocess.run([sys.argv[1],url,'cancel' if case=='waiting' else str(expected)],capture_output=True,text=True,timeout=15)
            if (r.returncode==0)!=success:raise RuntimeError(f'{case}: {r.stdout} {r.stderr}')
            print(f'PASS {case}: {(r.stdout if success else r.stderr).strip()}',flush=True)
        if leaks:raise RuntimeError('cross-origin or redirect request was made')
        if retries!={f'/retry{i}.ts':2 for i in range(3)}:raise RuntimeError('segment retries did not preserve sequence')
finally:server.shutdown();server.server_close();t.join()
