"""Verify session pagination/history, JSON escaping, request ids, and limits."""
import base64
import http.server
from concurrent.futures import ThreadPoolExecutor
from loopback_http import LoopbackHTTPServer
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

import test_fastcgi_ask_user as harness

FCGI_MAX_BODY_BYTES = 4 * 1024 * 1024


def call(endpoint, method, route, payload=None, user='', query='',
         content_length=None, extra=None):
    body = b'' if payload is None else json.dumps(payload).encode()
    params = {
        'REQUEST_METHOD': method,
        'REQUEST_URI': route,
        'PATH_INFO': route.split('?', 1)[0],
        'SCRIPT_NAME': '',
        'QUERY_STRING': query,
        'CONTENT_TYPE': 'application/json',
        'CONTENT_LENGTH': str(len(body) if content_length is None
                              else content_length),
        'HTTP_X_REMOTE_USER': user,
    }
    if extra:
        params.update(extra)

    encoded = b''
    for key, value in params.items():
        key, value = key.encode(), value.encode()

        def length(n):
            return bytes([n]) if n < 128 else struct.pack('!I', n | 0x80000000)

        encoded += length(len(key)) + length(len(value)) + key + value
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(10)
        client.connect(str(endpoint))
        client.sendall(harness.record(1, struct.pack('!HB5x', 1, 0)) +
                       harness.record(4, encoded) + harness.record(4) +
                       harness.record(5, body) + harness.record(5))
        output = b''
        while True:
            _, kind, _, size, padding, _ = struct.unpack(
                '!BBHHBB', harness.read_exact(client, 8))
            data = harness.read_exact(client, size + padding)[:size]
            if kind == 6:
                output += data
            if kind == 3:
                break
    head, raw = output.decode().split('\r\n\r\n', 1)
    lines = head.split('\r\n')
    status = next(int(line.split()[1]) for line in lines
                  if line.startswith('Status:'))
    headers = {}
    for line in lines[1:]:
        if ':' in line:
            key, value = line.split(':', 1)
            headers[key.strip().lower()] = value.strip()
    return status, headers, raw


def wait_for_install(endpoint, process, stderr):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if endpoint.exists():
            try:
                return harness.request(endpoint, '/api/install',
                                       {'username': 'apitest',
                                        'password': 'test-password-123'})
            except (OSError, AssertionError, json.JSONDecodeError):
                pass
        assert process.poll() is None, stderr.read_text()
        time.sleep(.05)
    raise AssertionError('FastCGI server did not start')


def main():
    binary = Path(sys.argv[1]).resolve()
    model = LoopbackHTTPServer(('127.0.0.1', 0), harness.Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    process = None
    try:
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-api-') as temp:
            root = Path(temp)
            database = root / 'test.db'
            endpoint = root / 'server.sock'
            config = root / 'config.toml'
            config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[features]
hooks = false
[model.text]
provider = "openai"
model = "api-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_API_TEST_KEY"
retry_count = 0
''')
            if os.environ.get('MORPH_FCGI_TEST_DATABASE_URL'):
                with config.open('a') as database_config:
                    database_config.write('\n[database]\ndriver = "postgresql"\n'
                                          'url_env = "MORPH_FCGI_TEST_DATABASE_URL"\n'
                                          'tls_mode = "disable"\n')
            env = dict(os.environ,
                       MORPH_FCGI_CONFIG=str(config), MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"),
                       MORPH_FCGI_DB=str(database),
                       MORPH_FCGI_LISTEN='unix:' + str(endpoint),
                       MORPH_FCGI_WORKERS='2',
                       MORPH_FCGI_TRUST_HDR='X-Remote-User',
                       MORPH_FCGI_ALLOW_SIGNUP='1',
                       MORPH_FCGI_RUNTIME_MIN_WORKERS='1',
                       MORPH_FCGI_RUNTIME_MAX_WORKERS='1',
                       MORPH_FCGI_RUNTIME_QUEUE_MAX='2',
                       MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'),
                       MORPH_API_TEST_KEY='local-test',
                       HOME=str(root))
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(binary)], env=env,
                                           stdout=log, stderr=log)
                admin = wait_for_install(endpoint, process, root / 'stderr.log')
                user = admin['user_id']
                name = 'quote " and \\ slash\nnewline'
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    {'name': name, 'model': 'demo'}, user)
                assert status == 201, (status, raw)
                session = json.loads(raw)['id']
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    {'name': 'second'}, user)
                assert status == 201, (status, raw)

                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      user=user)
                data = json.loads(raw)
                match = [item for item in data['items']
                         if item['id'] == session]
                assert match and match[0]['name'] == name, data

                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      query='limit=1', user=user)
                data = json.loads(raw)
                assert data['limit'] == 1 and data['has_more'] is True, data
                assert len(data['items']) == 1, data
                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      query='limit=1&offset=1', user=user)
                data = json.loads(raw)
                assert data['offset'] == 1 and data['has_more'] is False, data
                assert len(data['items']) == 1, data

                renamed = 'renamed "quoted"'
                status, _, raw = call(
                    endpoint, 'PATCH', f'/api/sessions/{session}',
                    {'name': renamed}, user)
                assert status == 200, (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/sessions',
                                      user=user)
                data = json.loads(raw)
                match = [item for item in data['items']
                         if item['id'] == session]
                assert match and match[0]['name'] == renamed, data

                status, _, raw = call(
                    endpoint, 'GET', f'/api/sessions/{session}/messages',
                    user=user)
                data = json.loads(raw)
                assert status == 200 and data['items'] == [], (status, data)
                assert data['has_more'] is False, data

                status, headers, raw = call(
                    endpoint, 'GET', '/api/health',
                    extra={'HTTP_X_REQUEST_ID': 'test-req-1'}, user=user)
                assert status == 200, raw
                assert headers.get('x-request-id') == 'test-req-1', headers
                health = json.loads(raw)
                assert health['metrics']['requests_total'] >= 1, health

                # The browser omits the name for new chats. Runtime generates
                # unique names even when an older chat is called "New chat".
                status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                      {'name': 'New chat', 'model': 'default'}, user)
                assert status == 201, (status, raw)
                created = []
                for _ in range(3):
                    status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                          {'model': 'default'}, user)
                    assert status == 201, (status, raw)
                    created.append(json.loads(raw))
                with ThreadPoolExecutor(max_workers=4) as workers:
                    pending = [workers.submit(call, endpoint, 'POST', '/api/sessions',
                                              {'model': 'default'}, user) for _ in range(4)]
                    for future in pending:
                        status, _, raw = future.result()
                        assert status == 201, (status, raw)
                        created.append(json.loads(raw))
                assert len({item['id'] for item in created}) == 7, created
                assert len({item['name'] for item in created}) == 7, created
                for item in created:
                    status, _, raw = call(endpoint, 'GET', f"/api/sessions/{item['id']}", user=user)
                    assert status == 200 and json.loads(raw)['name'] == item['name'], (status, raw)
                status, _, raw = call(endpoint, 'GET', '/api/sessions', user=user)
                listed = {item['id'] for item in json.loads(raw)['items']}
                assert status == 200 and all(item['id'] in listed for item in created), raw

                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    content_length=FCGI_MAX_BODY_BYTES + 1, user=user)
                assert status == 413, (status, raw)
                status, _, raw = call(
                    endpoint, 'POST', '/api/sessions',
                    content_length='abc', user=user)
                assert status == 413, (status, raw)
                # File manager protocol: arbitrary workspace formats, original
                # absolute history links, output mounts and confined downloads.
                workspace = root / 'runtime' / user / 'workspace'
                folder = workspace / 'demo'
                folder.mkdir()
                (folder / 'agents').mkdir()
                contents = {'page.html': '<h1>preview</h1>',
                            '报告 #1.md': '# report\n',
                            'data.json': '{"ok":true}',
                            'image.svg': '<svg xmlns="http://www.w3.org/2000/svg"/>'}
                for filename, text in contents.items():
                    (folder / filename).write_text(text)
                output = root / 'output' / user
                output.mkdir(exist_ok=True, parents=True)
                (output / 'result.txt').write_text('generated')
                files = f'/api/sessions/{session}/files'
                query = urllib.parse.urlencode({'root': 'workspace', 'path': 'demo', 'limit': 2})
                status, _, raw = call(endpoint, 'GET', files, query=query, user=user)
                listing = json.loads(raw)
                assert status == 200 and listing['has_more'], (status, raw)
                assert listing['items'][0]['type'] == 'directory', listing
                assert listing['items'][0]['path'] == 'demo/agents', listing
                for filename, text in contents.items():
                    query = urllib.parse.urlencode({'path': f'demo/{filename}'})
                    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                    metadata = json.loads(raw)
                    assert status == 200 and metadata['name'] == filename, (status, raw)
                    assert metadata['path'] == f'demo/{filename}', metadata
                    status, headers, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                    assert status == 200 and raw == text, (status, raw)
                    assert headers['x-content-type-options'] == 'nosniff', headers
                    assert headers['content-security-policy'] == 'sandbox', headers
                    assert 'filename*=UTF-8' in headers['content-disposition'], headers
                    query = urllib.parse.urlencode({'path': str(folder / filename)})
                    status, _, raw = call(endpoint, 'GET', files + '/meta', query=query, user=user)
                    assert status == 200, (status, raw)
                query = urllib.parse.urlencode({'root': 'output', 'path': 'result.txt'})
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                assert status == 200 and raw == 'generated', (status, raw)
                with (workspace / 'large.bin').open('wb') as large:
                    large.truncate(9 * 1024 * 1024)
                status, _, raw = call(endpoint, 'GET', files + '/content',
                                      query='root=workspace&path=large.bin&preview=1', user=user)
                assert status == 413, (status, raw)
                outside = root / 'secret.txt'
                outside.write_text('not public')
                (workspace / 'escape').symlink_to(outside)
                (workspace / 'escape-dir').symlink_to(root, target_is_directory=True)
                os.mkfifo(workspace / 'pipe')
                for path in ['../secret.txt', str(outside), 'escape', 'escape-dir/secret.txt',
                             'pipe', str(root / 'runtime' / user / 'core.db')]:
                    query = urllib.parse.urlencode({'root': 'workspace', 'path': path})
                    status, _, raw = call(endpoint, 'GET', files + '/content', query=query, user=user)
                    assert status == 404, (path, status, raw)
                status, _, raw = call(endpoint, 'GET', files + '/meta', query='path=%00', user=user)
                assert status == 400, (status, raw)
                status, _, raw = call(endpoint, 'GET', files, user='')
                assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/signup',
                                      {'username': 'other-user', 'password': 'other-password'})
                assert status == 201, (status, raw)
                other = json.loads(raw)['user_id']
                status, _, raw = call(endpoint, 'GET', files, user=other)
                assert status == 404, (status, raw)
                # Authenticate two accounts without proxy identity injection.
                def login(username, password):
                    credential = base64.b64encode(f'{username}:{password}'.encode()).decode()
                    status, _, raw = call(endpoint, 'POST', '/api/login',
                                          extra={'HTTP_AUTHORIZATION': 'Basic ' + credential})
                    assert status == 200, (status, raw)
                    return {'HTTP_AUTHORIZATION': 'Bearer ' + json.loads(raw)['token']}

                admin_auth = login('apitest', 'test-password-123')
                other_auth = login('other-user', 'other-password')
                status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=other_auth)
                assert status == 201, (status, raw)
                other_session = json.loads(raw)
                other_workspace = root / 'runtime' / other / 'workspace'
                assert Path(other_session['workdir']).resolve() == other_workspace.resolve(), other_session
                assert other_workspace.resolve() != workspace.resolve()
                (workspace / 'same-name.txt').write_text('admin-only')
                (other_workspace / 'same-name.txt').write_text('other-only')
                other_files = f"/api/sessions/{other_session['id']}/files"
                query = 'root=workspace&path=same-name.txt'
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=admin_auth)
                assert status == 200 and raw == 'admin-only', (status, raw)
                status, _, raw = call(endpoint, 'GET', other_files + '/content', query=query, extra=other_auth)
                assert status == 200 and raw == 'other-only', (status, raw)
                status, _, raw = call(endpoint, 'GET', files + '/content', query=query, extra=other_auth)
                assert status == 404, (status, raw)
                query = urllib.parse.urlencode({'path': str(workspace / 'same-name.txt')})
                status, _, raw = call(endpoint, 'GET', other_files + '/content', query=query, extra=other_auth)
                assert status == 404, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/sessions',
                                      {'workdir': str(workspace)}, extra=other_auth)
                assert status == 403, (status, raw)
                # Current contract: conversations of one account share its root.
                status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=admin_auth)
                assert status == 201, (status, raw)
                assert Path(json.loads(raw)['workdir']).resolve() == workspace.resolve(), raw
                print('PASS: two real logins have distinct workspaces and cannot cross file endpoints')
                print('PASS: file protocol, previews, Unicode, pagination, authentication and traversal isolation')
                print('PASS: pagination, history, update, escaping, limits and multiple default chats')
    finally:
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
