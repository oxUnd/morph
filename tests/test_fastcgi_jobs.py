"""Inspect real background jobs through authenticated, session-bound Web APIs."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import threading
import time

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
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-jobs-') as temp:
            root = Path(temp)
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
[model.text]
provider = "openai"
model = "jobs-test"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_JOBS_TEST_KEY"
retry_count = 0
''')
            env = dict(os.environ, HOME=str(root), MORPH_FCGI_CONFIG=str(config),
                       MORPH_FCGI_DB=str(root / 'web.db'),
                       MORPH_FCGI_RUNTIME_DIR=str(root / 'runtime'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'),
                       MORPH_FCGI_LISTEN='unix:' + str(endpoint),
                       MORPH_FCGI_WORKERS='2', MORPH_FCGI_TRUST_HDR='X-Remote-User',
                       MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_JOBS_TEST_KEY='local-test')
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=log)
                admin = wait_for_install(endpoint, process, root / 'stderr.log')
                user = admin['user_id']
                session = harness.request(endpoint, '/api/sessions', {'name': 'Jobs'}, user)['id']
                sibling = harness.request(endpoint, '/api/sessions', {'name': 'Other'}, user)['id']
                route = f'/api/sessions/{session}/jobs'
                status, _, raw = call(endpoint, 'GET', route, user=user)
                assert status == 200 and json.loads(raw) == [], (status, raw)
                for path in [route, route + '/proc_missing']:
                    status, _, raw = call(endpoint, 'GET', path)
                    assert status == 401, (status, raw)
                status, _, raw = call(endpoint, 'GET', route + '/proc_missing', user=user)
                assert status == 404, (status, raw)
                stream = harness.EventStream(endpoint, session, user)
                turn = harness.request(endpoint, f'/api/sessions/{session}/turns',
                                       {'prompt': 'Start this background service and report its result later.'}, user)['turn_id']
                _, release = harness.Model.requests.get(timeout=8)
                releases.append(release)
                script = "import sys,time\nprint('job-start',flush=True)\ntime.sleep(2)\nprint('job-end',flush=True)\nprint('diagnostic',file=sys.stderr,flush=True)\nsys.exit(3)"
                command = shlex.quote(sys.executable) + ' -c ' + shlex.quote(script)
                release.delta = {'tool_calls': [{'index': 0, 'id': 'background-fixture',
                    'type': 'function', 'function': {'name': 'exec', 'arguments': json.dumps({
                        'command': command, 'description': 'Verify Web job inspection',
                        'background': True, 'service': True})}}]}
                release.set()
                body, release = harness.Model.requests.get(timeout=8)
                releases.append(release)
                results = [json.loads(message['content']) for message in body['messages']
                           if message.get('role') == 'tool']
                result = next(value['data'] for value in results if value.get('ok') and value.get('data', {}).get('session_id'))
                process_id = result['session_id']
                detail_route = route + '/' + process_id
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    status, _, raw = call(endpoint, 'GET', detail_route, user=user)
                    detail = json.loads(raw)
                    assert status == 200, (status, raw)
                    if 'job-start' in detail.get('stdout', ''):
                        break
                    time.sleep(.03)
                else:
                    raise AssertionError('No process output captured')
                assert detail['status'] == 'running', detail
                status, _, raw = call(endpoint, 'GET', detail_route, user=user)
                assert status == 200 and 'job-start' in json.loads(raw)['stdout'], (status, raw)
                status, _, raw = call(endpoint, 'GET', route, user=user)
                jobs = json.loads(raw)
                assert status == 200 and len(jobs) == 1 and jobs[0]['session_id'] == process_id, (status, raw)
                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{sibling}/jobs', user=user)
                assert status == 200 and json.loads(raw) == [], (status, raw)
                status, _, raw = call(endpoint, 'GET', f'/api/sessions/{sibling}/jobs/{process_id}', user=user)
                assert status == 404, (status, raw)
                status, _, raw = call(endpoint, 'POST', '/api/admin/invitations', {'max_uses': 1}, user=user)
                assert status == 201, (status, raw)
                invitation = json.loads(raw)['items'][0]['code']
                other = harness.request(endpoint, '/api/signup', {'username': 'other-user',
                    'password': 'other-password', 'invitation_code': invitation})['user_id']
                for path in [route, detail_route]:
                    status, _, raw = call(endpoint, 'GET', path, user=other)
                    assert status == 404, (status, raw)
                release.delta = {'content': 'The background service was started.'}
                release.set()
                stream.wait('turn_end', turn=turn)
                deadline = time.monotonic() + 6
                while time.monotonic() < deadline:
                    status, _, raw = call(endpoint, 'GET', detail_route, user=user)
                    detail = json.loads(raw)
                    assert status == 200, (status, raw)
                    if detail['status'] == 'exited':
                        break
                    time.sleep(.05)
                else:
                    raise AssertionError('Background job did not finish')
                assert detail['exit_code'] == 3, detail
                assert 'job-end' in detail['stdout'] and 'diagnostic' in detail['stderr'], detail
                assert detail['description'] == 'Verify Web job inspection', detail
                status, _, raw = call(endpoint, 'GET', route, user=user)
                assert status == 200 and json.loads(raw)[0]['status'] == 'exited', (status, raw)
                assert harness.Model.requests.empty(), 'Inspection must not create model requests'
                print('PASS: running/finished jobs, retained stdout/stderr, no model calls, authentication and session/user isolation')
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
