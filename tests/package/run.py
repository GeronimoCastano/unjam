# Drives a packaged Unjam against the stand-in printer: run.py PROGRAM. Uses the command line and the MCP server.
import json, os, pathlib, socket, subprocess as sp, sys, tempfile, threading, time
app_path = str(pathlib.Path(sys.argv[1]).resolve())
here = pathlib.Path(__file__).parent
work = pathlib.Path(tempfile.mkdtemp())
(work / 'data').mkdir()
env = dict(os.environ, KUI_HEADLESS='1', KUI_SOFTWARE='1', KUI_FRAMES='1000000000', KUI_DATA_DIR=str(work / 'data') + os.sep)
threading.Timer(80, lambda: (print('too slow', flush=True), os._exit(9))).start()
log = work / 'printer.log'
printer = sp.Popen([sys.executable, str(here / 'printer.py'), str(here.parent.parent / 'devices/hp-laserjet-mfp-m426fdn.xml'),
                    str(here.parent / 'data/page.jpg'), '3', '0.3', '8641', str(log)])
for _ in range(100):
    try: socket.create_connection(('127.0.0.1', 8641), 1).close(); break
    except OSError: time.sleep(.1)
app = sp.Popen([app_path], env=env)
time.sleep(4)

def call(*words):
    done = sp.run([app_path, '--call', *words], env=env, capture_output=True, text=True, timeout=20)
    print(words[0], done.returncode, (done.stdout + done.stderr).strip()[:300], flush=True)
    assert done.returncode == 0, words
    return done.stdout

def settled():
    for _ in range(80):
        status = json.loads(call('status'))
        if not status['scanning']:
            return status
        time.sleep(.2)
    raise AssertionError('the scan never ended')

code = 1
agent = None
try:
    call('use_printer', '{"address": "127.0.0.1:8641"}')
    time.sleep(1)
    call('scan')
    status = settled()
    assert len(status['files']) == 3 and not status['problem'], status
    target = work / 'out.pdf'
    call('save_pdf', json.dumps({'path': str(target)}))
    data = target.read_bytes()
    assert data.startswith(b'%PDF') and data.count(b'/DCTDecode') == 3, len(data)
    agent = sp.Popen([app_path, '--mcp'], env=env, stdin=sp.PIPE, stdout=sp.PIPE, text=True)
    def ask(number, method, **params):
        agent.stdin.write(json.dumps(dict(jsonrpc='2.0', id=number, method=method, params=params)) + '\n')
        agent.stdin.flush()
        return json.loads(agent.stdout.readline())['result']
    print(ask(1, 'initialize', protocolVersion='2025-06-18', capabilities={}, clientInfo=dict(name='test', version='1'))['serverInfo'])
    assert 'files' in ask(2, 'tools/call', name='status', arguments={})['content'][0]['text']
    seen = log.read_text()
    assert seen.count('page') == 3, seen
    print('PASSED: three pages scanned, PDF saved, MCP answered')
    code = 0
finally:
    for process in (agent, app, printer):
        if process: process.kill()
    sys.stdout.flush()
    if code and log.exists(): print(log.read_text(), flush=True)
    if code:
        import traceback; traceback.print_exc()
    os._exit(code)
