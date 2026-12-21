"""Exercise real FastCGI SSE sockets, including optional high-fan-out runs."""
import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import threading
import time

from loopback_http import LoopbackHTTPServer
import test_fastcgi_api as api
from test_fastcgi_ask_user import Model, event_socket, read_exact, request


def record(client):
    version, kind, rid, size, padding, _ = struct.unpack('!BBHHBB', read_exact(client, 8))
    assert (version, kind, rid) == (1, 6, 1), (version, kind, rid)
    return read_exact(client, size + padding)[:size]


def events(client):
    data = b''
    while True:
        while b'\n\n' not in data:
            data += record(client)
        block, data = data.split(b'\n\n', 1)
        if block.startswith(b': hb '):
            yield 'heartbeat', 0, {}
            continue
        fields = dict(line.split(b': ', 1) for line in block.splitlines() if b': ' in line)
        yield fields[b'event'].decode(), int(fields[b'id']), json.loads(fields[b'data'])


def wait_for(reader, name):
    deadline = time.monotonic() + 25
    for kind, event_id, data in reader:
        assert time.monotonic() < deadline, name
        assert kind != 'error', data
        if kind == name:
            return event_id, data
        assert kind != 'turn_end', (name, data)
    raise AssertionError(name)


def exercise(endpoint, user, count, stack):
    session = request(endpoint, '/api/sessions', {'name': 'Broadcast'}, user)['id']
    other = request(endpoint, '/api/sessions', {'name': 'Isolated'}, user)['id']

    def subscribe(target=session, cursor=0):
        client = stack.enter_context(event_socket(endpoint, target, user, cursor))
        return client, events(client)

    def ready(reader):
        assert next(reader)[0] == 'ready'
        _, snapshot = wait_for(reader, 'snapshot')
        assert snapshot['canvas_has_content'] is False

    isolated, isolated_reader = subscribe(other)
    ready(isolated_reader)
    peers = []
    start = time.monotonic()
    for offset in range(0, count, 32):
        # Submit a burst before reading any responses. All previous sockets stay open.
        batch = [subscribe() for _ in range(min(32, count - offset))]
        for _, reader in batch:
            ready(reader)
        peers.extend(batch)
    print(f'{count} initial snapshots in {time.monotonic() - start:.3f}s', flush=True)
    route = f'/api/sessions/{session}/events'
    status, _, raw = api.call(endpoint, 'GET', route, user=user)
    assert status == 503 and json.loads(raw)['retryable'], (status, raw)
    for _, reader in peers:
        assert next(reader)[0] == 'heartbeat'
    assert next(isolated_reader)[0] == 'heartbeat'

    started = time.monotonic()
    turns = f'/api/sessions/{session}/turns'
    request(endpoint, turns, {'prompt': 'Broadcast test'}, user)
    first = [wait_for(reader, 'turn_start')[0] for _, reader in peers]
    assert len(set(first)) == 1
    print(f'{count} turn_start deliveries in {time.monotonic() - started:.3f}s', flush=True)
    _, release = Model.requests.get(timeout=8)
    release.delta = {'content': 'Broadcast complete.'}
    release.set()
    ends = []
    for _, reader in peers:
        assert wait_for(reader, 'final')[1]['text'] == 'Broadcast complete.'
        ends.append(wait_for(reader, 'turn_end')[0])
    assert len(set(ends)) == 1 and ends[0] > first[0]
    print(f'{count} completed in {time.monotonic() - started:.3f}s', flush=True)
    isolated.settimeout(.15)
    try:
        assert next(isolated_reader)[0] == 'heartbeat'
    except socket.timeout:
        pass

    for client, _ in peers:
        client.close()
    # Wait for a real subscription to be admitted again, not just a free worker.
    start = time.monotonic()
    while True:
        client, reader = subscribe(cursor=first[0])
        head = record(client)
        if b'Status: 200' in head:
            assert b'event: ready' in head
            break
        client.close()
        assert b'Status: 503' in head and time.monotonic() - start < 2, head
        time.sleep(.01)
    assert time.monotonic() - start < 2
    assert wait_for(reader, 'turn_end')[0] == ends[0]

    board = dict(format='morph.canvas', version=1, items=[
        dict(id='note', kind='note', text='Saved', x=0, y=0, width=280, height=220)])
    canvas = f'/api/canvas/{session}'
    status, _, raw = api.call(endpoint, 'PUT', canvas, board, user=user,
                              extra={'HTTP_IF_MATCH': '0'})
    assert status == 200, raw
    revision = json.loads(raw)['revision']
    saved_id, saved = wait_for(reader, 'canvas.updated')
    assert saved['canvas_has_content'] is True and saved['revision'] == revision
    current, current_reader = subscribe()
    assert wait_for(current_reader, 'snapshot')[1]['canvas_has_content'] is True
    current.close()
    clear = dict(document=dict(board, items=[]), operation=dict(id='clear', delta={}))
    status, _, raw = api.call(endpoint, 'PUT', canvas, clear, user=user,
                              extra={'HTTP_IF_MATCH': revision})
    assert status == 200, raw
    cleared_id, cleared = wait_for(reader, 'canvas.updated')
    assert cleared['canvas_has_content'] is False and cleared['seq'] == 1
    replay, replay_reader = subscribe(cursor=saved_id)
    assert wait_for(replay_reader, 'canvas.updated') == (cleared_id, cleared)
    replay.close()

    # Fill a socket's send buffer, force multi-record snapshots and verify an
    # independent reader can make progress without waiting for the write timeout.
    request(endpoint, turns, {'prompt': 'Large response'}, user)
    _, release = Model.requests.get(timeout=8)
    text = 'sample ' * 80000 + 'end-of-record'
    release.delta = {'content': text}
    release.set()
    wait_for(reader, 'turn_end')
    stalled, stalled_reader = subscribe()
    stalled.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    assert next(stalled_reader)[0] == 'ready'
    time.sleep(.1)
    start = time.monotonic()
    _, fresh = subscribe()
    assert next(fresh)[0] == 'ready'
    _, snapshot = wait_for(fresh, 'snapshot')
    assert snapshot['canvas_has_content'] is False
    assert time.monotonic() - start < 3
    assert any(item['content'] == text for item in snapshot['history']['items'])
    # Some platforms report a hangup only after buffered bytes are drained.
    # Hold all reads past the write deadline, then require EOF mid-snapshot.
    time.sleep(5.5)
    stalled.settimeout(2)
    received = 0
    while True:
        chunk = stalled.recv(65536)
        if not chunk:
            break
        received += len(chunk)
        assert received < len(text), received
    print(f'Stalled socket closed after {received} bytes', flush=True)

    # Terminate with idle sockets and an outstanding write still owned by libuv.
    _, closing = subscribe()
    assert next(closing)[0] == 'ready'
    time.sleep(.1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('binary', type=Path)
    parser.add_argument('--connections', type=int, default=16)
    parser.add_argument('--workers', type=int, default=1)
    args = parser.parse_args()
    assert 4 <= args.connections and 1 <= args.workers <= min(args.connections, 256)
    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix='morph-sse-')))
        model = stack.enter_context(LoopbackHTTPServer(('127.0.0.1', 0), Model))
        threading.Thread(target=model.serve_forever, daemon=True).start()
        stack.callback(model.shutdown)
        config = root / 'config.toml'
        config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[features]
hooks = false
[model.text]
provider = "openai"
model = "stream-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_STREAM_TEST_KEY"
retry_count = 0
''')
        endpoint = root / 'server.sock'
        env = dict(os.environ, HOME=str(root), MORPH_FCGI_CONFIG=str(config),
                   MORPH_FCGI_DB=str(root / 'test.db'), MORPH_FCGI_OUTPUT_DIR=str(root / 'output'),
                   MORPH_FCGI_LISTEN='unix:' + str(endpoint), MORPH_FCGI_WORKERS='8',
                   MORPH_FCGI_RUNTIME_DIR=str(root / 'runtime'), MORPH_FCGI_TRUST_HDR='X-Remote-User',
                   MORPH_FCGI_STREAM_THREADS=str(args.workers), MORPH_STREAM_TEST_KEY='test',
                   MORPH_FCGI_STREAM_QUEUE=str(args.connections + 1 - args.workers),
                   MORPH_FCGI_LOG_FILE=str(root / 'server.log'))
        stderr = root / 'stderr.log'
        log = stack.enter_context(stderr.open('w'))
        process = subprocess.Popen([str(args.binary.resolve())], env=env, stdout=log, stderr=log)
        try:
            user = api.wait_for_install(endpoint, process, stderr)['user_id']
            exercise(endpoint, user, args.connections, stack)
            process.terminate()
            assert process.wait(timeout=8) == 0, stderr.read_text()
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
        print('PASS: SSE fan-out, isolation, replay, backpressure and clean shutdown')


if __name__ == '__main__':
    main()
