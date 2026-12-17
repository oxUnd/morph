"""Web naming must use runtime's isolated model title job and core session name."""
import json
import queue
import time
import test_fastcgi_ask_user as harness


def verify_session_titles(call, endpoint, user, auth):
    def request(method, path, payload=None):
        status, _, raw = call(endpoint, method, path, payload, extra=auth)
        assert status in (200, 201, 202, 204), (status, raw)
        return json.loads(raw) if raw else None

    def metadata(base, expected):
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            result = request('GET', base)
            if result['title'] == expected:
                return result
            time.sleep(.02)
        raise AssertionError(result)

    while not harness.Model.title_requests.empty():
        harness.Model.title_requests.get_nowait()
    harness.Model.gate_titles = True
    releases = []
    streams = []
    sessions = []
    try:
        session = request('POST', '/api/sessions', {})['id']
        sessions.append(session)
        base = f'/api/sessions/{session}'
        stream = harness.EventStream(endpoint, session, user)
        streams.append(stream)
        intent = '把小兔子漫画背景改成浅蓝色'
        prompt = 'Canvas references (reference inputs only):\n' + 'internal-node-id ' * 80 + '\n\n' + intent
        status, _, raw = call(endpoint, 'POST', base + '/turns',
                              {'prompt': prompt, 'title_input': {}}, extra=auth)
        assert status == 400, (status, raw)
        status, _, raw = call(endpoint, 'POST', base + '/turns',
                              {'prompt': prompt, 'canvas_create': 'yes'}, extra=auth)
        assert status == 400, (status, raw)
        accepted = request('POST', base + '/turns', {
            'prompt': prompt, 'title_input': intent, 'canvas_create': True})
        body, foreground = harness.Model.requests.get(timeout=8)
        releases.append(foreground)
        title_body, title = harness.Model.title_requests.get(timeout=8)
        releases.append(title)
        assert title_body['model'] == body['model'], (title_body, body)
        assert title_body['messages'][-1]['content'] == intent, title_body
        assert not title_body.get('tools'), title_body
        assert any(prompt in str(message.get('content', '')) for message in body['messages']), body
        brief, _, submitted = body['messages'][-1]['content'].partition('\n\nCreative brief:\n')
        assert submitted == prompt, submitted
        assert 'spawn_agent' in brief and 'canvas_run_id' in brief and 'canvas_node_id' in brief, brief
        assert brief.index('canvas_inspect') < brief.index('canvas_create') < brief.index('add_generation')
        assert brief.index('add_generation') < brief.index('canvas_run') < brief.index('spawn_agent')
        assert 'view=models' in brief and 'Never search memory' in brief, brief
        assert 'Otherwise omit size, ratio, duration' in brief, brief
        assert 'canvas_run' in brief and 'starts automatically' in brief and 'one separate card for EACH' in brief, brief
        planning, execution = brief.split('canvas_create', 1)
        assert planning.index('output types and quantities') < planning.index('which inputs')
        assert 'brief, conversation and current canvas' in planning, planning
        assert 'avoid unnecessary deliverables' in planning, planning
        assert 'shared theme alone does not imply a dependency' in planning, planning
        assert all(term not in planning.lower() for term in ('key visual', 'image', 'video')), planning
        assert '@visual' not in execution and '@film' not in execution, execution
        assert execution.index('add_generation') < execution.index('use connect') < execution.index('canvas_run')
        assert 'source to the input and target to the card that uses it' in execution, execution
        assert 'before spawning its dependent worker' in brief and 'reference_images' in brief
        assert 'Run independent tasks in parallel' in brief
        foreground.delta = {'content': 'Edit complete.'}
        foreground.set()
        stream.wait('turn_end', turn=accepted['turn_id'])
        assert not title.is_set(), 'The foreground turn waited for naming'
        assert request('GET', base)['title'] == '', 'Web still truncated the prompt'
        title.delta = {'content': '{"title":"调整漫画背景颜色"}'}
        title.set()
        result = metadata(base, '调整漫画背景颜色')
        assert result['name'] == result['title'], result
        history = request('GET', base + '/messages')['items']
        assert any(item['content'] == prompt for item in history), history
        assert all('"title"' not in item['content'] for item in history), history
        listed = request('GET', '/api/sessions')['items']
        assert next(item for item in listed if item['id'] == session)['title'] == result['title']
        for _ in range(2):
            accepted = request('POST', base + '/turns', {'prompt': 'A later task'})
            later, foreground = harness.Model.requests.get(timeout=8)
            assert 'Canvas Create in the current conversation' not in later['messages'][-1]['content']
            releases.append(foreground)
            foreground.delta = {'content': 'Done.'}
            foreground.set()
            stream.wait('turn_end', turn=accepted['turn_id'])
            assert harness.Model.title_requests.empty(), 'A named session was renamed again'
            request('PATCH', base, {'name': 'My chosen name'})
        assert request('GET', base)['title'] == 'My chosen name'
        session = request('POST', '/api/sessions', {})['id']
        sessions.append(session)
        base = f'/api/sessions/{session}'
        stream = harness.EventStream(endpoint, session, user)
        streams.append(stream)
        accepted = request('POST', base + '/turns', {'prompt': 'Late naming task'})
        _, foreground = harness.Model.requests.get(timeout=8)
        _, title = harness.Model.title_requests.get(timeout=8)
        releases.extend([foreground, title])
        foreground.delta = {'content': 'Done.'}
        foreground.set()
        stream.wait('turn_end', turn=accepted['turn_id'])
        request('PATCH', base, {'name': 'Manual rename wins'})
        title.delta = {'content': '{"title":"A late model title"}'}
        title.set()
        assert request('GET', base)['title'] == 'Manual rename wins'
        print('PASS: Web reuses runtime naming, isolates intent/history, remains responsive, and preserves manual names')
    finally:
        harness.Model.gate_titles = False
        for release in releases:
            release.set()
        for stream in streams:
            stream.close()
        for session in sessions:
            request('DELETE', f'/api/sessions/{session}')
