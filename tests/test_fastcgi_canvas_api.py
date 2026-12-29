"""Canvas revisions, collaboration and file confinement against real FastCGI."""
from concurrent.futures import ThreadPoolExecutor
import copy
import json
import test_fastcgi_ask_user as harness


def verify_canvas_tools(call, endpoint, user, auth, workspace):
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
        assert stream.wait('snapshot')[1]['canvas_has_content'] is False
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                              {'prompt': 'Read and update this Web canvas.'}, extra=auth)
        assert status == 202, (status, raw)
        turn = json.loads(raw)['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        names = {tool['function']['name'] for tool in body['tools']}
        assert {'canvas_inspect', 'canvas_apply'} <= names, names
        assert not {'canvas_read', 'canvas_update'} & names, names
        assert 'file_tags' in names
        fixture = workspace / "tagged.txt"
        fixture.write_text("Agent file tag")
        for operation, count in (("add", 1), ("list", 1), ("remove", 0)):
            args = dict(operation=operation)
            if operation != "list":
                args.update(name="Approved", color="#11aa55",
                            files=[dict(root="workspace", path=fixture.name)])
            key = "tag_" + operation
            respond(release, "file_tags", args, key)
            body, release = harness.Model.requests.get(timeout=8)
            assert result(body, key)["tags"] == [dict(name="Approved", color="#11aa55", count=count)]
            status, _, raw = call(endpoint, "GET", f"/api/sessions/{session}/files/tags", extra=auth)
            assert status == 200 and len(json.loads(raw)["tags"][0]["members"]) == count, raw
        fixture.unlink()
        inspect = next(t['function'] for t in body['tools']
                       if t['function']['name'] == 'canvas_inspect')
        assert inspect['parameters']['properties']['limit']['maximum'] == 20
        respond(release, 'canvas_inspect', {'view': 'items', 'limit': 50}, 'bad_page')
        body, release = harness.Model.requests.get(timeout=8)
        feedback = next(m['content'] for m in body['messages']
                        if m.get('tool_call_id') == 'bad_page')
        assert 'canvas_inspect: limit' in feedback and '20' in feedback, feedback
        assert 'received 50' in feedback and 'offset' in feedback, feedback
        assert 'canvas_apply' not in feedback, feedback
        respond(release, 'canvas_inspect', {'limit': 20}, 'canvas_initial')
        body, release = harness.Model.requests.get(timeout=8)
        initial = result(body, 'canvas_initial')
        assert initial['revision'] == '0' and initial['items'] == [], initial
        options = initial['model_options']
        assert all(item['is_default'] == (item['model_key'] == '') for item in options), options
        assert any(item['model_key'] == 'closed' for item in options), options
        video = next(item for item in options if item['modality'] == 'video')
        assert '720p' in video['sizes'] and '1920x1080' not in video['sizes'], video
        assert '16:9' in video['ratios'] and video['max_duration'] == 15, video
        image = next(item for item in options if item['modality'] == 'image')
        assert '2816x1584' in image['sizes'] and '2048x1152' not in image['sizes'], image
        assert 'api_key' not in str(options) and 'api_base' not in str(options)
        respond(release, 'canvas_inspect', {'view': 'models'}, 'capabilities')
        body, release = harness.Model.requests.get(timeout=8)
        assert video in result(body, 'capabilities')['items']
        bad = {'request_id': 'invalid-format', 'revision': '0', 'operations': [
            {'op': 'add_generation', 'modality': 'video', 'ref': 'clip', 'prompt': 'Waves'},
            {'op': 'configure', 'node_id': '@clip', 'settings': {'size': '1920x1080'}}]}
        respond(release, 'canvas_create', bad, 'bad_format')
        body, release = harness.Model.requests.get(timeout=8)
        def observation(key):
            return next(m['content'] for m in body['messages'] if m.get('tool_call_id') == key)
        feedback = observation('bad_format')
        assert all(x in feedback for x in ('canvas_create:', 'operations[1]', 'settings.size',
                   '1920x1080', '720p', 'No changes saved')), feedback
        respond(release, 'memory', {'type': 'past_tasks', 'query': 'canvas_run'}, 'bad_lookup')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'Resolve the Canvas parameter error' in observation('bad_lookup'), observation('bad_lookup')
        respond(release, 'canvas_inspect', {}, 'unchanged')
        body, release = harness.Model.requests.get(timeout=8)
        assert result(body, 'unchanged')['revision'] == '0'
        respond(release, 'canvas_apply', dict(bad, request_id='changed-id'), 'same_error')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'Changing request_id' in observation('same_error'), observation('same_error')
        for key, settings, expected in [
            ('bad_pixels', {'size': '2048x1152', 'ratio': '16:9'}, 'settings.size'),
            ('bad_ratio', {'size': '2816x1584', 'ratio': '16:9'}, 'settings.ratio')]:
            picture = copy.deepcopy(bad)
            picture['operations'][0]['modality'] = 'image'
            picture['operations'][1]['settings'] = settings
            respond(release, 'canvas_apply', picture, key)
            body, release = harness.Model.requests.get(timeout=8)
            feedback = observation(key)
            assert expected in feedback and '2816x1584' in feedback, feedback
        page = workspace / "postcard.html"
        page.write_text("<h1>Greetings</h1>")
        respond(release, 'canvas_create', {'request_id': 'create-brief', 'revision': '0',
            'operations': [{'op': 'add_note', 'text': 'Created through typed canvas operations'},
                           {'op': 'add_html', 'path': page.name}]},
            'canvas_create')
        body, release = harness.Model.requests.get(timeout=8)
        created = result(body, 'canvas_create')
        assert stream.wait('canvas.updated')[1]['canvas_has_content'] is True
        brief_id = created['changes'][0]['node_id']
        status, _, raw = call(endpoint, 'GET', f'/api/canvas/{session}', extra=auth)
        assert status == 200, (status, raw)
        document = json.loads(raw)['nodes'][0]['meta']
        assert document['items'][0]['id'] == brief_id, document
        card = document['items'][1]
        assert card['kind'] == 'file' and card['file']['root'] == 'workspace', card
        assert card['file']['path'] == page.name and card['file']['mime'].startswith('text/html')
        assert 'Greetings' not in raw, raw
        respond(release, 'canvas_inspect', {}, 'canvas_saved')
        body, release = harness.Model.requests.get(timeout=8)
        saved = result(body, 'canvas_saved')
        assert saved['items'][0]['id'] == brief_id and 'nodes' not in saved, saved
        assert saved['revision'] == created['revision'], saved
        # Full script/version history must never consume the model's tool-result budget.
        long_text = 'A retained screenplay and its original creative direction. ' * 1000
        large = copy.deepcopy(document)
        large['items'].pop()
        page.unlink()
        large['items'].extend([
            {'id': 'reference', 'kind': 'file', 'x': 300, 'y': 0,
             'width': 280, 'height': 220, 'file': {'root': 'output',
                'path': 'reference.jpg', 'name': 'reference.jpg', 'type': 'file',
                'mime': 'image/jpeg', 'size_bytes': 400, 'modified_at': 1}},
            {'id': 'script', 'kind': 'generation', 'modality': 'text',
             'prompt': 'A retained creative direction', 'x': 620, 'y': 0,
             'width': 360, 'height': 440, 'status': 'completed',
             'output_text': long_text,
             'versions': [{'id': f'draft-{index}', 'text': long_text,
                           'prompt': 'Original direction', 'created_at': index}
                          for index in range(6)],
             'active_version': 'draft-5', 'final_version': 'draft-0'}])
        large['edges'] = [{'id': 'brief-script', 'source': brief_id,
                           'target': 'script', 'type': 'text'}]
        status, _, raw = call(endpoint, 'PUT', f'/api/canvas/{session}', large,
            extra={**auth, 'HTTP_IF_MATCH': saved['revision']})
        assert status == 200, (status, raw)
        revision = json.loads(raw)['revision']
        respond(release, 'canvas_inspect', {}, 'canvas_large')
        body, release = harness.Model.requests.get(timeout=8)
        overview = result(body, 'canvas_large')
        assert overview['revision'] == revision and 'nodes' not in overview, overview
        assert overview['item_count'] == 3 and len(overview['items']) == 3, overview
        assert overview['items'][2]['version_count'] == 6, overview
        observed = next(item for item in body['messages']
                        if item.get('tool_call_id') == 'canvas_large')
        assert not json.loads(observed['content']).get('history_truncated'), observed
        batch = {'request_id': 'prepare-video', 'revision': revision, 'operations': [
            {'op': 'rename', 'node_id': 'reference', 'name': 'Scene one'},
            {'op': 'add_generation', 'modality': 'video', 'prompt': 'Fight scene',
             'name': 'Video step', 'ref': 'video'},
            {'op': 'configure', 'node_id': '@video',
             'settings': {'size': '720p', 'ratio': '16:9', 'duration': 10}},
            {'op': 'connect', 'source': 'script', 'target': '@video'}]}
        respond(release, 'canvas_apply', batch, 'canvas_apply_large')
        body, release = harness.Model.requests.get(timeout=8)
        applied = result(body, 'canvas_apply_large')
        generated_id = applied['changes'][1]['node_id']
        status, _, raw = call(endpoint, 'GET', f'/api/canvas/{session}', extra=auth)
        assert status == 200, (status, raw)
        updated = json.loads(raw)['nodes'][0]['meta']
        expected_prior = copy.deepcopy(large['items'])
        expected_prior[1]['file']['name'] = 'Scene one'
        assert updated['items'][:3] == expected_prior, updated
        assert len(updated['items']) == 4 and updated['items'][3]['id'] == generated_id, updated
        assert updated['items'][3]['title'] == 'Video step', updated
        assert updated['edges'][0] == large['edges'][0] and len(updated['edges']) == 2, updated
        assert updated['edges'][1]['target'] == generated_id, updated
        respond(release, 'canvas_apply', batch, 'canvas_retry')
        body, release = harness.Model.requests.get(timeout=8)
        replay = result(body, 'canvas_retry')
        assert replay['replayed'] is True and replay['revision'] == applied['revision'], replay
        assert replay['changes'] == applied['changes'], replay
        respond(release, 'canvas_apply', {'request_id': 'undo-video',
            'revision': applied['revision'],
            'operations': [{'op': 'undo', 'request_id': 'prepare-video'}]}, 'canvas_undo')
        body, release = harness.Model.requests.get(timeout=8)
        result(body, 'canvas_undo')
        document = large
        release.delta = {'content': 'Canvas updated successfully.'}
        release.set()
        stream.wait('turn_end', turn=turn)
        status, _, raw = call(endpoint, 'GET', f'/api/canvas/{session}', extra=auth)
        assert status == 200 and json.loads(raw)['nodes'][0]['meta'] == document, (status, raw)
        print('PASS: typed canvas batches retain large histories, resolve node refs, replay and undo atomically')
        # Old saved cards can predate model-aware validation. A new request ID,
        # a preview and interleaved inspections must not restart the retry budget.
        board = json.loads(raw)['nodes'][0]
        legacy = copy.deepcopy(document)
        legacy['items'].append(dict(id='old-picture', kind='generation', modality='image',
            prompt='Clouds', x=10, y=10, width=360, height=440,
            settings={'ratio': '16:9', 'size': '2048x1152'}))
        status, _, raw = call(endpoint, 'PUT', f'/api/canvas/{session}', legacy,
                              extra={**auth, 'HTTP_IF_MATCH': board['revision']})
        assert status == 200, raw
        args = dict(request_id='bad-run', revision=json.loads(raw)['revision'], node_ids=['old-picture'])
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/turns',
                              {'prompt': 'Check this saved card.'}, extra=auth)
        assert status == 202, raw
        turn = json.loads(raw)['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        respond(release, 'canvas_run', args, 'legacy')
        body, release = harness.Model.requests.get(timeout=8)
        feedback = observation('legacy')
        assert all(x in feedback for x in ('canvas_run:', 'old-picture', 'settings.size',
                   '2048x1152', '2816x1584')), feedback
        respond(release, 'memory', {'type': 'past_tasks', 'query': 'canvas_run'}, 'lookup')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'Resolve the Canvas parameter error' in observation('lookup'), observation('lookup')
        respond(release, 'canvas_inspect', {'view': 'models'}, 'lookup_models')
        body, release = harness.Model.requests.get(timeout=8)
        assert image in result(body, 'lookup_models')['items']
        respond(release, 'canvas_plan', dict(args, request_id='new-id'), 'preview_again')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'Changing request_id' in observation('preview_again'), observation('preview_again')
        respond(release, 'memory', {'scope': 'project', 'query': 'other'}, 'another_lookup')
        _, event = stream.wait('error', turn=turn)
        assert 'Stopped repeated attempts' in str(event), event
        stream.wait('turn_end', turn=turn)
        status, _, raw = call(endpoint, 'GET', f'/api/canvas/{session}/runs', extra=auth)
        assert status == 200 and not json.loads(raw)['items'] and harness.Model.requests.empty()
        print('PASS: unsupported formats never launch work or search memory, and repeated attempts stop')
        legacy['items'][-1]['settings'] = {'model_key': 'closed'}
        route = f'/api/canvas/{session}'
        status, _, raw = call(endpoint, 'PUT', route, legacy,
                              extra={**auth, 'HTTP_IF_MATCH': args['revision']})
        assert status == 200, raw
        args.update(request_id='review-run', revision=json.loads(raw)['revision'])
        status, _, raw = call(endpoint, 'POST', route + '/runs',
                              dict(args, request_id='closed-endpoint'), extra=auth)
        assert status == 200, raw
        run = json.loads(raw)
        turn = run['value']['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        respond(release, 'canvas_run', run['value']['request'], 'closed-claim')
        body, release = harness.Model.requests.get(timeout=8)
        respond(release, 'img_gen', dict(prompt='Closed endpoint fixture', model_key='closed'),
                'closed-generation')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'model endpoint is unavailable' in observation('closed-generation'), observation('closed-generation')
        assert harness.Model.rejected_media.get_nowait() == 'doubao-seedream-5-0-260128'
        status, _, raw = call(endpoint, 'GET', route + '/runs/' + run['id'], extra=auth)
        assert status == 200, raw
        value = json.loads(raw)['value']
        step = value['steps'][0]
        assert value['status'] == step['status'] == 'failed', value
        assert step['error_code'] == 'endpoint_closed' and step['retry'] == 'change_model', step
        assert step['provider_code'] == 'InvalidEndpoint.ClosedEndpoint', step
        assert step['phase'] == 'submit', step
        respond(release, 'canvas_inspect', {'view': 'runs'}, 'closed-summary')
        body, release = harness.Model.requests.get(timeout=8)
        previous = next(item for item in result(body, 'closed-summary')['items']
                        if item['id'] == 'closed-endpoint')
        assert previous['first_failure']['error_code'] == 'endpoint_closed', previous
        assert previous['first_failure']['node_id'] == 'old-picture', previous
        assert previous['first_failure']['phase'] == 'submit', previous
        respond(release, 'canvas_apply', dict(request_id='switch-model', revision=args['revision'],
                operations=[dict(op='configure', node_id='old-picture', settings={})]), 'switch')
        body, release = harness.Model.requests.get(timeout=8)
        revision = result(body, 'switch')['revision']
        respond(release, 'canvas_run', dict(args, revision=revision, request_id='working-model'),
                'working-claim')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'img_gen' in observation('working-claim'), observation('working-claim')
        respond(release, 'img_gen', dict(prompt='Closed endpoint fixture', model_key=''), 'working')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'tool error' not in observation('working'), observation('working')
        release.delta = {'content': 'Recovered using the default model.'}
        release.set()
        stream.wait('turn_end', turn=turn)
        status, _, raw = call(endpoint, 'GET', route + '/runs/working-model', extra=auth)
        assert status == 200 and json.loads(raw)['value']['status'] == 'completed', raw
        assert harness.Model.rejected_media.empty() and harness.Model.requests.empty()
        print('PASS: closed endpoint switches models on the same card in the same Chat turn')
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        assert status == 200, raw
        args['revision'] = json.loads(raw)['nodes'][0]['revision']
        status, _, raw = call(endpoint, 'POST', route + '/runs', args, extra=auth)
        assert status == 200, raw
        run = json.loads(raw)
        turn = run['value']['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        respond(release, 'canvas_run', run['value']['request'], 'review-claim')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'img_gen' in observation('review-claim'), observation('review-claim')
        respond(release, 'img_gen', dict(prompt='Policy fixture', model_key=''), 'review-generation')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'copyright' in observation('review-generation'), observation('review-generation')
        release.delta = {'content': 'This card is blocked by copyright review.'}
        release.set()
        _, event = stream.wait('turn_end', turn=turn)
        assert event['status'] == 'completed', event
        assert harness.Model.rejected_media.qsize() == 1 and harness.Model.requests.empty()
        harness.Model.rejected_media.get_nowait()
        status, _, raw = call(endpoint, 'GET', route + '/runs/' + run['id'], extra=auth)
        assert status == 200, raw
        step = json.loads(raw)['value']['steps'][0]
        assert step['status'] == 'failed' and step['error_code'] == 'media_copyright', step
        assert step['retry'] == 'never' and step['stage'] == 'output', step
        retry = dict(args, request_id='review-replay', retry_of=run['id'])
        status, _, raw = call(endpoint, 'POST', route + '/runs', retry, extra=auth)
        assert status == 400 and 'Retry is blocked' in json.loads(raw)['error'], raw
        assert harness.Model.rejected_media.empty() and harness.Model.requests.empty()
        # A fresh run may reach Chat, but a model rewrite leaves the card unchanged.
        status, _, raw = call(endpoint, 'POST', route + '/runs',
                              dict(args, request_id='review-fresh'), extra=auth)
        assert status == 200, raw
        fresh = json.loads(raw)
        turn = fresh['value']['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        respond(release, 'canvas_run', fresh['value']['request'], 'fresh-claim')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'img_gen' in observation('fresh-claim'), observation('fresh-claim')
        respond(release, 'img_gen', dict(prompt='Rewritten fixture', model_key=''), 'fresh-image')
        body, release = harness.Model.requests.get(timeout=8)
        assert 'copyright' in observation('fresh-image'), observation('fresh-image')
        release.delta = {'content': 'This card is blocked by copyright review.'}
        release.set()
        _, event = stream.wait('turn_end', turn=turn)
        assert event['status'] == 'completed', event
        assert harness.Model.rejected_media.empty() and harness.Model.requests.empty()
        status, _, raw = call(endpoint, 'GET', route + '/runs/' + fresh['id'], extra=auth)
        assert status == 200, raw
        step = json.loads(raw)['value']['steps'][0]
        assert step['status'] == 'failed' and step['error_code'] == 'media_copyright', step
        print('PASS: copyright stops generation and fresh runs cannot replay rejected content')

    finally:
        stream.close()
    status, _, _ = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
    assert status == 204, status


def verify_canvas_operations(call, endpoint, owner_auth, member_auth):
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=owner_auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    journal = route + '/operations'

    def read(after, auth=owner_auth):
        status, _, raw = call(endpoint, 'GET', journal, query=f'after={after}', extra=auth)
        assert status == 200, (status, raw)
        return json.loads(raw)

    def save(op_id, x, revision, auth=owner_auth, expected=200, delta=None):
        document = {'format': 'morph.canvas', 'version': 1, 'items': [
            {'id': 'brief', 'kind': 'note', 'text': 'Canvas brief',
             'x': x, 'y': 0, 'width': 280, 'height': 220}]}
        op = {'id': op_id, 'delta': {'x': x} if delta is None else delta}
        status, _, raw = call(endpoint, 'PUT', route, {'document': document, 'operation': op},
                              extra={**auth, 'HTTP_IF_MATCH': revision})
        assert status == expected, (status, raw)
        return json.loads(raw)

    def grant(role):
        status, _, raw = call(endpoint, 'POST', route + '/members',
                              {'username': 'other-user', 'role': role}, extra=owner_auth)
        assert status == 204, (status, raw)

    assert call(endpoint, 'GET', journal, extra=member_auth)[0] == 403
    assert call(endpoint, 'GET', journal, query='after=-1', extra=owner_auth)[0] == 400
    assert read(0)['seq'] == 0
    save('same', 10, '0', expected=400, delta=['invalid'])
    save('huge', 10, '0', expected=400, delta={'text': 'x' * 524288})
    with ThreadPoolExecutor(max_workers=2) as pool:
        replies = list(pool.map(lambda _: save('same', 10, '0'), range(2)))
    assert sorted(r['replayed'] for r in replies) == [False, True], replies
    assert {r['seq'] for r in replies} == {1}
    first = replies[0]['revision']
    save('same', 20, '0', expected=409)
    save('same', 10, '0', expected=409, delta={'x': 20})
    save('stale', 20, '0', expected=409)
    assert read(0)['items'] == [{'seq': 1, 'id': 'same', 'base_revision': '0',
                                 'revision': first, 'delta': {'x': 10}}]
    grant('viewer')
    assert read(0, member_auth)['reset'] and not read(0, member_auth)['items']
    save('same', 20, first, member_auth, expected=403)
    grant('editor')
    second = save('same', 20, first, member_auth)
    assert second['seq'] == 2 and not second['replayed']
    page = read(1, member_auth)
    assert page['role'] == 'editor' and page['username'] == 'other-user', page
    assert page['seq'] == 2 and page['revision'] == second['revision'] and not page['reset']
    assert page['items'] == [{'seq': 2, 'id': 'same', 'delta': {'x': 20},
                              'base_revision': first, 'revision': second['revision']}]
    assert not read(2)['items'] and read(3)['reset']
    assert save('same', 10, '0')['seq'] == 1
    status, _, raw = call(endpoint, 'GET', route, extra=owner_auth)
    snapshot = json.loads(raw)
    assert status == 200 and snapshot['seq'] == 2 and snapshot['operation_api']
    assert snapshot['nodes'][0]['meta']['items'][0]['x'] == 20
    grant('viewer')
    save('same', 20, first, member_auth, expected=403)
    grant('remove')
    assert call(endpoint, 'GET', journal, extra=member_auth)[0] == 403

    # Force compaction without large requests. A gap signals a snapshot reload.
    revision = second['revision']
    for seq in range(3, 258):
        result = save(f'move-{seq}', seq, revision)
        assert result['seq'] == seq
        revision = result['revision']
    assert read(0)['reset'] and not read(0)['items']
    assert [item['seq'] for item in read(1)['items']] == list(range(2, 258))
    assert read(257)['revision'] == revision

    # A layout edit may not detach an output that an existing card still displays.
    rect = dict(x=0, y=0, width=320, height=400)
    card = dict(rect, id='art', kind='generation', modality='image', prompt='Poster',
                versions=[dict(id='first', file_id='photo', prompt='Poster', created_at=1)],
                active_version='first')
    photo = dict(rect, id='photo', kind='file',
                 file=dict(root='output', path='image.jpg', name='image.jpg', type='file',
                           mime='image/jpeg', size_bytes=80, modified_at=1))
    board = dict(format='morph.canvas', version=1, items=[card, photo])
    status, _, raw = call(endpoint, 'PUT', route, board,
                          extra={**owner_auth, 'HTTP_IF_MATCH': revision})
    assert status == 200, (status, raw)
    current = json.loads(raw)['revision']
    dropped = dict(board, items=[dict(card, x=500)])
    operation = dict(id='cleanup', delta={'v': 1, 'items': {'remove': ['photo']}})
    for payload in (dropped, dict(document=dropped, operation=operation)):
        status, _, raw = call(endpoint, 'PUT', route, payload,
                              extra={**owner_auth, 'HTTP_IF_MATCH': current})
        assert status == 400 and 'generation card' in json.loads(raw)['error'], (status, raw)
        status, _, raw = call(endpoint, 'GET', route, extra=owner_auth)
        saved = json.loads(raw)
        assert status == 200 and saved['seq'] == 257
        assert saved['nodes'][0]['meta'] == board and saved['nodes'][0]['revision'] == current
    assert call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=owner_auth)[0] == 204


def verify_follow(call, endpoint, auth):
    """Probe real clips and ensure over-limit references never reach Chat."""
    import shutil
    import subprocess
    import tempfile
    from pathlib import Path
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('SKIP: reference timing requires ffmpeg and ffprobe')
        return
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=auth)
    assert status == 201, raw
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    clips = {}
    with tempfile.TemporaryDirectory() as folder:
        cover = Path(folder) / 'cover.png'
        subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                        'color=s=1664x2496', '-frames:v', '1', str(cover)], check=True, timeout=10)
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/files',
                              cover.read_bytes(), query='name=cover.png',
                              extra={**auth, 'CONTENT_TYPE': 'application/octet-stream'})
        assert status == 201, raw
        clips['cover'] = json.loads(raw)
        for seconds in (12, 10, 16, 3):
            name = f'clip-{seconds}.mp4'
            path = Path(folder) / name
            subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                            f'color=s=160x90:d={seconds}:r=10', '-c:v', 'libx264',
                            '-pix_fmt', 'yuv420p', str(path)], check=True, timeout=10)
            status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/files',
                                  path.read_bytes(), query='name=' + name,
                                  extra={**auth, 'CONTENT_TYPE': 'application/octet-stream'})
            assert status == 201, raw
            clips[seconds] = json.loads(raw)
    revision = '0'

    def plan(seconds, settings, failure=None):
        nonlocal revision
        node = dict(id='result', kind='generation', modality='video', status='idle',
                    prompt='Follow motion', settings=settings, x=400, y=0, width=360, height=440)
        board = dict(format='morph.canvas', version=1, items=[node], edges=[])
        for index, length in enumerate(seconds):
            key = f'input-{index}'
            board['items'].append(dict(id=key, kind='file', file=clips[length],
                                       x=0, y=300*index, width=300, height=260))
            board['edges'].append(dict(id='edge-'+key, source=key, target='result',
                                       type='image' if length == 'cover' else 'video'))
        status, _, raw = call(endpoint, 'PUT', route, board,
                              extra={**auth, 'HTTP_IF_MATCH': revision})
        assert status == 200, raw
        revision = json.loads(raw)['revision']
        data = dict(request_id='timing-'+revision, revision=revision, node_ids=['result'])
        if failure:
            for action in ('plan', 'runs'):
                status, _, raw = call(endpoint, 'POST', route+'/'+action, data, extra=auth)
                assert status == 400 and failure in raw, (status, raw)
            assert harness.Model.requests.empty()
            return
        status, _, raw = call(endpoint, 'POST', route+'/plan', data, extra=auth)
        assert status == 200, (status, raw)
        assert json.loads(raw)['steps'][-1]['dispatch'] == 'direct', raw
        return json.loads(raw)['steps'][-1]['resolved_settings']

    assert plan(['cover'], {}) == dict(ratio='3:4')
    assert plan(['cover'], dict(ratio='9:16', duration=10)) == dict(ratio='9:16', duration=10)
    assert plan([12], {}) == dict(duration=12, ratio='16:9')
    assert plan([10], {})['duration'] == 10
    assert plan([12], dict(duration=8, ratio='9:16')) == dict(duration=8, ratio='9:16')
    assert 'duration' not in plan([12], dict(duration_source='model'))
    assert plan([10, 3], dict(duration_source='node:input-0'))['duration'] == 10
    plan([16], dict(duration=5), 'Maximum')
    plan([12, 10], dict(duration=5), 'total')
    plan([3], {}, 'Cannot match')
    assert call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)[0] == 204
    print('PASS: Canvas linked output, manual overrides and reference duration guards')


def verify_canvas_workspace(call, endpoint, workspace, owner_auth, member_auth):
    verify_canvas_operations(call, endpoint, owner_auth, member_auth)
    verify_follow(call, endpoint, owner_auth)
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=owner_auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    status, _, raw = call(endpoint, 'GET', route + '/models', extra=owner_auth)
    assert status == 200, (status, raw)
    models = json.loads(raw)
    choices = models['model_catalog']['text']
    assert [item['key'] for item in choices] == ['', 'alternate'], choices
    assert choices[1]['model'] == 'canvas-alternate-text', choices
    assert 'canvas-alternate-test-key' not in raw and 'api_base' not in raw, raw
    controls = models['model_catalog']['video'][0]['controls']
    assert [item['value'] for item in controls['sizes']] == ['480p', '720p'], controls
    assert controls['durations'] == list(range(4, 16)), controls
    assert models['model_catalog']['audio'][0]['controls']['duration_mode'] == 'target'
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
    board['items'].append({'id': 'shots', 'kind': 'frame', 'title': 'Shots',
                           'x': -24, 'y': -48, 'width': 648, 'height': 292,
                           'arrangement': 'storyboard', 'columns': 2, 'collapsed': True})
    board['items'][0]['group'] = 'shots'
    board['items'][1]['group'] = 'shots'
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
    assert current['nodes'][0]['meta']['items'][3] == board['items'][3], current
    assert current['nodes'][0]['meta']['items'][0]['group'] == 'shots', current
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


def verify_canvas_numbered_edits(call, endpoint, auth):
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    settings = {'operation': 'inpaint', 'count': 1, 'source_width': 1000,
                'source_height': 500, 'source_sha256': 'a' * 64, 'edits': [
                    {'id': '1', 'label': 'Make jacket blue',
                     'region': {'x': 10, 'y': 20, 'width': 30, 'height': 40}},
                    {'id': '2', 'label': 'Make buttons gold',
                     'region': {'x': 20, 'y': 30, 'width': 10, 'height': 10}}]}
    board = {'format': 'morph.canvas', 'version': 1, 'items': [
        {'id': 'edit', 'kind': 'generation', 'modality': 'image',
         'prompt': 'Preserve face and lighting', 'x': 0, 'y': 0,
         'width': 360, 'height': 440, 'settings': settings}]}
    status, _, raw = call(endpoint, 'PUT', route, board,
                          extra={**auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)
    revision = json.loads(raw)['revision']
    invalid = []
    for field in ['source_width', 'source_height', 'source_sha256']:
        changed = copy.deepcopy(board)
        del changed['items'][0]['settings'][field]
        invalid.append(changed)
    for field, value in [('edits', []), ('edits', settings['edits'] * 5),
                         ('operation', 'generate'), ('count', 2),
                         ('region', settings['edits'][0]['region'])]:
        changed = copy.deepcopy(board)
        changed['items'][0]['settings'][field] = value
        invalid.append(changed)
    for field, value in [('id', '8'), ('label', ' \t\n'),
                         ('region', {'x': 90, 'y': 20, 'width': 30, 'height': 40})]:
        changed = copy.deepcopy(board)
        changed['items'][0]['settings']['edits'][0][field] = value
        invalid.append(changed)
    for changed in invalid:
        status, _, raw = call(endpoint, 'PUT', route, changed,
                              extra={**auth, 'HTTP_IF_MATCH': revision})
        assert status == 400, (changed, status, raw)
    status, _, raw = call(endpoint, 'GET', route, extra=auth)
    saved = json.loads(raw)['nodes'][0]
    assert status == 200 and saved['revision'] == revision, (status, raw)
    assert saved['meta']['items'][0]['settings'] == settings, saved
    assert harness.Model.requests.empty(), 'Saving numbered edits started a provider request'
    status, _, raw = call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
    assert status == 204, (status, raw)


def verify_canvas_runs(call, endpoint, auth, owner):
    """Submit an empty Canvas to Chat and execute parallel Chat agents."""
    import time
    verify_canvas_numbered_edits(call, endpoint, auth)
    status, _, raw = call(endpoint, 'POST', '/api/sessions', {}, extra=auth)
    assert status == 201, (status, raw)
    session = json.loads(raw)['id']
    route = f'/api/canvas/{session}'
    board = {'format': 'morph.canvas', 'version': 1, 'items': [
        {'id': name, 'kind': 'generation', 'modality': 'text', 'prompt': f'Workflow {name}',
         'x': index * 400, 'y': 0, 'width': 360, 'height': 440, 'status': 'idle',
         'settings': {'count': 2} if name == 'combined' else (
             {'model_key': 'alternate'} if name == 'first' else {})}
        for index, name in enumerate(['first', 'second', 'combined'])],
        'edges': [{'id': name, 'source': name, 'target': 'combined', 'type': 'text',
                   'role': 'reference', 'strength': 1} for name in ['first', 'second']]}
    status, _, raw = call(endpoint, 'PUT', route, board, extra={**auth, 'HTTP_IF_MATCH': '0'})
    assert status == 200, (status, raw)
    revision = json.loads(raw)['revision']
    for kind, settings, expected in [('text', {'model_key': 'not-configured'}, 404),
                                    ('text', {'model': 'arbitrary-upstream-model'}, 400),
                                    ('video', {'size': '1080p', 'duration': 5}, 400),
                                    ('video', {'size': '720p', 'duration': 30}, 400),
                                    ('audio', {'size': '2048x2048'}, 400)]:
        board['items'][0]['modality'] = kind
        board['edges'][0]['type'] = kind
        board['items'][0]['settings'] = settings
        status, _, raw = call(endpoint, 'PUT', route, board,
                              extra={**auth, 'HTTP_IF_MATCH': revision})
        assert status == 200, (status, raw)
        revision = json.loads(raw)['revision']
        invalid = {'request_id': 'invalid-model', 'revision': revision,
                   'node_ids': ['first']}
        for action in ['plan', 'runs']:
            status, _, raw = call(endpoint, 'POST', route + '/' + action, invalid, extra=auth)
            assert status == expected, (action, status, raw)
            if 'model' not in settings:
                field = 'model_key' if 'model_key' in settings else (
                    'duration' if settings.get('duration') == 30 else 'size')
                assert 'node first' in raw and 'settings.' + field in raw, raw
        assert harness.Model.requests.empty(), 'Invalid selection reached a provider'
    board['items'][0]['settings'] = {'model_key': 'alternate'}
    board['items'][0]['modality'] = 'text'
    board['edges'][0]['type'] = 'text'
    status, _, raw = call(endpoint, 'PUT', route, board,
                          extra={**auth, 'HTTP_IF_MATCH': revision})
    assert status == 200, (status, raw)
    revision = json.loads(raw)['revision']
    request = {'request_id': 'durable-branches', 'revision': revision, 'node_ids': ['combined']}
    status, _, raw = call(endpoint, 'POST', route + '/plan', request, extra=auth)
    assert status == 200 and json.loads(raw)['total'] == 3, (status, raw)
    while not harness.Model.title_requests.empty():
        harness.Model.title_requests.get_nowait()
    status, _, raw = call(endpoint, 'POST', route + '/runs', request, extra=auth)
    assert status == 200, (status, raw)
    run = json.loads(raw)
    status, _, raw = call(endpoint, 'POST', route + '/runs', request, extra=auth)
    assert status == 200 and json.loads(raw)['id'] == run['id'], (status, raw)
    stream = None
    held = []
    try:
        # An empty conversation receives exactly one normal Chat request.
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        assert body['model'] == 'api-test', body
        assert 'Chat is the only generation executor' in json.dumps(body['messages']), body
        title_body, _ = harness.Model.title_requests.get(timeout=8)
        assert title_body['messages'][-1]['content'] == 'text: Workflow combined\n', title_body
        turn = run['value']['turn_id']
        stream = harness.EventStream(endpoint, session, owner)
        _, snapshot = stream.wait('snapshot')
        assert snapshot['turn_id'] == turn and snapshot['status'] == 'running', snapshot

        def execute_card(run, node):
            return dict(request_id=run['id'], revision=run['value']['request']['revision'],
                        node_ids=[node])

        def tools(release, calls):
            release.delta = {'tool_calls': [
                {'index': index, 'id': invocation, 'type': 'function',
                 'function': {'name': name, 'arguments': json.dumps(arguments)}}
                for index, (invocation, name, arguments) in enumerate(calls)]}
            release.set()
            if release in held:
                held.remove(release)

        def child(name):
            return (f'spawn-{name}', 'spawn_agent', {
                'task_name': name, 'message': f'Canvas worker {name}',
                'fork_turns': 'none',
                **({'model_key': 'alternate', 'canvas_run_id': run['id'],
                    'canvas_node_id': name} if name == 'first' else {})})

        tools(release, [('question', 'ask_user', {'question': 'Canvas direction?',
            'choices': ['Warm', 'Cool'], 'selection_mode': 'single',
            'response_policy': 'required'})])
        _, question = stream.wait('ask_user')
        recovered = harness.EventStream(endpoint, session, owner)
        _, recovery = recovered.wait('snapshot')
        assert any(item['interaction_id'] == question['data']['request_id']
                   for item in recovery['pending_interactions']), recovery
        stream.close()
        stream = recovered
        status, _, raw = call(endpoint, 'POST', f'/api/sessions/{session}/actions',
            {'type': 'answer', 'payload': {'request_id': question['data']['request_id'],
             'turn_id': question['turn_id'], 'answers': ['Warm']}}, extra=auth)
        assert status == 202, (status, raw)
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        tools(release, [('missing-node', 'spawn_agent', {
            'task_name': 'first', 'message': 'Do not start', 'canvas_run_id': run['id']})])
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        assert 'canvas_node_id' in body['messages'][-1]['content'], body['messages'][-1]
        tools(release, [child('first'), child('second')])
        stages = {}
        children = []
        # Both children must reach the provider before either receives an answer.
        while len(children) < 2:
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            users = [item['content'] for item in body['messages'] if item['role'] == 'user']
            worker = next((name for name in ['first', 'second']
                           if users[-1].endswith('Canvas worker ' + name)), None)
            if worker:
                if worker == 'first':
                    assert 'Workflow first' in users[-1] and 'already bound' in users[-1], users
                children.append((worker, release))
                assert body['model'] == ('canvas-alternate-text' if worker == 'first' else 'api-test'), body
            else:
                tools(release, [('collect', 'wait_agent', {'timeout_ms': 5000})])
        finished = set()
        for name, release in children:
            if name == 'first':
                release.delta = {'content': 'Branch first output'}
                release.set()
                held.remove(release)
                finished.add(name)
                continue
            tools(release, [('claim-' + name, 'canvas_run', execute_card(run, name))])
            stages[name] = 'claimed'
        root_done = False
        deadline = time.monotonic() + 15
        while not root_done and time.monotonic() < deadline:
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            users = [item['content'] for item in body['messages'] if item['role'] == 'user']
            worker = next((name for name in ['first', 'second']
                           if users[-1].endswith('Canvas worker ' + name)), None)
            if worker and stages[worker] == 'claimed':
                message = next(item for item in reversed(body['messages']) if item['role'] == 'tool')
                result = json.loads(message['content']) if message['content'].startswith('{') else {}
                if not result.get('ok'):
                    tools(release, [('claim-' + worker, 'canvas_run', execute_card(run, worker))])
                    continue
                assert 'Workflow ' + worker in message['content'], message
                tools(release, [('record-' + worker, 'canvas_result', {
                    'run_id': run['id'], 'node_id': worker, 'text': 'Branch ' + worker + ' output'})])
                stages[worker] = 'recorded'
            elif worker:
                release.delta = {'content': 'Finished ' + worker}
                release.set()
                held.remove(release)
                finished.add(worker)
            elif len(finished) < 2:
                tools(release, [('collect-again', 'wait_agent', {'timeout_ms': 5000})])
            else:
                # Cancellation owns the main Chat turn, never a hidden lane.
                status, _, raw = call(endpoint, 'POST', route + f'/runs/{run["id"]}/cancel', {}, extra=auth)
                assert status == 200, (status, raw)
                release.delta = {'content': 'Late result after cancellation'}
                release.set()
                held.remove(release)
                root_done = True
        stream.wait('turn_end', turn=turn)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            status, _, raw = call(endpoint, 'GET', route + f'/runs/{run["id"]}', extra=auth)
            value = json.loads(raw)['value']
            if value['status'] in ['cancelled', 'failed']:
                break
            time.sleep(0.05)
        assert value['status'] == 'cancelled' and value['completed'] == 2, value
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        nodes = {item['id']: item for item in json.loads(raw)['nodes'][0]['meta']['items']}
        assert nodes['first']['output_text'] == 'Branch first output', nodes['first']
        assert len(nodes['first']['versions']) == len(nodes['second']['versions']) == 1, nodes
        assert all(event[1] != 'canvas.turn.event' for event in stream.events), stream.events
        assert any(event[1] == 'tool_call' and event[2].get('tool') == 'spawn_agent' for event in stream.events), stream.events
        status, _, raw = call(endpoint, 'GET', f'/api/sessions/{session}/messages', extra=auth)
        assert status == 200 and 'spawn_agent' in raw and 'Generate the selected Canvas workflow' not in raw, (status, raw)
        question = next(item for item in json.loads(raw)['items']
                        if item.get('turn_id') == turn and item.get('canvas_questions'))
        assert question['content'] == 'Workflow combined', question
        assert question['canvas_questions'] == run['value']['questions'], question
        assert [q['prompt'] for q in question['canvas_questions'] if q['target']] == ['Workflow combined']
        status, _, raw = call(endpoint, 'GET', route + '/models', extra=auth)
        assert status == 200 and json.loads(raw)['model'] == 'api-test', (status, raw)
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        saved = json.loads(raw)['nodes'][0]
        request = {'request_id': 'chat-variants', 'revision': saved['revision'],
                   'node_ids': ['combined']}
        status, _, raw = call(endpoint, 'POST', route + '/plan', request, extra=auth)
        assert status == 200, (status, raw)
        assert [s['status'] for s in json.loads(raw)['steps']] == [
            'reused', 'reused', 'pending'], raw
        status, _, raw = call(endpoint, 'POST', route + '/runs', request, extra=auth)
        assert status == 200, (status, raw)
        run = json.loads(raw)
        variant_turn = run['value']['turn_id']
        spawned = set()
        finished = set()
        stages = {}
        assert run['value']['completed'] == 2, run
        assert [s['status'] for s in run['value']['steps']] == [
            'reused', 'reused', 'pending'], run
        root_done = False
        deadline = time.monotonic() + 15
        while not root_done and time.monotonic() < deadline:
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            users = [item['content'] for item in body['messages'] if item['role'] == 'user']
            variant = next((name for name in ['one', 'two']
                            if users[-1].endswith('Canvas variant ' + name)), None)
            if variant:
                stage = stages.get(variant, 'claim')
                if stage == 'claim':
                    tools(release, [('claim-variant', 'canvas_run', execute_card(run, 'combined'))])
                    stages[variant] = 'record'
                elif stage == 'record':
                    tools(release, [('save-variant', 'canvas_result', {
                        'run_id': run['id'], 'node_id': 'combined',
                        'text': 'Combined variant ' + variant})])
                    stages[variant] = 'finish'
                else:
                    release.delta = {'content': 'Saved variant ' + variant}
                    release.set()
                    held.remove(release)
                    finished.add(variant)
            elif len(finished) == 2:
                release.delta = {'content': 'Both Canvas variants are ready.'}
                release.set()
                held.remove(release)
                root_done = True
            else:
                name = 'one' if 'one' not in spawned else ('two' if 'one' in finished and 'two' not in spawned else None)
                if name:
                    tools(release, [('spawn-variant-' + name, 'spawn_agent', {
                        'task_name': 'combined-' + name, 'message': 'Canvas variant ' + name,
                        'fork_turns': 'none', 'model_key': ''})])
                    spawned.add(name)
                else:
                    tools(release, [('wait-variants', 'wait_agent', {'timeout_ms': 5000})])
        stream.wait('turn_end', turn=variant_turn)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            status, _, raw = call(endpoint, 'GET', route + f'/runs/{run["id"]}', extra=auth)
            value = json.loads(raw)['value']
            if value['status'] in ['completed', 'failed']:
                break
            time.sleep(0.05)
        assert value['status'] == 'completed' and value['completed'] == 3, value
        assert [step['status'] for step in value['steps'][:2]] == ['reused', 'reused'], value
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        nodes = {item['id']: item for item in json.loads(raw)['nodes'][0]['meta']['items']}
        assert len(nodes['combined']['versions']) == 2, nodes
        assert nodes['combined']['output_text'] == 'Combined variant two', nodes
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        saved = json.loads(raw)['nodes'][0]
        status, _, raw = call(endpoint, 'POST', route + '/runs', {
            'request_id': 'cancel-one-branch', 'revision': saved['revision'],
            'node_ids': ['first', 'second']}, extra=auth)
        assert status == 200, (status, raw)
        run = json.loads(raw)
        branch_turn = run['value']['turn_id']
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        tools(release, [
            ('spawn-cancel-' + name, 'spawn_agent', {
                'task_name': 'cancel-' + name, 'message': 'Cancellable Canvas ' + name,
                'fork_turns': 'none',
                **({'model_key': 'alternate', 'canvas_run_id': run['id'],
                    'canvas_node_id': name} if name == 'first' else {})})
            for name in ['first', 'second']])
        ready = {}
        stages = {}
        deadline = time.monotonic() + 15
        while len(ready) < 2 and time.monotonic() < deadline:
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            users = [item['content'] for item in body['messages'] if item['role'] == 'user']
            worker = next((name for name in ['first', 'second']
                           if users[-1].endswith('Cancellable Canvas ' + name)), None)
            if not worker:
                tools(release, [('wait-cancellable', 'wait_agent', {'timeout_ms': 5000})])
            elif worker not in stages:
                tools(release, [('claim-cancellable-' + worker, 'canvas_run', execute_card(run, worker))])
                stages[worker] = 'claim'
            else:
                message = next(item for item in reversed(body['messages']) if item['role'] == 'tool')
                result = json.loads(message['content']) if message['content'].startswith('{') else {}
                if not result.get('ok'):
                    tools(release, [('claim-cancellable-retry-' + worker, 'canvas_run', execute_card(run, worker))])
                    continue
                ready[worker] = release
        assert len(ready) == 2, ready
        for invalid in [{'node_id': item} for item in [None, False, 123, {}, '']] + [
                {'NODE_ID': 'first'}, {'unexpected': 'first'}]:
            status, _, raw = call(endpoint, 'POST', route + f'/runs/{run["id"]}/cancel',
                                  invalid, extra=auth)
            assert status == 400, (invalid, status, raw)
            status, _, raw = call(endpoint, 'GET', route + f'/runs/{run["id"]}', extra=auth)
            unchanged = json.loads(raw)['value']
            assert status == 200 and unchanged['status'] == 'running', (status, raw)
            assert all(step['status'] == 'running' for step in unchanged['steps']), unchanged
        status, _, raw = call(endpoint, 'POST', route + f'/runs/{run["id"]}/cancel',
                              {'node_id': 'first'}, extra=auth)
        assert status == 200, (status, raw)
        value = json.loads(raw)['value']
        assert value['status'] == 'running', value
        step_status = {step['node_id']: step['status'] for step in value['steps']}
        assert step_status == {'first': 'cancelled', 'second': 'running'}, value
        ready['first'].delta = {'content': 'Late cancelled branch response'}
        ready['first'].set()
        held.remove(ready['first'])
        tools(ready['second'], [('record-independent', 'canvas_result', {
            'run_id': run['id'], 'node_id': 'second', 'text': 'Independent branch survived'})])
        independent_done = False
        root_done = False
        deadline = time.monotonic() + 15
        while not root_done and time.monotonic() < deadline:
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            users = [item['content'] for item in body['messages'] if item['role'] == 'user']
            if users[-1].endswith('Cancellable Canvas second'):
                release.delta = {'content': 'Independent work finished'}
                release.set()
                held.remove(release)
                independent_done = True
            elif users[-1].endswith('Cancellable Canvas first'):
                release.delta = {'content': 'Cancelled worker drained'}
                release.set()
                held.remove(release)
            elif independent_done:
                last = next((item for item in reversed(body['messages'])
                             if item['role'] == 'tool'), None)
                result = json.loads(last['content']) if last and last['content'].startswith('{') else {}
                agents = result.get('data', {}).get('agents', [])
                statuses = {agent.get('agent_id'): agent.get('status') for agent in agents}
                completed = statuses.get('/root/cancel-second') == 'completed' and statuses.get(
                    '/root/cancel-first') in {'completed', 'failed', 'interrupted'}
                if completed:
                    release.delta = {'content': 'Stopped only the selected branch'}
                    release.set()
                    held.remove(release)
                    root_done = True
                else:
                    tools(release, [('collect-independent', 'list_agents', {
                        'path_prefix': '/root', 'limit': 8})])
            else:
                tools(release, [('wait-independent', 'wait_agent', {'timeout_ms': 5000})])
        assert root_done and independent_done
        stream.wait('turn_end', turn=branch_turn)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            status, _, raw = call(endpoint, 'GET', route + f'/runs/{run["id"]}', extra=auth)
            value = json.loads(raw)['value']
            if value['status'] in ['cancelled', 'failed']:
                break
            time.sleep(0.05)
        assert value['status'] == 'cancelled' and value['completed'] == 1, value
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        nodes = {item['id']: item for item in json.loads(raw)['nodes'][0]['meta']['items']}
        assert nodes['first']['output_text'] == 'Branch first output', nodes['first']
        assert len(nodes['first']['versions']) == 1, nodes
        assert nodes['second']['output_text'] == 'Independent branch survived', nodes
        # A matching single-output request can finish in Chat without a child.
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        saved = json.loads(raw)['nodes'][0]
        retry = {'request_id': 'retry-preview', 'revision': saved['revision'],
                 'node_ids': ['first'], 'retry_of': run['id']}
        status, _, raw = call(endpoint, 'POST', route + '/plan', retry, extra=auth)
        assert status == 200 and [s['node_id'] for s in json.loads(raw)['steps']] == ['first'], raw
        retry['node_ids'] = ['second']
        status, _, raw = call(endpoint, 'POST', route + '/plan', retry, extra=auth)
        assert status == 400 and 'saved dependency' in json.loads(raw)['error'], raw
        status, _, raw = call(endpoint, 'POST', route + '/runs', {
            'request_id': 'direct-text', 'revision': saved['revision'],
            'node_ids': ['second']}, extra=auth)
        assert status == 200, raw
        direct = json.loads(raw)
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        # A Canvas-launched turn must recover from mixed tools without creating a
        # second run, recording unowned text, or cancelling its own Chat turn.
        assert 'canvas_run' in body['messages'][-1]['content']
        specs = {t['function']['name']: t['function']['parameters'] for t in body['tools']}
        for name, required, optional in (
            ('canvas_plan', {'request_id', 'revision', 'node_ids'},
             {'retry_of', 'revision_node', 'revision_version'}),
            ('canvas_run', {'request_id', 'revision', 'node_ids'},
             {'retry_of', 'revision_node', 'revision_version'}),
            ('canvas_create', {'request_id', 'revision', 'operations'}, set()),
            ('canvas_result', {'run_id', 'node_id'}, {'text', 'asset_id'}),
            ('canvas_cancel', {'run_id', 'node_id'}, set()),
        ):
            schema = specs[name]
            assert set(schema['required']) == required, schema
            assert set(schema['properties']) == required | optional, schema
            assert schema['additionalProperties'] is False, schema
        step = dict(run_id=direct['id'], node_id='second')
        original = direct['value']['request']
        for invocation, name, args, expected in (
            ('mixed', 'canvas_run', dict(original, direct=True), 'Omit direct'),
            ('conflict', 'canvas_run', dict(original, revision='different'), 'exact saved request'),
            ('unowned', 'canvas_result', dict(step, text='Unsaved draft'), 'canvas_run'),
            ('mixed-step', 'canvas_run', dict(step, node_ids=['second']), 'request_id'),
            ('mixed-stop', 'canvas_run', dict(original, cancel_run=direct['id']), 'Allowed fields'),
            ('self-stop', 'canvas_cancel', step, 'own turn'),
        ):
            tools(release, [(invocation, name, args)])
            body, release = harness.Model.requests.get(timeout=8)
            held.append(release)
            feedback = next(m['content'] for m in body['messages']
                            if m.get('tool_call_id') == invocation)
            assert feedback.startswith('tool error:') and expected in feedback, feedback
            status, _, raw = call(endpoint, 'GET', route + '/runs/' + direct['id'], extra=auth)
            assert status == 200 and json.loads(raw)['value'] == direct['value'], raw
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        assert status == 200 and json.loads(raw)['nodes'][0]['revision'] == saved['revision']
        tools(release, [('direct', 'canvas_run', original)])
        body, release = harness.Model.requests.get(timeout=8)
        held.append(release)
        assert 'already bound' in body['messages'][-1]['content'], body['messages'][-1]
        release.delta = {'content': 'Direct Chat output'}
        release.set()
        held.remove(release)
        stream.wait('turn_end', turn=direct['value']['turn_id'])
        status, _, raw = call(endpoint, 'GET', route, extra=auth)
        nodes = {item['id']: item for item in json.loads(raw)['nodes'][0]['meta']['items']}
        assert nodes['second']['output_text'] == 'Direct Chat output', nodes['second']
        previous = next(n for n in saved['meta']['items'] if n['id'] == 'second')
        assert len(nodes['second']['versions']) == len(previous.get('versions', [])) + 1, nodes['second']
        status, _, raw = call(endpoint, 'GET', route + '/runs/' + direct['id'], extra=auth)
        assert status == 200 and json.loads(raw)['value']['status'] == 'completed', raw
        print('PASS: empty Canvas requests run through one Chat turn, parallel Chat agents use configured models, questions/processes recover, cancellation retains outputs, and dependency reuse plus two variants complete')
        print('PASS: cancelling a claimed child branch leaves its independent sibling and owning Chat turn running')
    finally:
        if stream:
            stream.close()
        for release in held:
            release.delta = {'content': 'Test cleanup'}
            release.set()
        call(endpoint, 'DELETE', f'/api/sessions/{session}', extra=auth)
