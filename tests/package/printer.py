# A stand-in printer: eSCL with the capability file of a real model, a JPEG page and IPP ink levels.
import http.server,socketserver,struct,sys,time,threading
caps=open(sys.argv[1],'rb').read(); page=open(sys.argv[2],'rb').read(); pages=int(sys.argv[3]); slow=float(sys.argv[4]); port=int(sys.argv[5])
left=[0]; log=open(sys.argv[6],'w')
def ipp(body):
    ver,op,rid=struct.unpack('>HHI',body[:8]); assert op==0x0b and body[8]==1 and body[-1]==3
    a=lambda t,n,v:bytes([t])+struct.pack('>H',len(n))+n+struct.pack('>H',len(v))+v
    r=struct.pack('>HHI',0x200,0,rid)+b'\4'+a(0x41,b'printer-make-and-model',b'Test Printer 5')+a(0x23,b'printer-state',struct.pack('>i',3))
    for n,vs,t in((b'marker-names',[b'Black ink',b'Cyan ink'],0x42),(b'marker-types',[b'ink',b'ink'],0x44),(b'marker-colors',[b'#000000',b'#00FFFF'],0x42),(b'marker-levels',[struct.pack('>i',64),struct.pack('>i',12)],0x21)):
        for i,v in enumerate(vs): r+=a(t,n if i==0 else b'',v)
    return r+b'\3'
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(s,*a): pass
    def out(s,c,b=b'',**h):
        log.write(f'{s.command} {s.path} {c}\n'); log.flush()
        s.send_response(c)
        for k,v in h.items(): s.send_header(k,v)
        s.send_header('Content-Length',str(len(b))); s.end_headers(); s.wfile.write(b)
    def do_GET(s):
        if s.path=='/eSCL/ScannerCapabilities': return s.out(200,caps)
        if s.path=='/eSCL/ScannerStatus': return s.out(200,b'<x><AdfState>ScannerAdfLoaded</AdfState></x>')
        if s.path.endswith('/NextDocument') and left[0]>0:
            time.sleep(slow); left[0]-=1
            log.write('page\n'); s.send_response(200); s.send_header('Transfer-Encoding','chunked'); s.end_headers()
            for i in range(0,len(page),30000):
                p=page[i:i+30000]; s.wfile.write(b'%x\r\n'%len(p)+p+b'\r\n')
            s.wfile.write(b'0\r\n\r\n'); return
        s.out(404)
    def do_POST(s):
        b=s.rfile.read(int(s.headers['Content-Length']))
        if s.path=='/ipp/print': return s.out(200,ipp(b))
        assert b'ScanSettings' in b; left[0]=pages; s.out(201,Location=f'http://localhost:{port}/eSCL/ScanJobs/1')
    def do_DELETE(s): left[0]=0; s.out(200)
class Server(http.server.ThreadingHTTPServer):
    # The usual way looks up this computer's name first, which takes many seconds on some machines.
    def server_bind(s): socketserver.TCPServer.server_bind(s); s.server_name,s.server_port='localhost',port
Server(('127.0.0.1',port),H).serve_forever()
