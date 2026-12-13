"""Cross-session clipboard files retain bytes and enforce existing read authority."""
import copy
import json
import os
import urllib.parse


def verify_canvas_clipboard(call, endpoint, workspace, owner_auth, member_auth):
    def create(auth):
        status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=auth)
        assert status == 201, (status, raw)
        return json.loads(raw)['id']

    source = create(owner_auth)
    destination = create(owner_auth)
    member_destination = create(member_auth)
    source_route = f'/api/canvas/{source}'
    target_route = f'/api/canvas/{destination}'
    path = workspace / 'clipboard-source.txt'
    content = '# Markdown\n\n**Original bytes** 兔子'.encode()
    path.write_bytes(content)
    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{source}/files/meta',
        query=urllib.parse.urlencode({'root': 'workspace', 'path': path.name}), extra=owner_auth)
    assert status == 200, (status, raw)
    metadata = json.loads(raw)
    entry = {'id': 'source-file', 'file': metadata}
    document = {'format': 'morph.canvas', 'version': 1, 'items': [
        {'id': entry['id'], 'kind': 'file', 'x': 0, 'y': 0, 'width': 280,
         'height': 220, 'file': metadata}]}
    status, _, raw = call(endpoint, 'PUT', source_route, document,
        extra={**owner_auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)

    def transfer(target, entries, auth=owner_auth):
        return call(endpoint, 'POST', f'/api/canvas/{target}/clipboard/files',
            {'source_session': source, 'files': entries}, extra=auth)

    before = set((workspace / 'uploads').iterdir())
    stale = copy.deepcopy(entry)
    stale['file']['version'] = 'changed'
    for entries, expected in [([stale], 409), ([entry, entry], 400),
                               ([entry, {**entry, 'id': 'missing', 'file': {
                                   **metadata, 'path': 'absent.txt'}}], 404)]:
        status, _, raw = transfer(destination, entries)
        assert status == expected, (status, raw)
        assert set((workspace / 'uploads').iterdir()) == before
    # Unshared source and non-owner targets cannot widen file authority.
    status, _, _ = transfer(member_destination, [entry], member_auth)
    assert status == 403, status
    status, _, _ = transfer(destination, [entry], member_auth)
    assert status == 403, status
    status, _, raw = call(endpoint, 'POST', source_route + '/members',
        {'username': 'other-user', 'role': 'viewer'}, extra=owner_auth)
    assert status == 204, (status, raw)
    status, _, raw = transfer(member_destination,
        [{**entry, 'id': 'frozen-reference', 'source_id': entry['id']}], member_auth)
    assert status == 200, (status, raw)
    assert json.loads(raw)[0]['id'] == 'frozen-reference', raw
    member_file = json.loads(raw)[0]['file']
    status, _, raw = call(endpoint, 'GET', f'/api/sessions/{member_destination}/files/content',
        query=urllib.parse.urlencode({'root': 'workspace', 'path': member_file['path']}),
        extra=member_auth, binary=True)
    assert status == 200 and raw == content, (status, raw)
    forged = copy.deepcopy(entry)
    forged['file']['path'] = 'demo/data.json'
    status, _, raw = transfer(member_destination, [forged], member_auth)
    assert status == 403, (status, raw)
    # Even a readable board does not let its editor upload into the owner's files.
    status, _, raw = call(endpoint, 'POST', target_route + '/members',
        {'username': 'other-user', 'role': 'editor'}, extra=owner_auth)
    assert status == 204, (status, raw)
    status, _, _ = transfer(destination, [entry], member_auth)
    assert status == 403, status
    # Confined opening rejects hard links, symbolic links and path traversal.
    linked = workspace / 'clipboard-link.txt'
    linked.symlink_to(path)
    for malicious in ['../secret.txt', linked.name]:
        status, _, _ = transfer(destination, [{**entry, 'file': {**metadata, 'path': malicious}}])
        assert status in (400, 403, 404), status
    linked.unlink()
    os.link(path, linked)
    status, _, _ = transfer(destination, [entry])
    assert status == 403, status
    linked.unlink()
    # The successful copy is a new physical file and survives deleting its source.
    status, _, raw = transfer(destination, [entry])
    assert status == 200, (status, raw)
    copied = json.loads(raw)[0]
    assert copied['id'] == entry['id'] and copied['file']['path'] != metadata['path'], copied
    assert copied['file']['name'] == metadata['name'], copied
    path.unlink()
    status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{source}', extra=owner_auth)
    assert status == 204, (status, raw)
    for session, auth, file in [(destination, owner_auth, copied['file']), (member_destination, member_auth, member_file)]:
        status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/files/content',
            query=urllib.parse.urlencode({'root': file['root'], 'path': file['path']}),
            extra=auth, binary=True)
        assert status == 200 and raw == content, (status, raw)
    for session, auth in [(destination, owner_auth), (member_destination, member_auth)]:
        status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
        assert status == 204, (status, raw)
    print('PASS: cross-canvas clipboard copies independent bytes, rejects stale/partial/forged files and preserves shared permissions')
