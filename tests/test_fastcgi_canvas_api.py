"""Canvas revisions, collaboration and file confinement against real FastCGI."""
from concurrent.futures import ThreadPoolExecutor
import copy
import json
import test_fastcgi_ask_user as harness


def verify_canvas_tools(call, endpoint, user, auth):
    """Use actual runtime/model tool dispatch, with different Web and core IDs."""
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    stream = harness.EventStream(endpoint, session, user)

    def respond(release, name, arguments, invocation):
        release.delta = {'tool_calls': [{'index': 0, 'id': invocation,
            'type': 'function', 'function': {'name': name, 'arguments': json.dumps(arguments)}}]}
        release.set()

    def result(body, invocation):
        message = next(item for item in body['messages']
                       if item.get('role') == 'tool' and item.get('tool_call_id') == invocation)
        payload = json.loads(message['content'])
        assert payload.get('ok') is True, payload
        return payload['data']

    try:
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                              {'prompt': 'Read and update this Web canvas.'}, extra=auth)
        assert status == 202, (status, raw)
        turn = json.loads(raw)['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        names = {tool['function']['name'] for tool in body['tools']}
        assert {'canvas_read', 'canvas_update'} <= names, names
        respond(release, 'canvas_read', {}, 'canvas_read_initial')
        body, release = harness.Model.requests.get(timeout=8)
        initial = result(body, 'canvas_read_initial')
        assert initial['nodes'][0]['revision'] == '0', initial
        document = initial['nodes'][0]['meta']
        document['items'].append({'id': 'agent-brief', 'kind': 'note',
            'text': 'Created through runtime canvas tools', 'x': 0, 'y': 0,
            'width': 280, 'height': 220})
        respond(release, 'canvas_update', {'revision': '0', 'document': document}, 'canvas_save')
        body, release = harness.Model.requests.get(timeout=8)
        result(body, 'canvas_save')
        respond(release, 'canvas_read', {}, 'canvas_read_saved')
        body, release = harness.Model.requests.get(timeout=8)
        saved = result(body, 'canvas_read_saved')
        assert saved['nodes'][0]['meta'] == document, saved
        assert len(saved['nodes'][0]['revision']) == 64, saved
        release.delta = {'content': 'Canvas updated successfully.'}
        release.set()
        stream.wait('turn_end', turn=turn)
        status, _, raw = call(endpoint, 'GET', f'/api/canvas/{session}', extra=auth)
        assert status == 200 and json.loads(raw)['nodes'][0]['meta'] == document, (status, raw)
        print('PASS: FastCGI runtime canvas tools resolve authenticated Web session mappings')
    finally:
        stream.close()
    status, _, _ = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
    assert status == 204, status


def verify_canvas_workspace(call, endpoint, workspace, owner_auth, member_auth):
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=owner_auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    board = {'format': 'morph.canvas', 'version': 1, 'items': [
        {'id': 'brief', 'kind': 'note', 'text': 'Canvas brief',
         'x': 0, 'y': 0, 'width': 280, 'height': 220},
        {'id': 'asset', 'kind': 'file', 'x': 320, 'y': 0,
         'width': 280, 'height': 220,
         'file': {'root': 'workspace', 'path': 'canvas-safe.txt',
                  'name': 'canvas-safe.txt', 'type': 'file', 'mime': 'text/plain',
                  'size_bytes': 4, 'modified_at': 1}},
        {'id': 'creation', 'kind': 'generation', 'modality': 'text',
         'prompt': 'A short creative brief', 'x': 640, 'y': 0,
         'width': 360, 'height': 440, 'status': 'completed',
         'output_text': 'Warm, playful and clear.',
         'versions': [{'id': 'draft', 'text': 'Warm, playful and clear.',
                       'prompt': 'A short creative brief', 'created_at': 1}],
         'active_version': 'draft', 'final_version': 'draft'}]}
    (workspace / 'canvas-safe.txt').write_text('safe')
    (workspace / 'canvas-private.txt').write_text('private')
    status, _, _ = call(endpoint, 'GET', route, extra=member_auth)
    assert status == 403, status
    status, _, _ = call(endpoint, 'PUT', route, board, extra=owner_auth)
    assert status == 428, status
    status, _, raw = call(endpoint, 'PUT', route, board,
                          extra={**owner_auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)
    saved = json.loads(raw)
    assert len(saved['revision']) == 64, saved
    status, _, _ = call(endpoint, 'PUT', route, board,
                        extra={**owner_auth, 'HTTP_IF_MATCH': '0'})
    assert status == 409, status

    def competing_writer(x):
        changed = copy.deepcopy(board)
        changed['items'][0]['x'] = x
        return call(endpoint, 'PUT', route, changed,
                    extra={**owner_auth, 'HTTP_IF_MATCH': saved['revision']})[0]
    with ThreadPoolExecutor(max_workers=2) as pool:
        statuses = list(pool.map(competing_writer, [10, 20]))
    assert sorted(statuses) == [200, 409], statuses
    status, _, raw = call(endpoint, 'GET', route, extra=owner_auth)
    assert status == 200, (status, raw)
    current = json.loads(raw)
    assert current['nodes'][0]['meta']['items'][2]['final_version'] == 'draft', current
    assert current['nodes'][0]['meta']['items'][2]['versions'][0]['text'] == 'Warm, playful and clear.', current
    revision = current['nodes'][0]['revision']
    outdated = copy.deepcopy(current['nodes'][0]['meta'])
    for key in ('versions', 'active_version', 'final_version'):
        outdated['items'][2].pop(key, None)
    status, _, raw = call(endpoint, 'PUT', route, outdated,
                          extra={**owner_auth, 'HTTP_IF_MATCH': revision})
    assert status == 400 and 'Refresh' in raw, (status, raw)

    status, _, raw = call(endpoint, 'POST', route + '/members',
                          {'username': 'other-user', 'role': 'editor'}, extra=owner_auth)
    assert status == 204, (status, raw)
    status, _, raw = call(endpoint, 'GET', '/api/canvases/shared', extra=member_auth)
    assert status == 200 and session in [item['id'] for item in json.loads(raw)['items']], raw
    status, _, raw = call(endpoint, 'GET', route, extra=member_auth)
    assert status == 200 and json.loads(raw)['role'] == 'editor', (status, raw)
    status, _, _ = call(endpoint, 'GET', f'/api/sessions/{session}/messages', extra=member_auth)
    assert status in (403, 404), status
    status, _, raw = call(endpoint, 'GET', route + '/files/asset', extra=member_auth, binary=True)
    assert status == 200 and raw == b'safe', (status, raw)
    status, _, _ = call(endpoint, 'GET', route + '/files/canvas-private.txt', extra=member_auth)
    assert status == 404, status
    changed = copy.deepcopy(current['nodes'][0]['meta'])
    changed['items'][1]['file']['path'] = 'canvas-private.txt'
    status, _, _ = call(endpoint, 'PUT', route, changed,
                        extra={**member_auth, 'HTTP_IF_MATCH': revision})
    assert status == 403, status
    status, _, _ = call(endpoint, 'POST', route + '/members',
                        {'username': 'other-user', 'role': 'editor'}, extra=member_auth)
    assert status == 403, status
    status, _, _ = call(endpoint, 'POST', route + '/members',
                        {'username': 'other-user', 'role': 'viewer'}, extra=owner_auth)
    assert status == 204, status
    status, _, _ = call(endpoint, 'PUT', route, board,
                        extra={**member_auth, 'HTTP_IF_MATCH': revision})
    assert status == 403, status
    status, _, raw = call(endpoint, 'POST', route + '/comments',
                          {'item_id': 'brief', 'text': 'A real comment', 'author': 'spoofed'},
                          extra=member_auth)
    assert status == 204, (status, raw)
    status, _, raw = call(endpoint, 'GET', route, extra=member_auth)
    comments = json.loads(raw)['comments']
    assert comments[-1]['author'] == 'other-user', comments
    status, _, _ = call(endpoint, 'PATCH',
                        f'/api/sessions/{session}/canvas/nodes/{saved["id"]}',
                        {}, extra=owner_auth)
    assert status == 428, status
    status, _, _ = call(endpoint, 'POST', route + '/members',
                        {'username': 'other-user', 'role': 'remove'}, extra=owner_auth)
    assert status == 204, status
    for path in [route, route + '/files/asset']:
        status, _, _ = call(endpoint, 'GET', path, extra=member_auth)
        assert status == 403, (path, status)
    status, _, _ = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=owner_auth)
    assert status == 204, status
