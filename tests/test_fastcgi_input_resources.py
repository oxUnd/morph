"""Resolve typed resources into Chat without exposing model context in the draft."""
import copy
import json
import urllib.parse
from pathlib import Path
import test_fastcgi_ask_user as harness


def verify_input_resources(call, endpoint, workspace, owner_auth, member_auth, owner, member):
    created = []
    def create(auth):
        status, _, raw = call(endpoint, 'POST', '/api/sessions', {'name': f'Typed resource {len(created)}'}, extra=auth)
        assert status == 201, (status, raw)
        session = json.loads(raw)
        created.append(session['id'])
        return session

    source = create(owner_auth)['id']
    target = create(owner_auth)['id']
    other = create(member_auth)
    path = workspace / 'resource-input.txt'
    path.write_text('Original resource bytes')
    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{source}/files/meta',
        query=urllib.parse.urlencode({'root': 'workspace', 'path': path.name}), extra=owner_auth)
    assert status == 200, (status, raw)
    file = json.loads(raw)
    geometry = {'x': 0, 'y': 0, 'width': 280, 'height': 220}
    document = {'format': 'morph.canvas', 'version': 1, 'items': [
        {**geometry, 'id': 'scene', 'kind': 'frame', 'title': 'Opening scene'},
        {**geometry, 'id': 'brief', 'kind': 'note', 'text': '# Original\n\n**Markdown**', 'group': 'scene'},
        {**geometry, 'id': 'script', 'kind': 'generation', 'modality': 'text',
         'title': 'Script', 'prompt': 'Write a script', 'group': 'scene',
         'versions': [{'id': 'old', 'text': 'Exact chosen version', 'prompt': 'Draft', 'created_at': 1},
                      {'id': 'new', 'text': 'Newer unselected version', 'prompt': 'Revise', 'created_at': 2}],
         'active_version': 'old', 'status': 'completed'},
        {**geometry, 'id': 'asset', 'kind': 'file', 'file': file, 'group': 'scene'},
        {**geometry, 'id': 'outside', 'kind': 'note', 'text': 'Outside the selected frame'}],
        'edges': [{'id': 'direction', 'source': 'brief', 'target': 'script', 'role': 'style'}]}
    status, _, raw = call(endpoint, 'PUT', f'/api/canvas/{source}', document,
                          extra={**owner_auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)

    def resolve(uri, auth=owner_auth, session=target):
        return call(endpoint, 'POST', f'/api/sessions/{session}/resources/resolve',
                    {'uri': uri}, extra=auth)

    for uri, kind in [(f'morph-canvas://{source}/scene', 'frame'),
                      (f'morph-canvas://{source}', 'canvas'),
                      ('morph-file://workspace/resource-input.txt', 'file')]:
        status, _, raw = resolve(uri)
        assert status == 200 and json.loads(raw)['kind'] == kind, (status, raw)
        assert 'items' not in json.loads(raw) and 'text' not in json.loads(raw), raw
    status, _, raw = resolve(f'morph-canvas://{source}/scene')
    assert json.loads(raw)['count'] == 3, raw
    for uri in ['https://example.com', 'morph-file://../secret',
                f'morph-canvas://{source}/script?version=missing']:
        status, _, raw = resolve(uri)
        assert status in (400, 404), (status, raw)
    status, _, raw = call(endpoint, 'PUT', f'/api/canvas/{source}/resources/template/story',
        {'name': 'Story template', 'visibility': 'personal', 'document': document},
        extra={**owner_auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)
    status, _, raw = resolve(f'morph-canvas://{source}/templates/story')
    assert status == 200 and json.loads(raw)['name'] == 'Story template', (status, raw)

    display = (f'Compare the scene.\n\nAttached resources:\n'
               f'- [@Opening scene](morph-canvas://{source}/scene) · frame · 3 cards')
    references = [{'uri': f'morph-canvas://{source}/scene'},
                  {'uri': f'morph-canvas://{source}/script?version=old'},
                  {'uri': 'morph-file://workspace/resource-input.txt'}]
    stream = harness.EventStream(endpoint, target, owner)
    try:
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{target}/turns',
                              {'prompt': display, 'resources': references}, extra=owner_auth)
        assert status == 202, (status, raw)
        turn = json.loads(raw)['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        text = next(item['content'] for item in body['messages'] if item['role'] == 'user')
        assert '# Original\n\n**Markdown**' in text.replace('\\n', '\n'), text
        assert 'Exact chosen version' in text and 'Newer unselected version' not in text, text
        assert 'Outside the selected frame' not in text, text
        files = json.loads(text.split('\n\nAttached local files for file and media tools:\n')[-1])
        assert len(files) == 1 and files[0]['path'] == str(path.resolve()), files
        feedback = 'Now reference the newer script.'
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{target}/actions',
            {'type': 'prompt', 'payload': {'turn_id': turn, 'text': feedback,
                'resources': [{'uri': f'morph-canvas://{source}/script?version=new'}]}},
            extra=owner_auth)
        assert status == 202, (status, raw)
        release.delta = {'tool_calls': [{'index': 0, 'id': 'read-resource', 'type': 'function',
            'function': {'name': 'file_info', 'arguments': json.dumps({'path': str(path)})}}]}
        release.set()
        body, release = harness.Model.requests.get(timeout=8)
        assert 'Newer unselected version' in json.dumps(body), body
        release.delta = {'content': 'Referenced resources reviewed.'}
        release.set()
        stream.wait('turn_end', turn=turn)
        status, _, raw = call(endpoint, 'GET', f'/api/sessions/{target}/messages', extra=owner_auth)
        assert status == 200, (status, raw)
        users = [item['content'] for item in json.loads(raw)['items'] if item['role'] == 'user']
        assert any(text.startswith(display) for text in users), users
        assert any(text.startswith(feedback) for text in users), users
    finally:
        stream.close()
    # A private source is rejected before model execution; a shared viewer can
    # use exact readable cards in their own Chat, with independent copied bytes.
    status, _, _ = resolve(f'morph-canvas://{source}/asset', member_auth, other['id'])
    assert status in (403, 404), status
    status, _, raw = call(endpoint, 'POST', f'/api/canvas/{source}/members',
                          {'username': 'other-user', 'role': 'viewer'}, extra=owner_auth)
    assert status == 204, (status, raw)
    status, _, _ = resolve(f'morph-canvas://{source}/templates/story', member_auth, other['id'])
    assert status in (403, 404), status
    stream = harness.EventStream(endpoint, other['id'], member)
    try:
        status, _, raw = call(endpoint, 'POST', f"/api/sessions/{other['id']}/turns",
            {'prompt': 'Read this shared card.', 'resources': [
                {'uri': f'morph-canvas://{source}/asset'}]}, extra=member_auth)
        assert status == 202, (status, raw)
        turn = json.loads(raw)['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        model_text = next(item['content'] for item in body['messages'] if item['role'] == 'user')
        assert str(path.resolve()) not in model_text and str(Path(other['workdir']).resolve()) in model_text, model_text
        release.delta = {'content': 'Shared resource is available.'}
        release.set()
        stream.wait('turn_end', turn=turn)
    finally:
        stream.close()
    for session, auth in [(target, owner_auth), (source, owner_auth), (other['id'], member_auth)]:
        status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
        assert status == 204, (status, raw)
    print('PASS: typed file/card/frame/board/template references, exact versions, feedback and shared authorization feed the owning Chat')
