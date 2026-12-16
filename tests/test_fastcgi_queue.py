"""Verify runtime admission, targeted cancellation and replay through real SSE."""
import json
import base64
import os
import queue
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
from loopback_http import LoopbackHTTPServer
import test_fastcgi_api as api
import test_fastcgi_ask_user as harness


def main():
    model = LoopbackHTTPServer(('127.0.0.1', 0), harness.Model)
    model.daemon_threads = True
    threading.Thread(target=model.serve_forever, daemon=True).start()
    releases = []
    streams = []
    process = None
    try:
        with tempfile.TemporaryDirectory(prefix='morph-fcgi-control-') as temp:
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
access = "read_only"
approval = "on_request"
reviewer = "user"
[react]
guardrail_enabled = false
[model.text]
provider = "openai"
model = "configured-model"
api_base = "http://127.0.0.1:{model.server_port}/v1"
api_key_env = "MORPH_CONTROL_TEST_KEY"
retry_count = 0
''')
            if os.environ.get('MORPH_FCGI_TEST_DATABASE_URL'):
                with config.open('a') as database_config:
                    database_config.write('\n[database]\ndriver = "postgresql"\n'
                                          'url_env = "MORPH_FCGI_TEST_DATABASE_URL"\n'
                                          'tls_mode = "disable"\n')
            env = dict(os.environ, MORPH_FCGI_CONFIG=str(config), MORPH_FCGI_RUNTIME_DIR=str(root / "runtime"),
                       MORPH_FCGI_DB=str(root / 'web.db'), MORPH_FCGI_LISTEN='unix:' + str(endpoint),
                       MORPH_FCGI_WORKERS='4', MORPH_FCGI_TRUST_HDR='X-Remote-User',
                       MORPH_FCGI_LOG_FILE=str(root / 'server.log'),
                       MORPH_FCGI_OUTPUT_DIR=str(root / 'output'), MORPH_CONTROL_TEST_KEY='test',
                       HOME=str(root))
            with (root / 'stderr.log').open('w') as log:
                process = subprocess.Popen([str(Path(sys.argv[1]).resolve())], env=env,
                                           stdout=log, stderr=log)
                admin = api.wait_for_install(endpoint, process, root / 'stderr.log')
                user = admin['user_id']
                basic = base64.b64encode(b'apitest:test-password-123').decode()
                status, _, login = api.call(endpoint, 'POST', '/api/login',
                    extra={'HTTP_AUTHORIZATION': 'Basic ' + basic})
                assert status == 200, (status, login)
                bearer = {'HTTP_AUTHORIZATION': 'Bearer ' + json.loads(login)['token']}
                status, _, quota = api.call(endpoint, 'GET', '/api/me/quota', extra=bearer)
                assert status == 200 and json.loads(quota)['credits']['available'] is False

                def call(method, path, payload=None):
                    status, _, raw = api.call(endpoint, method, path, payload, user=user)
                    return status, json.loads(raw) if raw else None
                status, data = call('POST', '/api/sessions',
                                    {'name': 'Control', 'model': 'requested-model'})
                assert status == 201, (status, data)
                session = data['id']
                base = f'/api/sessions/{session}'
                stream = harness.EventStream(endpoint, session, user)
                streams.append(stream)
                stream.wait('snapshot')
                status, accepted = call('POST', base + '/turns', {'prompt': 'first'})
                assert status == 202, (status, accepted)
                turn = accepted['turn_id']
                try:
                    body, release = harness.Model.requests.get(timeout=8)
                except Exception:
                    raise AssertionError((stream.events, (root / 'server.log').read_text()[-10000:],
                                          (root / 'stderr.log').read_text()))
                releases.append(release)
                assert body['model'] == 'requested-model', body['model']
                # Creating and running another chat must work while the first
                # session's model request remains blocked.
                status, other = call('POST', '/api/sessions', {'model': 'default'})
                assert status == 201, (status, other)
                other_base = f"/api/sessions/{other['id']}"
                other_stream = harness.EventStream(endpoint, other['id'], user)
                streams.append(other_stream)
                other_stream.wait('snapshot')
                status, other_turn = call('POST', other_base + '/turns', {'prompt': 'independent chat'})
                assert status == 202, (status, other_turn)
                other_body, other_release = harness.Model.requests.get(timeout=8)
                releases.append(other_release)
                assert other_body['model'] == 'configured-model', other_body['model']
                assert not release.is_set(), 'First chat was released before the second could run'
                other_release.delta = {'content': 'independent chat done'}
                other_release.set()
                other_stream.wait('turn_end', turn=other_turn['turn_id'])
                status, other_history = call('GET', other_base + '/messages')
                assert status == 200, (status, other_history)
                assert any(item['content'] == 'independent chat done' for item in other_history['items'])
                status, first_history = call('GET', base + '/messages')
                assert status == 200, (status, first_history)
                assert all(item['content'] != 'independent chat done' for item in first_history['items'])
                status, other_metadata = call('GET', other_base)
                assert status == 200 and other_metadata['title'].startswith('Question regression'), other_metadata
                first_title = other_metadata['title']
                # Feedback joins the existing runtime input queue while both
                # sessions are active; acceptance is distinct from consumption.
                status, steering = call('POST', other_base + '/turns', {'prompt': 'steering target'})
                assert status == 202, (status, steering)
                _, held_feedback = harness.Model.requests.get(timeout=8)
                releases.append(held_feedback)
                feedback = 'Use the revised requirement from the Web input queue'
                assert call('POST', other_base + '/actions', {'type': 'prompt',
                    'payload': {'turn_id': 'stale-turn', 'text': feedback}})[0] == 409
                assert call('POST', other_base + '/actions', {'type': 'prompt',
                    'payload': {'turn_id': steering['turn_id'], 'text': feedback,
                                'expedite': False}})[0] == 202
                try:
                    unexpected = harness.Model.requests.get(timeout=.2)
                except queue.Empty:
                    pass
                else:
                    releases.append(unexpected[1])
                    raise AssertionError('Ordinary queued feedback interrupted the held model')
                held_feedback.delta = {'content': 'superseded by queued feedback'}
                held_feedback.set()
                revised_body, revised_release = harness.Model.requests.get(timeout=8)
                releases.append(revised_release)
                assert any(message.get('role') == 'user' and feedback in message.get('content', '')
                           for message in revised_body['messages']), revised_body
                assert not release.is_set(), 'Other session was unblocked by feedback'
                revised_release.delta = {'content': 'revised feedback applied'}
                revised_release.set()
                other_stream.wait('turn_end', turn=steering['turn_id'])
                consumed = [data for _, kind, data in other_stream.events
                            if kind == 'runtime_event' and
                            data.get('event', {}).get('name') == 'react.user.steer']
                assert any(data['event']['data']['text'] == feedback for data in consumed), consumed
                status, feedback_history = call('GET', other_base + '/messages')
                assert status == 200 and any(item['content'] == feedback
                                             for item in feedback_history['items'])
                status, titled_metadata = call('GET', other_base)
                assert status == 200 and titled_metadata['title'] == first_title, titled_metadata
                assert call('POST', other_base + '/actions', {'type': 'prompt',
                    'payload': {'turn_id': steering['turn_id'], 'text': 'too late'}})[0] == 409
                for payload in ([], {}, {'prompt': 3}, {'prompt': ''}):
                    assert call('POST', base + '/turns', payload)[0] == 400
                assert call('POST', base + '/turns', {'prompt': 'overlapping'})[0] == 409
                assert call('DELETE', base)[0] == 409
                assert call('PATCH', base, {'name': 'busy'})[0] == 409
                assert call('POST', base + '/actions', {'type': 'cancel', 'payload': {}})[0] == 400
                assert call('POST', base + '/actions',
                            {'type': 'cancel', 'payload': {'turn_id': 'wrong'}})[0] == 409
                started = time.monotonic()
                assert call('POST', base + '/actions',
                            {'type': 'cancel', 'payload': {'turn_id': turn}})[0] == 202
                end_id, ended = stream.wait('turn_end', turn=turn, timeout=3)
                assert time.monotonic() - started < 3
                assert ended['status'] == 'interrupted', ended
                notices = [(event_id, data) for event_id, kind, data in stream.events
                           if kind == 'error' and data.get('turn_id') == turn]
                assert len(notices) == 1, notices
                notice_id, notice = notices[0]
                assert notice_id < end_id, (notice_id, end_id)
                assert notice['status'] == ended['status'], notice
                assert notice['sequence'] == ended['sequence'], (notice, ended)
                assert not release.is_set(), 'Backend released before cancellation was checked'
                release.delta = {'content': 'Late cancelled output'}
                release.set()
                status, accepted = call('POST', base + '/turns', {'prompt': 'second'})
                assert status == 202, (status, accepted)
                replacement = accepted['turn_id']
                _, release = harness.Model.requests.get(timeout=8)
                releases.append(release)
                assert call('POST', base + '/actions',
                            {'type': 'cancel', 'payload': {'turn_id': turn}})[0] == 409
                assert call('POST', base + '/actions',
                            {'type': 'approve', 'payload': {}})[0] == 400
                assert call('POST', base + '/actions',
                            {'type': 'approve', 'payload': {'request_id': 'old-approval'}})[0] in (404, 409)
                release.delta = {'content': 'second done'}
                release.set()
                final_id, final = stream.wait('final', turn=replacement)
                stream.wait('turn_end', turn=replacement)
                assert final['text'] == 'second done', final
                replay = harness.EventStream(endpoint, session, user, last_id=final_id - 1)
                streams.append(replay)
                assert replay.wait('final', turn=replacement)[0] == final_id
                stale = harness.EventStream(endpoint, session, user, last_id=1)
                streams.append(stale)
                stale.wait('resync_required')
                _, snapshot = stale.wait('snapshot')
                assert snapshot['final_text'] == 'second done', snapshot
                assert any(item['content'] == 'second done' for item in snapshot['history']['items'])
                assert call('GET', base + '/messages')[0] == 200
                # Approvals are runtime interactions, never pre-authorized queue entries.
                target = Path(snapshot['workdir']) / 'approved.txt'
                patch = '*** Begin Patch\n*** Add File: approved.txt\n+approved\n*** End Patch\n'
                previous_request = None
                for decision in ('reject', 'approve'):
                    status, admitted = call('POST', base + '/turns', {'prompt': 'review a patch'})
                    assert status == 202, (status, admitted)
                    current = admitted['turn_id']
                    _, release = harness.Model.requests.get(timeout=8)
                    releases.append(release)
                    release.delta = {'tool_calls': [{'index': 0, 'id': 'patch-' + decision,
                        'type': 'function', 'function': {'name': 'apply_patch',
                        'arguments': patch}}]}
                    release.set()
                    _, approval = stream.wait('operation_approval_required', turn=current)
                    assert approval['data']['agent_id'] == '/root', approval
                    assert approval['data']['source_turn_id'] == current, approval
                    request_id = approval['data']['request_id']
                    if previous_request:
                        assert call('POST', base + '/actions', {'type': 'approve',
                            'payload': {'request_id': previous_request}})[0] in (404, 409)
                    assert not target.exists()
                    assert call('POST', base + '/actions', {'type': decision,
                        'payload': {'request_id': request_id}})[0] == 202
                    _, release = harness.Model.requests.get(timeout=8)
                    releases.append(release)
                    assert target.exists() == (decision == 'approve')
                    release.delta = {'content': decision + ' complete'}
                    release.set()
                    stream.wait('turn_end', turn=current)
                    previous_request = request_id
                assert target.read_text() == 'approved\n'
                # Read Only can inspect account tags but cannot edit them.
                status, admitted = call('POST', base + '/turns', {'prompt': 'Tag approved.txt'})
                assert status == 202, (status, admitted)
                current = admitted['turn_id']
                _, release = harness.Model.requests.get(timeout=8)
                releases.append(release)
                for operation in ('list', 'add'):
                    args = dict(operation=operation)
                    if operation == 'add':
                        args.update(name='Review', files=[dict(root='workspace', path=target.name)])
                    release.delta = {'tool_calls': [{'index': 0, 'id': 'tag-' + operation,
                        'type': 'function', 'function': {'name': 'file_tags',
                        'arguments': json.dumps(args)}}]}
                    release.set()
                    body, release = harness.Model.requests.get(timeout=8)
                    releases.append(release)
                    result = next(item['content'] for item in body['messages']
                                  if item.get('tool_call_id') == 'tag-' + operation)
                    if operation == 'list':
                        assert json.loads(result)['data']['tags'] == []
                    else:
                        assert 'not permitted' in result, result
                    assert call('GET', base + '/files/tags')[1]['tags'] == []
                release.delta = {'content': 'Tag request finished'}
                release.set()
                stream.wait('turn_end', turn=current)
                # Restart loses ephemeral replay, while history and ownership survive.
                for opened in streams:
                    opened.close()
                streams.clear()
                process.terminate()
                process.wait(timeout=8)
                assert process.returncode == 0, (root / 'stderr.log').read_text()
                endpoint.unlink(missing_ok=True)
                process = subprocess.Popen([str(Path(sys.argv[1]).resolve())], env=env,
                                           stdout=log, stderr=log)
                deadline = time.monotonic() + 8
                while time.monotonic() < deadline:
                    if endpoint.exists():
                        try:
                            if call('GET', '/api/health')[0] == 200:
                                break
                        except OSError:
                            pass
                    assert process.poll() is None
                    time.sleep(.03)
                else:
                    raise AssertionError('Restart did not become healthy')
                recovered = harness.EventStream(endpoint, session, user, last_id=final_id)
                streams.append(recovered)
                recovered.wait('resync_required')
                _, snapshot = recovered.wait('snapshot')
                assert any(item['content'] == 'approve complete' for item in snapshot['history']['items'])
                status, reloaded_sessions = call('GET', '/api/sessions')
                assert status == 200, reloaded_sessions
                restored_metadata = next(item for item in reloaded_sessions['items'] if item['id'] == other['id'])
                assert restored_metadata['title'] == first_title, restored_metadata
                status, other_history = call('GET', other_base + '/messages')
                assert status == 200, (status, other_history)
                assert any(item['content'] == 'independent chat done' for item in other_history['items'])
                assert call('DELETE', other_base)[0] == 204
                assert api.call(endpoint, 'GET', '/api/me/quota', extra=bearer)[0] == 200
                assert api.call(endpoint, 'POST', '/api/logout', extra=bearer)[0] == 204
                assert api.call(endpoint, 'GET', '/api/me/quota', extra=bearer)[0] == 401
                assert call('DELETE', base)[0] == 204
                print('PASS: model, validation, busy admission, cancellation while held, stale isolation, replay and snapshots')
    finally:
        for stream in streams:
            stream.close()
        for release in releases:
            if not release.is_set():
                release.delta = {'content': 'Done'}
                release.set()
        if process:
            process.terminate()
            try:
                process.wait(timeout=8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                raise AssertionError('FastCGI did not shut down cleanly')
        model.shutdown()

if __name__ == '__main__':
    main()
