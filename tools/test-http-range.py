#!/usr/bin/env python3
"""Local byte-range contract test; no internet or media-server credentials."""
import http.server, pathlib, re, subprocess, sys, tempfile, threading
payload=bytes(range(256))*7000
attempts={}
class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        m=re.fullmatch(r'bytes=(\d+)-(\d+)',self.headers.get('Range',''))
        if not m: self.send_error(400);return
        first,end=map(int,m.groups());end=min(end,len(payload)-1)
        body=payload[first:end+1]
        key=(self.path,first)
        attempts[key]=attempts.get(key,0)+1
        if self.path=='/retry' and attempts[key]==1:
            self.send_response(503);self.send_header('Content-Length','0');self.end_headers();return
        if self.path=='/denied':
            self.send_response(403);self.send_header('Content-Length','0');self.end_headers();return
        if self.path=='/unavailable':
            self.send_response(503);self.send_header('Content-Length','0');self.end_headers();return
        if self.path=='/redirect':
            self.send_response(302);self.send_header('Location','/ok');self.end_headers();return
        self.send_response(200 if self.path=='/ignored' else 206)
        total=len(payload)+(1 if self.path=='/changed' and first else 0)
        if self.path!='/missing':self.send_header('Content-Range',f'bytes {first+(1 if self.path=="/wrong" else 0)}-{end}/{total}')
        self.send_header('Content-Length',str(len(body)));self.end_headers()
        try:self.wfile.write(body)
        except (BrokenPipeError,ConnectionResetError):pass
server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
try:
    with tempfile.TemporaryDirectory() as d:
        file=pathlib.Path(d)/'expected.bin';file.write_bytes(payload)
        for case,ok in [('ok',True),('retry',True),('denied',False),('unavailable',False),('wrong',False),('ignored',False),('missing',False),('changed',False),('redirect',False)]:
            r=subprocess.run([sys.argv[1],f'http://127.0.0.1:{server.server_port}/{case}',str(file)],capture_output=True,text=True,timeout=20)
            if (r.returncode==0)!=ok:raise RuntimeError(f'{case}: {r.stdout} {r.stderr}')
            print(f'PASS {case}: {"range source accepted" if ok else "invalid response rejected"}',flush=True)
    if attempts.get(('/denied',0))!=1 or attempts.get(('/unavailable',0))!=3:raise RuntimeError('retry policy not bounded or retried authorization failure')
finally:server.shutdown();server.server_close();thread.join()
