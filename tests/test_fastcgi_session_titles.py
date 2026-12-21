"""Web naming must use runtime's isolated model title job and core session name."""
import json
import queue
import time
from urllib.parse import urlencode
import test_fastcgi_ask_user as harness


def verify_session_titles(call, endpoint, user, auth, other_auth):
    def search(q, limit=50, offset=0, owner=auth):
        query = urlencode(dict(q=q, limit=limit, offset=offset))
        status, _, raw = call(endpoint, 'GET', '/api/sessions', query=query, extra=owner)
        assert status == 200, (status, raw)
        page = json.loads(raw)
        assert page['limit'] == limit and page['offset'] == offset, page
        return page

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
        assert not search('session_')['items']
        title.delta = {'content': '{"title":"调整漫画背景颜色"}'}
        title.set()
        result = metadata(base, '调整漫画背景颜色')
        assert result['name'] == result['title'], result
        history = request('GET', base + '/messages')['items']
        assert any(item['content'] == prompt for item in history), history
        assert all('"title"' not in item['content'] for item in history), history
        listed = request('GET', '/api/sessions')['items']
        assert next(item for item in listed if item['id'] == session)['title'] == result['title']
        matches = search('  漫画背景  ')['items']
        assert len(matches) == 1 and matches[0]['id'] == session, matches
        assert matches[0]['name'] == matches[0]['title'] == result['title'], matches
        assert 'runtime' not in matches[0] and 'session_id' not in matches[0], matches
        assert not search('小兔子')['items'], 'Message content leaked into title search'
        assert not search('漫画背景', owner=other_auth)['items']
        assert search('  ')['items'] == search('')['items'] == listed
        for query in ('q=%FF', 'q=hi%00there', 'q=one&q=two', 'q=%zz'):
            status, _, raw = call(endpoint, 'GET', '/api/sessions', query=query, extra=auth)
            assert status == 400, (query, status, raw)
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
        assert not search('漫画背景')['items']
        assert search('CHOSEN n')['items'][0]['id'] == session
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
        for name in ('Chosen 100%_! + test', 'Chosen 100abc! + test', 'Unrelated'):
            sessions.append(request('POST', '/api/sessions', {'name': name})['id'])
        assert search('', limit=1)['items'][0]['id'] == sessions[-1]
        for query in ('%', '_', '100%_! +'):
            assert [row['id'] for row in search(query)['items']] == [sessions[-3]]
        first = search('chosen', limit=2)
        last = search('chosen', limit=2, offset=2)
        assert first['has_more'] and not last['has_more'], (first, last)
        assert [row['id'] for row in first['items']] == [sessions[-2], sessions[-3]]
        assert [row['id'] for row in last['items']] == [sessions[0]]
        assert not search('chosen', limit=2, offset=3)['items']
        # Cross both the ordinary sidebar page and a runtime lookup batch.
        for index in range(131):
            name = f'Search batch {index:03d}'
            sessions.append(request('POST', '/api/sessions', {'name': name})['id'])
        assert sessions[-131] not in {row['id'] for row in search('', limit=100)['items']}
        assert search('Search batch 000')['items'][0]['id'] == sessions[-131]
        tail = search('search batch', limit=50, offset=100)
        assert not tail['has_more'] and len(tail['items']) == 31, tail
        assert [row['id'] for row in tail['items']] == sessions[-101:-132:-1]
        assert search('search batch', limit=128)['has_more']
        print('PASS: Owned session name search, literal matching, renaming and pagination')
        print('PASS: Web reuses runtime naming, isolates intent/history, remains responsive, and preserves manual names')
    finally:
        harness.Model.gate_titles = False
        for release in releases:
            release.set()
        for stream in streams:
            stream.close()
        for session in sessions:
            request('DELETE', f'/api/sessions/{session}')
