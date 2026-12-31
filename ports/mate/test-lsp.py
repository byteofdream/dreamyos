"""Check the language servers available to Kate over stdio."""
import json
from pathlib import Path
import signal
import subprocess
import sys


CASES = {
    'pylsp': ('python', 'probe.py', "name = 'dreamy'\nname.upp\n", 'upper'),
    'clangd': ('c', 'probe.c', 'struct S { int dreamy_member; };\n'
               'int f(struct S s) { return s.dre\n; }\n', 'dreamy_member'),
}


def timeout(signum, frame):
    raise TimeoutError('language server did not finish in 60 seconds')


def check(server, proc):
    def send(method, params, request_id=None):
        message = dict(jsonrpc='2.0', method=method, params=params)
        if request_id is not None:
            message['id'] = request_id
        body = json.dumps(message).encode()
        proc.stdin.write(f'Content-Length: {len(body)}\r\n\r\n'.encode() + body)
        proc.stdin.flush()

    def request(request_id, method, params):
        send(method, params, request_id)
        while True:
            headers = {}
            while (line := proc.stdout.readline()) != b'\r\n':
                if not line:
                    raise EOFError(f'{server} closed stdout during {method}')
                key, value = line.split(b':', 1)
                headers[key.lower()] = value.strip()
            reply = json.loads(proc.stdout.read(int(headers[b'content-length'])))
            # Diagnostics and log notifications can precede any response.
            if reply.get('id') == request_id and 'method' not in reply:
                if 'error' in reply:
                    raise RuntimeError(f"{server} {method}: {reply['error']}")
                return reply['result']

    language, filename, text, expected = CASES[server]
    root = Path.home()
    uri = (root / filename).as_uri()
    request(1, 'initialize', dict(processId=None, rootUri=root.as_uri(), capabilities={}))
    send('initialized', {})
    doc = dict(uri=uri, languageId=language, version=1, text=text)
    send('textDocument/didOpen', dict(textDocument=doc))
    params = dict(textDocument=dict(uri=uri))
    if server == 'clangd':
        # Wait for parsing. Earlier completions can just echo words in the buffer.
        request(2, 'textDocument/documentSymbol', params)
    params['position'] = dict(line=1, character=len(text.splitlines()[1]))
    result = request(3, 'textDocument/completion', params)
    items = result['items'] if isinstance(result, dict) else result or []
    if server == 'clangd':
        items = [item for item in items if item.get('kind') == 5]  # CompletionItemKind.Field
    labels = [item['label'].split('(')[0].strip() for item in items]
    if expected not in labels:
        raise RuntimeError(f'{server} missing {expected} from completions {labels[:10]}')
    request(4, 'shutdown', None)
    send('exit', None)
    proc.stdin.close()
    if proc.wait() != 0:
        raise RuntimeError(f'{server} exited with status {proc.returncode}')


signal.signal(signal.SIGALRM, timeout)
for server in sys.argv[1:] or CASES:
    if server not in CASES:
        sys.exit(f'Unknown language server: {server}')
    with subprocess.Popen([server], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        signal.alarm(60)
        try:
            check(server, proc)
        finally:
            signal.alarm(0)
            if proc.poll() is None:
                proc.kill()
    print(f'mate-test: {server} completion OK', flush=True)
