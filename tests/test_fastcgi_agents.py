"""Exercise Web agent roster, independent event snapshots and SSE attribution."""
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

from loopback_http import LoopbackHTTPServer
import test_fastcgi_ask_user as harness
from test_fastcgi_api import call, wait_for_install


def main():
    binary = Path(sys.argv[1]).resolve()
    model = LoopbackHTTPServer(('127.0.0.1', 0), harness.Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    process = None
    stream = None
    releases = []
    try:
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-agents-') as temporary:
            root = Path(temporary)
            endpoint = root / 'server.sock'
            config = root / 'config.toml'
            config.write_text(f'''[general]
output_dir = "{root}/output"
[memory]
enabled = false
[features]
hooks = false
[permissions]
access = "full"
approval = "never"
reviewer = "user"
[react]
guardrail_enabled = false
[agents]
enabled = true
multi_agent_mode = "explicit"
max_total_tokens = 0
[model.text]
provider = "openai"
model = "agents-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_AGENTS_TEST_KEY"
retry_count = 0
''')
            env = dict(os.environ, HOME=str(root), MORPH_FCGI_CONFIG=str(config),
                       MORPH_FCGI_DB=str(root / 'web.db'),
                       MORPH_FCGI_RUNTIME_DIR=str(root / 'runtime'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'),
                       MORPH_FCGI_LISTEN='unix:' + str(endpoint),
                       MORPH_FCGI_WORKERS='2', MORPH_FCGI_TRUST_HDR='X-Remote-User',
                       MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_AGENTS_TEST_KEY='local-test')
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=log)
                user = wait_for_install(endpoint, process, root / 'stderr.log')['user_id']
                session = harness.request(endpoint, '/api/sessions', {'name': 'Agents'}, user)['id']
                sibling = harness.request(endpoint, '/api/sessions', {'name': 'Other'}, user)['id']
                route = f'/api/sessions/{session}/agents'
                status, _, raw = call(endpoint, 'GET', route, user=user)
                assert status == 200 and json.loads(raw)['agents'] == [], (status, raw)
                for path in [route, route + '/events']:
                    status, _, raw = call(endpoint, 'GET', path)
                    assert status == 401, (status, raw)
                for query in ['', 'agent_id=', 'agent_id=%00', 'agent_id=%FF',
                              'agent_id=%2Froot%2Freader&agent_id=%2Froot%2Fother',
                              'agent_id=' + 'a' * 256]:
                    status, _, raw = call(endpoint, 'GET', route + '/events', user=user, query=query)
                    assert status == 400, (query, status, raw)
                query = urllib.parse.urlencode({'agent_id': '/root/reader'})
                status, _, raw = call(endpoint, 'GET', route + '/events', user=user, query=query)
                assert status == 404, (status, raw)
                stream = harness.EventStream(endpoint, session, user)
                turn = harness.request(endpoint, f'/api/sessions/{session}/turns',
                    {'prompt': 'Delegate an independent check to the reader agent.'}, user)['turn_id']
                _, release = harness.Model.requests.get(timeout=8)
                releases.append(release)
                release.delta = {'tool_calls': [{'index': 0, 'id': 'spawn-reader', 'type': 'function',
                    'function': {'name': 'spawn_agent', 'arguments': json.dumps({
                        'task_name': 'reader', 'message': 'Inspect the assigned fixture independently.',
                        'fork_turns': 'none'})}}]}
                release.set()
                parent = child = None
                for _ in range(2):
                    body, release = harness.Model.requests.get(timeout=8)
                    releases.append(release)
                    if 'You are `/root/reader`' in json.dumps(body):
                        child = release
                    else:
                        parent = release
                assert parent is not None and child is not None
                fixture = root / 'runtime' / user / 'workspace' / 'child-fixture.txt'
                fixture.write_text('CHILD_ONLY_FIXTURE')
                status, _, raw = call(endpoint, 'GET', route, user=user)
                agents = json.loads(raw)['agents']
                assert status == 200 and len(agents) == 1 and agents[0]['agent_id'] == '/root/reader', (status, raw)
                assert agents[0]['status'] == 'running', agents
                child.delta = {'tool_calls': [{'index': 0, 'id': 'child-info', 'type': 'function',
                    'function': {'name': 'file_info', 'arguments': json.dumps({'file_path': str(fixture)})}}]}
                child.set()
                body, child = harness.Model.requests.get(timeout=8)
                releases.append(child)
                assert any(message.get('role') == 'tool' for message in body['messages']), body
                status, _, raw = call(endpoint, 'GET', route + '/events', user=user, query=query)
                saved = json.loads(raw)
                records = [json.loads(value) for value in saved['events']]
                assert status == 200 and saved['sequence'] > 0, (status, raw)
                assert any(event['name'] == 'tool.result' for event in records), records
                assert all(event['data']['agent_id'] == '/root/reader' for event in records), records
                assert all(event['data']['agent_event_sequence'] <= saved['sequence'] for event in records), records
                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{sibling}/agents', user=user)
                assert status == 200 and json.loads(raw)['agents'] == [], (status, raw)
                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{sibling}/agents/events', user=user, query=query)
                assert status == 404, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/admin/invitations', {'max_uses': 1}, user=user)
                invitation = json.loads(raw)['items'][0]['code']
                other = harness.request(endpoint, '/api/signup', {'username': 'other-user',
                    'password': 'other-password', 'invitation_code': invitation})['user_id']
                for path in [route, route + '/events']:
                    status, _, raw = call(endpoint, 'GET', path, user=other, query=query)
                    assert status == 404, (status, raw)
                child.delta = {'reasoning_content': 'Child reasoning only.', 'content': 'Child report only.'}
                child.set()
                deadline = time.monotonic() + 6
                while time.monotonic() < deadline:
                    status, _, raw = call(endpoint, 'GET', route, user=user)
                    agents = json.loads(raw)['agents']
                    if agents[0]['status'] == 'completed':
                        break
                    time.sleep(.03)
                else:
                    raise AssertionError('Child did not complete')
                assert 'Child report only.' in agents[0]['result'], agents
                parent.delta = {'content': 'Parent report only.'}
                parent.set()
                deadline = time.monotonic() + 8
                while not any(kind == 'turn_end' and data.get('turn_id') == turn
                              for _, kind, data in stream.events):
                    assert time.monotonic() < deadline, 'Parent did not finish after collecting child mail'
                    try:
                        _, release = harness.Model.requests.get(timeout=.1)
                    except queue.Empty:
                        continue
                    releases.append(release)
                    release.delta = {'content': 'Parent report only.'}
                    release.set()
                stream.wait('turn_end', turn=turn)
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline:
                    child_events = [(kind, data) for _, kind, data in stream.events
                                    if data.get('event', {}).get('data', {}).get('agent_id') == '/root/reader']
                    if any(data['event']['name'] == 'react.final' for _, data in child_events):
                        break
                    time.sleep(.02)
                assert any(data['event']['name'] == 'tool.call' for _, data in child_events), child_events
                assert all(kind == 'runtime_event' and data['agent_id'] == '/root/reader' for kind, data in child_events), child_events
                finals = [data.get('text') for _, kind, data in stream.events if kind == 'final']
                assert finals == ['Parent report only.'], finals
                status, _, raw = call(endpoint, 'GET', route + '/events', user=user, query=query)
                assert status == 200 and 'Child report only.' in raw, (status, raw)
                assert harness.Model.requests.empty(), 'Viewing agents must not start model calls'
                print('PASS: agent roster/events/frontier, parent-child SSE isolation, validation, user/session isolation and no execution from inspection')
    finally:
        for release in releases:
            if not release.is_set():
                release.delta = {'content': 'Done'}
                release.set()
        if stream is not None:
            stream.close()
        if process is not None:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        model.shutdown()
        model.server_close()


if __name__ == '__main__':
    main()
