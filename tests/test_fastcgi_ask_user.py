"""Exercise optional questions against the real FastCGI server and a local model."""
import http.server
from loopback_http import LoopbackHTTPServer
import json
import os
from pathlib import Path
import queue
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time


class Model(http.server.BaseHTTPRequestHandler):
    requests = queue.Queue()
    rejected_media = queue.Queue()
    title_requests = queue.Queue()
    gate_titles = False

    def log_message(self, *args):
        pass

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        if self.path.endswith('/images/generations') and body.get('prompt') in (
                'Policy fixture', 'Rewritten fixture', 'Closed endpoint fixture'):
            if (body['prompt'] == 'Closed endpoint fixture' and
                    body['model'] == 'doubao-seedream-5-0-pro-260628'):
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.end_headers()
                png = ('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42m'
                       'Nk+A8AAQUBAScY42YAAAAASUVORK5CYII=')
                self.wfile.write(json.dumps({'data': [{'b64_json': png}]}).encode())
                return
            self.rejected_media.put(body['model'])
            self.send_response(400)
            self.send_header('Content-Type', 'application/json')
            self.end_headers()
            if body['prompt'] == 'Closed endpoint fixture':
                self.wfile.write(b'{"error":{"code":"InvalidEndpoint.ClosedEndpoint"}}')
                return
            self.wfile.write(json.dumps({'error': {
                'code': 'OutputImageSensitiveContentDetected.PolicyViolation',
                'message': 'Output may be related to copyright restrictions.'}}).encode())
            return
        release = threading.Event()
        if any(m.get('role') == 'system' and
               m.get('content', '').startswith("Summarize the user's underlying task")
               for m in body.get('messages', [])):
            release.delta = {'content': '{"title":"Question regression"}'}
            self.title_requests.put((body, release))
            if not self.gate_titles:
                release.set()
        else:
            self.requests.put((body, release))
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.end_headers()
        if not release.wait(12):
            return
        delta = {'choices': [{'index': 0, 'delta': release.delta}]}
        try:
            self.wfile.write(('data: ' + json.dumps(delta) + '\n\n'
                             'data: [DONE]\n\n').encode())
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            pass


def record(kind, data=b''):
    return struct.pack('!BBHHBB', 1, kind, 1, len(data), 0, 0) + data


def read_exact(stream, size):
    data = b''
    while len(data) < size:
        chunk = stream.recv(size - len(data))
        assert chunk, 'FastCGI server closed the connection'
        data += chunk
    return data


def request(path, route, payload, user=''):
    body = json.dumps(payload).encode()
    params = {'REQUEST_METHOD': 'POST', 'REQUEST_URI': route, 'PATH_INFO': route,
              'SCRIPT_NAME': '', 'QUERY_STRING': '', 'CONTENT_TYPE': 'application/json',
              'CONTENT_LENGTH': str(len(body)), 'HTTP_X_REMOTE_USER': user}
    encoded = b''
    for key, value in params.items():
        key, value = key.encode(), value.encode()
        def length(n):
            return bytes([n]) if n < 128 else struct.pack('!I', n | 0x80000000)
        encoded += length(len(key)) + length(len(value)) + key + value
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(10)
        client.connect(str(path))
        client.sendall(record(1, struct.pack('!HB5x', 1, 0)) + record(4, encoded) +
                       record(4) + record(5, body) + record(5))
        output = b''
        while True:
            _, kind, _, size, padding, _ = struct.unpack('!BBHHBB', read_exact(client, 8))
            data = read_exact(client, size + padding)[:size]
            if kind == 6:
                output += data
            if kind == 3:
                break
    head, body = output.decode().split('\r\n\r\n', 1)
    assert any(f'Status: {code}' in head for code in (200, 201, 202)), output
    return json.loads(body)


def event_socket(endpoint, session, user, last_id=0):
    client = socket.socket(socket.AF_UNIX)
    client.settimeout(20)
    client.connect(str(endpoint))
    route = f'/api/sessions/{session}/events'
    params = {'REQUEST_METHOD': 'GET', 'REQUEST_URI': route,
              'QUERY_STRING': '', 'CONTENT_LENGTH': '0',
              'HTTP_X_REMOTE_USER': user}
    if last_id:
        params['HTTP_LAST_EVENT_ID'] = str(last_id)
    encoded = b''
    for key, value in params.items():
        key, value = key.encode(), value.encode()
        def length(n):
            return bytes([n]) if n < 128 else struct.pack('!I', n | 0x80000000)
        encoded += length(len(key)) + length(len(value)) + key + value
    client.sendall(record(1, struct.pack('!HB5x', 1, 0)) +
                   record(4, encoded) + record(4) + record(5))
    return client


class EventStream:
    def __init__(self, endpoint, session, user, last_id=0):
        self.socket = event_socket(endpoint, session, user, last_id)
        self.condition = threading.Condition()
        self.events = []
        self.error = None
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()
        self.wait('ready')

    def _read(self):
        text = ''
        headers = False
        decoder = __import__('codecs').getincrementaldecoder('utf-8')()
        try:
            while True:
                _, kind, _, size, padding, _ = struct.unpack('!BBHHBB', read_exact(self.socket, 8))
                data = read_exact(self.socket, size + padding)[:size]
                if kind == 3:
                    break
                if kind != 6:
                    continue
                text += decoder.decode(data)
                if not headers:
                    if '\r\n\r\n' not in text:
                        continue
                    head, text = text.split('\r\n\r\n', 1)
                    assert 'Status: 200' in head, head
                    headers = True
                while '\n\n' in text:
                    block, text = text.split('\n\n', 1)
                    fields = {}
                    for line in block.splitlines():
                        if ':' in line and not line.startswith(':'):
                            key, value = line.split(':', 1)
                            fields[key] = value.lstrip()
                    if 'data' not in fields:
                        continue
                    event = (int(fields.get('id', '0')), fields.get('event', 'message'),
                             json.loads(fields['data']))
                    with self.condition:
                        self.events.append(event)
                        self.condition.notify_all()
        except (OSError, AssertionError, ValueError) as error:
            with self.condition:
                self.error = str(error)
                self.condition.notify_all()

    def wait(self, kind, after=0, turn=None, timeout=8):
        deadline = time.monotonic() + timeout
        with self.condition:
            while True:
                for event_id, event_kind, data in self.events:
                    if event_kind == kind and (event_id > after or (not after and not event_id)):
                        if turn is None or data.get('turn_id') == turn:
                            return event_id, data
                remaining = deadline - time.monotonic()
                assert remaining > 0, (kind, turn, self.events, self.error)
                self.condition.wait(remaining)

    def close(self):
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.socket.close()
        self.thread.join(timeout=2)


def wait_event(stream, session, kind, after=0):
    return stream.wait(kind, after)


def main():
    binary = Path(sys.argv[1]).resolve()
    model = LoopbackHTTPServer(('127.0.0.1', 0), Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    releases = []
    process = None
    stream = None
    try:
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-question-') as temp:
            root = Path(temp)
            database, endpoint = root / 'test.db', root / 'server.sock'
            config = root / 'config.toml'
            config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[features]
hooks = false
[model.text]
provider = "openai"
model = "question-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_QUESTION_TEST_KEY"
retry_count = 0
''')
            if os.environ.get('MORPH_FCGI_TEST_DATABASE_URL'):
                with config.open('a') as database_config:
                    database_config.write('\n[database]\ndriver = "postgresql"\n'
                                          'url_env = "MORPH_FCGI_TEST_DATABASE_URL"\n'
                                          'tls_mode = "disable"\n')
            env = dict(os.environ, MORPH_FCGI_CONFIG=str(config), MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"), MORPH_FCGI_DB=str(database),
                       MORPH_FCGI_LISTEN='unix:' + str(endpoint), MORPH_FCGI_WORKERS='2',
                       MORPH_FCGI_TRUST_HDR='X-Remote-User', MORPH_FCGI_RUNTIME_MIN_WORKERS='1',
                       MORPH_FCGI_RUNTIME_MAX_WORKERS='1', MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'), MORPH_QUESTION_TEST_KEY='local-test',
                       HOME=str(root))
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=log)
                deadline = time.monotonic() + 8
                while time.monotonic() < deadline:
                    if endpoint.exists():
                        try:
                            admin = request(endpoint, '/api/install',
                                            {'username': 'questiontest', 'password': 'test-password-123'})
                            break
                        except (OSError, AssertionError):
                            pass
                    assert process.poll() is None, (root / 'stderr.log').read_text()
                    time.sleep(.05)
                else:
                    raise AssertionError('FastCGI server did not start')
                user = admin['user_id']
                session = request(endpoint, '/api/sessions', {'name': 'Questions'}, user)['id']
                stream = EventStream(endpoint, session, user)
                request(endpoint, f'/api/sessions/{session}/turns', {'prompt': 'Choose settings'}, user)

                def ask(arguments):
                    _, release = Model.requests.get(timeout=8)
                    releases.append(release)
                    release.delta = {'tool_calls': [{'index': 0, 'id': 'ask-' + arguments['question'],
                        'type': 'function', 'function': {'name': 'ask_user',
                        'arguments': json.dumps(arguments)}}]}
                    release.set()

                def result(expected, source):
                    body, release = Model.requests.get(timeout=8)
                    releases.append(release)
                    data = [json.loads(m['content']) for m in body['messages']
                            if m['role'] == 'tool' and 'ask_user_response' in m['content']][-1]
                    data = data.get('data', data)
                    assert data['answers'] == expected and data['resolution'] == source, data
                    return release

                args = {'question': 'first', 'choices': ['A', 'B'], 'recommended_indices': [1],
                        'response_policy': 'optional', 'timeout_seconds': 1}
                ask(args)
                first_event, first = wait_event(stream, session, 'ask_user')
                release = result(['B'], 'timeout_recommended')
                release.delta = {'tool_calls': [{'index': 0, 'id': 'ask-second', 'type': 'function',
                    'function': {'name': 'ask_user', 'arguments': json.dumps(dict(args, question='second'))}}]}
                release.set()
                second_event, second = wait_event(stream, session, 'ask_user', first_event)
                assert first['data']['request_id'] != second['data']['request_id']
                import test_fastcgi_api as api
                status, _, _ = api.call(endpoint, 'POST', f'/api/sessions/{session}/actions',
                    {'type': 'answer', 'payload': {'request_id': first['data']['request_id'],
                     'answers': ['A']}}, user=user)
                assert status in (404, 409), status
                release = result(['B'], 'timeout_recommended')
                release.delta = {'tool_calls': [{'index': 0, 'id': 'ask-third', 'type': 'function',
                    'function': {'name': 'ask_user', 'arguments': json.dumps(dict(args, question='third'))}}]}
                release.set()
                _, third = wait_event(stream, session, 'ask_user', second_event)
                request_id = third['data']['request_id']
                assert third['data']['selection_mode'] == 'single'
                request(endpoint, f'/api/sessions/{session}/actions', {'type': 'progress',
                        'payload': {'request_id': request_id}}, user)
                time.sleep(1.3)
                assert Model.requests.empty(), 'Editing activity did not pause auto-continue'
                request(endpoint, f'/api/sessions/{session}/actions', {'type': 'answer',
                        'payload': {'request_id': request_id, 'answers': ['custom']}}, user)
                release = result(['custom'], 'user')
                release.delta = {'content': 'Done.'}
                release.set()
                wait_event(stream, session, 'turn_end')
                print('PASS: FastCGI timeout fallback, question IDs, stale reply isolation, and editing pause')
    finally:
        if stream:
            stream.close()
        for release in releases:
            if not release.is_set():
                release.delta = {'content': 'Done.'}
                release.set()
        if process is not None:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        model.shutdown()


if __name__ == '__main__':
    main()
